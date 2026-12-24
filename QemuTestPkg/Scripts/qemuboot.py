#!/usr/bin/env python3
"""
Boot a firmware image in QEMU's AArch64 "virt" machine and drive it.

A test is a function that takes a Machine:

    @case("two-systems", disks=...)
    def two_systems(m):
        m.start()
        m.expect("Choose the system to start")
        m.screenshot("picker")
        m.send(DOWN, ENTER)
        m.expect("TESTLOADER: volume two")

It passes when it returns.  It fails when a text does not come in time, when
QEMU ends, or as soon as the firmware prints an assert or an exception,
whatever the test was waiting for.  Every test has its own machine, variable
store and disks, and leaves serial.log and its screenshots in a directory of
its own.

Needs qemu-system-aarch64, mkfs.vfat (dosfstools) and mtools.

SPDX-License-Identifier: BSD-2-Clause-Patent
"""
import argparse
import codecs
import concurrent.futures
import json
import mmap
import os
import queue
import re
import shutil
import socket
import struct
import subprocess
import sys
import threading
import time
import traceback
import uuid
import zlib

# ---- keys, as a serial terminal sends them (TTYTERM) ----

ENTER = "\r"
ESC = "\x1b"
UP, DOWN, RIGHT, LEFT = "\x1b[A", "\x1b[B", "\x1b[C", "\x1b[D"
F1, F2, F4 = "\x1bOP", "\x1bOQ", "\x1bOS"
F9, F10 = "\x1b[20~", "\x1b[21~"

FAULT = re.compile(
    r"\bASSERT(?:_\w+)? ?[\[(].*|.*(?:Synchronous|SError|IRQ|FIQ) Exception at.*"
    r"|.*Recursive exception.*|.*!!!! .* Exception.*"
)

RAM_BASE = 0x40000000
RAM_SIZE = 512 << 20
FLASH_SIZE = 64 << 20


class Failed(Exception):
    """The firmware did not do what the test asked for."""


class Fault(Failed):
    """An assert or an exception in the firmware."""


# ---- variables ----

GLOBAL_GUID = uuid.UUID("8be4df61-93ca-11d2-aa0d-00e098032b8c")
NV_BS = 0x3
NV_BS_RT = 0x7
FVB_HEADER = 0x48
STORE_HEADER = 28


class VarStore:
    """
    The variables a machine starts with, as an EDK2 variable store in the
    image of the second flash chip.  damage, if set, is given the whole image
    (a bytearray) last, to do with it what it likes.
    """

    def __init__(self, template):
        with open(template, "rb") as f:
            self.template = f.read()
        size = struct.unpack_from("<I", self.template, FVB_HEADER + 16)[0]
        if self.template[FVB_HEADER + 20] != 0x5A:
            raise ValueError("%s is not an empty variable store" % template)
        self.end = FVB_HEADER + size
        self.variables = {}
        self.damage = None

    def set(self, name, data, guid=GLOBAL_GUID, attributes=NV_BS_RT):
        self.variables[name, guid] = data, attributes

    def write(self, path):
        image = bytearray(self.template)
        at = FVB_HEADER + STORE_HEADER
        for (name, guid), (data, attributes) in self.variables.items():
            wide = (name + "\0").encode("utf-16-le")
            record = struct.pack("<HBBIQ16sIII", 0x55AA, 0x3F, 0, attributes, 0, b"\0" * 16, 0, len(wide), len(data))
            record += guid.bytes_le + wide + data             # only the headers are aligned
            image[at:at + len(record)] = record
            at = (at + len(record) + 3) & ~3
        if at >= self.end:
            raise ValueError("variable store full")
        if self.damage is not None:
            self.damage(image)
        with open(path, "wb") as f:
            f.write(image)
            f.truncate(FLASH_SIZE)


# ---- device paths and boot options ----

def node(kind, sub, data=b""):
    return struct.pack("<BBH", kind, sub, 4 + len(data)) + data


END = node(0x7F, 0xFF)


def hd_node(partition):
    return node(4, 1, struct.pack("<IQQ16sBB", partition.number, partition.start, partition.sectors,
                                  partition.guid.bytes_le, 2, 2))


def file_node(path):
    return node(4, 4, (path + "\0").encode("utf-16-le"))


def load_option(description, path, active=True, data=b""):
    return (struct.pack("<IH", 1 if active else 0, len(path))
            + (description + "\0").encode("utf-16-le") + path + data)


# ---- disks ----

ESP = uuid.UUID("c12a7328-f81f-11d2-ba4b-00a0c93ec93b")
BASIC = uuid.UUID("ebd0a0a2-b9e5-4433-87c0-68b6b72699c7")
LINUX = uuid.UUID("0fc63daf-8483-4772-8e79-3d69d8477de4")


class Partition:
    """
    A FAT partition: files is {"EFI/BOOT/BOOTAA64.EFI": bytes}.  Or, when
    files is bytes, a partition that starts with them and has no file system.
    """

    def __init__(self, files, kind=ESP, mib=6, name="test", bootable=False):
        self.files, self.kind, self.sectors, self.name = files, kind, mib * 2048, name
        self.attributes = 4 if bootable else 0            # "legacy BIOS bootable"
        self.number = self.start = None
        self.guid = uuid.uuid4()


class Disk:
    """
    A GPT disk.  bus: "nvme", "usb", "virtio", once in a machine "sd", or
    "mmio" (virtio on the platform bus: its device path has no PCI in it, like
    a storage controller of an SoC).  "usb-later" is a USB disk that is not
    there until Machine.plug().  areas: {sector: bytes} outside the partitions,
    the first of which starts at sector first.
    """

    def __init__(self, bus, partitions=(), mib=64, areas=None, first=2048):
        self.bus, self.partitions, self.mib, self.areas = bus, list(partitions), mib, areas or {}
        start = first
        for number, part in enumerate(self.partitions, 1):
            part.number, part.start = number, start
            start += part.sectors
        if start + 34 > mib * 2048:
            raise ValueError("disk too small")

    def write(self, path, scratch):
        sectors = self.mib * 2048
        with open(path, "wb") as f:
            f.truncate(sectors * 512)
        entries = b""
        for part in self.partitions:
            entries += struct.pack("<16s16sQQQ72s", part.kind.bytes_le, part.guid.bytes_le, part.start,
                                   part.start + part.sectors - 1, part.attributes, part.name.encode("utf-16-le"))
        entries = entries.ljust(128 * 128, b"\0")
        guid = uuid.uuid4().bytes_le

        def header(me, other, table):
            raw = struct.pack("<8sIIIIQQQQ16sQIII", b"EFI PART", 0x10000, 92, 0, 0, me, other, 34, sectors - 34,
                              guid, table, 128, 128, zlib.crc32(entries))
            return (raw[:16] + struct.pack("<I", zlib.crc32(raw)) + raw[20:]).ljust(512, b"\0")

        mbr = bytearray(512)
        mbr[446:462] = struct.pack("<B3sB3sII", 0, b"\0\2\0", 0xEE, b"\xff\xff\xff", 1, sectors - 1)
        mbr[510:512] = b"\x55\xaa"
        with open(path, "r+b") as f:
            f.write(bytes(mbr) + header(1, sectors - 1, 2) + entries)
            f.seek((sectors - 33) * 512)
            f.write(entries + header(sectors - 1, 1, sectors - 33))
            for sector, data in self.areas.items():
                f.seek(sector * 512)
                f.write(data)
            for part in self.partitions:
                f.seek(part.start * 512)
                f.write(part.files if isinstance(part.files, bytes) else self._fat(part, scratch))

    @staticmethod
    def _fat(part, scratch):
        image = os.path.join(scratch, "part.fat")
        with open(image, "wb") as f:
            f.truncate(part.sectors * 512)
        run(["mkfs.vfat", "-n", "TEST", image])
        made = set()
        for name, data in part.files.items():
            folder = ""
            for step in name.split("/")[:-1]:
                folder += "/" + step
                if folder.upper() not in made:
                    made.add(folder.upper())
                    run(["mmd", "-i", image, "::" + folder])
            source = os.path.join(scratch, "file")
            with open(source, "wb") as f:
                f.write(data)
            run(["mcopy", "-i", image, source, "::/" + name])
        with open(image, "rb") as f:
            data = f.read()
        os.unlink(image)
        return data


def run(command):
    done = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if done.returncode != 0:
        raise RuntimeError("%s: %s" % (" ".join(command), done.stdout.decode(errors="replace")))


def bcd(name, default="{11111111-2222-3333-4444-555555555555}"):
    """The smallest BCD store that names its default entry (a registry hive)."""
    data = bytearray()

    def cell(content):
        size = (len(content) + 4 + 7) & ~7
        offset = len(data)
        data.extend(struct.pack("<i", -size) + bytes(content).ljust(size - 4, b"\0"))
        return offset

    def key(title, children=(), value=None):
        body = bytearray(0x4C)
        body[0:4] = b"nk\x20\0"
        struct.pack_into("<H", body, 0x48, len(title))
        if children:
            struct.pack_into("<II", body, 0x14, len(children), 0)
            listed = b"lh" + struct.pack("<H", len(children)) + b"".join(struct.pack("<II", c, 0) for c in children)
            struct.pack_into("<I", body, 0x1C, cell(listed))
        if value is not None:
            text = (value + "\0").encode("utf-16-le")
            record = bytearray(b"vk" + struct.pack("<HIIIHH", 7, len(text), cell(text), 1, 1, 0) + b"Element")
            struct.pack_into("<II", body, 0x24, 1, cell(struct.pack("<I", cell(record))))
        return cell(bytes(body) + title.encode())

    def entry(guid, element, text):
        return key(guid, [key("Elements", [key(element, value=text)])])

    objects = key("Objects", [
        entry("{9dea862c-5cdd-4e70-acc1-f32b344d4795}", "23000003", default),
        entry(default, "12000004", name),
    ])
    root = key("NewStoreRoot", [objects])
    size = (len(data) + 4095) & ~4095
    base = bytearray(4096)
    base[0:4] = b"regf"
    struct.pack_into("<II", base, 0x14, 1, 5)
    struct.pack_into("<II", base, 0x24, root, size)
    return bytes(base) + bytes(data).ljust(size, b"\0")


# ---- a monitor ----

def edid(width, height):
    """A 128 byte EDID whose preferred mode is width x height."""
    hblank, vblank, rate = 160, 30, 60
    while (width + hblank) * (height + vblank) * rate < 25200000:
        vblank += 1
    if (width + hblank) * (height + vblank) * rate > 340000000:
        rate = 30
    clock = (width + hblank) * (height + vblank) * rate // 10000
    block = bytearray(128)
    block[0:8] = b"\0\xff\xff\xff\xff\xff\xff\0"
    block[8:10] = b"\x05\x14"
    block[17:24] = bytes([36, 1, 3, 0x80, 52, 29, 120])
    block[24] = 0x0A
    for i in range(38, 54):
        block[i] = 1
    front, sync, vfront, vsync = 48, 32, 3, 5
    block[54:72] = struct.pack(
        "<HBBBBBBBBBBBBBBBB", clock, width & 255, hblank & 255, (width >> 8) << 4 | hblank >> 8,
        height & 255, vblank & 255, (height >> 8) << 4 | vblank >> 8, front, sync, vfront << 4 | vsync, 0,
        0, 0, 0, 0, 0, 0x1E)
    for at, tag, text in ((72, 0xFC, b"QEMU TEST\n  "), (90, 0xFE, b"test\n       "), (108, 0xFE, b"test\n       ")):
        block[at:at + 18] = b"\0\0\0" + bytes([tag, 0]) + text.ljust(13)
    block[127] = -sum(block[:127]) & 255
    return bytes(block)


# ---- the machine ----

CSI_MOVE = re.compile(r"\x1b\[[0-9;]*H")
CSI = re.compile(r"\x1b\[[0-9;?=]*[A-Za-z]|\x1b[()][A-Za-z0-9]|\x1b[78=>]")


class Machine:
    def __init__(self, case, options, folder):
        self.case, self.options, self.folder = case, options, folder
        self.disks = []
        self.vars = VarStore(options.vars)
        self.fw_cfg = {}
        self.devices = []
        self.text = ""
        self.mark = 0
        self.shots = 0
        self._checked = 0
        self._held = ""
        self._decoder = codecs.getincrementaldecoder("utf-8")(errors="replace")
        self._queue = queue.Queue()
        self._process = self._qmp = self._ram = None
        self._scratch = os.path.join(options.scratch, case.name)
        os.makedirs(self._scratch, exist_ok=True)

    # -- start and stop --

    def start(self):
        def at(name):
            return os.path.join(self._scratch, name)

        self.vars.write(at("vars.fd"))
        command = [
            self.options.qemu, "-machine", "virt,memory-backend=mem", "-accel", "tcg", "-cpu", "cortex-a57",
            "-smp", "1", "-m", "512", "-nodefaults", "-display", "none", "-serial", "stdio",
            "-object", "memory-backend-file,id=mem,size=512M,share=on,mem-path=" + at("ram"),
            "-qmp", "unix:%s,server=on,wait=off" % at("qmp"),
            "-drive", "if=pflash,unit=0,format=raw,readonly=on,file=" + self.options.code,
            "-drive", "if=pflash,unit=1,format=raw,file=" + at("vars.fd"),
            "-device", "qemu-xhci,id=xhci",
        ]
        for name, data in self.fw_cfg.items():
            path = at("fwcfg-" + name.replace("/", "-"))
            with open(path, "wb") as f:
                f.write(data)
            command += ["-fw_cfg", "name=%s,file=%s" % (name, path)]
        for index, disk in enumerate(self.disks):
            path, drive = at("disk%d" % index), "disk%d" % index
            disk.write(path, self._scratch)
            command += ["-drive", "if=none,format=raw,id=%s,file=%s" % (drive, path)]
            command += {
                "nvme": ["-device", "nvme,serial=TEST%d,drive=%s" % (index, drive)],
                "usb": ["-device", "usb-storage,bus=xhci.0,drive=%s" % drive],
                "sd": ["-device", "sdhci-pci", "-device", "sd-card,bus=sd-bus,drive=%s" % drive],
                "virtio": ["-device", "virtio-blk-pci,drive=%s" % drive],
                "mmio": ["-device", "virtio-blk-device,drive=%s" % drive],
                "usb-later": [],
            }[disk.bus]
        for device in self.devices:
            command += ["-device", device]
        self.log("$ " + " ".join(command) + "\n")
        self._process = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                         stderr=subprocess.STDOUT)
        threading.Thread(target=self._reader, daemon=True).start()

    def _reader(self):
        out = self._process.stdout.fileno()
        while True:
            try:
                data = os.read(out, 65536)
            except OSError:
                data = b""
            self._queue.put(data)
            if not data:
                return

    def stop(self):
        if self._ram is not None:
            self._ram.close()
        if self._qmp is not None:
            self._qmp.close()
        if self._process is not None:
            self._process.kill()
            self._process.wait()
            self._drain(0.2)
        with open(os.path.join(self.folder, "console.txt"), "w") as f:
            f.write(self.text)
        shutil.rmtree(self._scratch, ignore_errors=True)

    def log(self, text):
        with open(os.path.join(self.folder, "serial.log"), "ab") as f:
            f.write(text if isinstance(text, bytes) else text.encode())

    # -- the console --

    def _drain(self, wait):
        try:
            data = self._queue.get(timeout=wait)
        except queue.Empty:
            return True
        if not data:
            self._queue.put(b"")
            return False
        self.log(data)
        fresh = self._held + self._decoder.decode(data)
        cut = fresh.rfind("\x1b")
        if cut >= 0 and len(fresh) - cut < 12 and not CSI.match(fresh, cut):
            fresh, self._held = fresh[:cut], fresh[cut:]
        else:
            self._held = ""
        self.text += CSI.sub("", CSI_MOVE.sub("\n", fresh)).replace("\r", "").replace("\0", "")
        return True

    def _check(self):
        begin = self.text.rfind("\n", 0, self._checked) + 1
        end = self.text.rfind("\n") + 1
        if end <= begin:
            return
        found = FAULT.search(self.text, begin, end)
        self._checked = end
        if found:
            until = time.time() + 1
            while time.time() < until and self._drain(0.2):
                pass
            self._shot("fault")
            raise Fault(found.group(0).strip())

    def expect(self, pattern, timeout=60, refuse=None):
        """Wait for a text after the last one that was waited for."""
        wanted = re.compile(pattern)
        until = min(time.time() + timeout, self.case.deadline)
        while True:
            self._check()
            found = wanted.search(self.text, self.mark)
            if refuse is not None:
                wrong = re.compile(refuse).search(self.text, self.mark, found.start() if found else len(self.text))
                if wrong:
                    raise Failed("saw %r before %r" % (wrong.group(0), pattern))
            if found:
                self.mark = found.end()
                return found
            if time.time() > until:
                self._shot("timeout")
                raise Failed("no %r in %d s; the last lines were:\n%s"
                             % (pattern, timeout, "\n".join(self.text.split("\n")[-12:])))
            if not self._drain(0.1):
                raise Failed("QEMU ended while %r was waited for" % pattern)

    def seen(self, pattern):
        """Has the text come at any time so far?"""
        return re.search(pattern, self.text) is not None

    def wait_seen(self, pattern, timeout=60):
        """expect(), but a text that has come already counts too."""
        if not self.seen(pattern):
            self.expect(pattern, timeout)

    def refuse(self, pattern):
        found = re.search(pattern, self.text)
        if found:
            raise Failed("saw %r" % found.group(0))

    def quiet(self, seconds):
        """Let it run; an assert in that time fails the test."""
        until = time.time() + seconds
        while time.time() < until:
            if not self._drain(0.1):
                raise Failed("QEMU ended")
            self._check()

    def send(self, *keys, gap=0.25):
        """Type on the serial console."""
        for key in keys:
            self._process.stdin.write(key.encode())
            self._process.stdin.flush()
            # Esc alone: TerminalDxe waits 2 s for the rest of a sequence.
            self.quiet(2.5 if key == ESC else gap)

    def settle(self, idle=0.4, limit=5):
        """Wait for the answer to a key: some output, and then none for a while."""
        start = size = len(self.text)
        begin = last = time.time()
        while time.time() - begin < limit:
            self.quiet(0.05)
            if len(self.text) != size:
                size, last = len(self.text), time.time()
            elif size != start and time.time() - last > idle:
                return

    # -- QEMU's monitor --

    def qmp(self, command, **arguments):
        if self._qmp is None:
            self._qmp = socket.socket(socket.AF_UNIX)
            self._qmp.settimeout(20)
            self._qmp.connect(os.path.join(self._scratch, "qmp"))
            self._lines = self._qmp.makefile("r")
            self._lines.readline()
            self.qmp("qmp_capabilities")
        self._qmp.sendall(json.dumps({"execute": command, "arguments": arguments}).encode() + b"\n")
        while True:
            answer = json.loads(self._lines.readline())
            if "error" in answer:
                raise Failed("%s: %s" % (command, answer["error"].get("desc")))
            if "return" in answer:
                return answer["return"]

    def plug(self, index):
        """Put in the "usb-later" disk that is disks[index]."""
        self.qmp("device_add", driver="usb-storage", bus="xhci.0", drive="disk%d" % index)

    def rewrite(self, index, disk):
        """
        Write disk over disks[index], as an installer does.  The firmware has
        read the old one: reset the machine after this.
        """
        if disk.mib != self.disks[index].mib:
            raise ValueError("a disk does not change its size")
        self.disks[index] = disk
        disk.write(os.path.join(self._scratch, "disk%d" % index), self._scratch)

    def _shot(self, name):
        self.shots += 1
        path = os.path.join(self.folder, "%02d-%s.png" % (self.shots, name))
        try:
            self.qmp("screendump", filename=os.path.abspath(path), format="png")
        except (Failed, OSError, ValueError):
            return None              # no screen in this machine
        return path

    def screenshot(self, name):
        self.quiet(0.3)
        return self._shot(name)

    def usb_key(self, *names):
        """Press keys of the USB keyboard (QEMU's qcodes) together."""
        self.qmp("send-key", keys=[{"type": "qcode", "data": n} for n in names])
        self.quiet(0.4)

    def mouse(self, dx, dy, click=False):
        """Move the USB mouse by so many counts, and click there."""
        while dx or dy:
            x, y = max(-100, min(100, dx)), max(-100, min(100, dy))
            dx, dy = dx - x, dy - y
            self.qmp("input-send-event", events=[
                {"type": "rel", "data": {"axis": a, "value": v}} for a, v in (("x", x), ("y", y))])
            self.quiet(0.05)
        for down in ((True, False) if click else ()):
            self.qmp("input-send-event", events=[{"type": "btn", "data": {"button": "left", "down": down}}])
            self.quiet(0.3)

    def pixels(self):
        """The screen as it is now: width, height, RGB bytes."""
        path = os.path.abspath(os.path.join(self._scratch, "screen.ppm"))
        self.qmp("screendump", filename=path)
        with open(path, "rb") as f:
            magic, size, _, data = f.read().split(b"\n", 3)
        if magic != b"P6":
            raise ValueError("not a PPM")
        width, height = map(int, size.split())
        return width, height, data

    def expect_keyboard(self, action, timeout=15):
        """
        Do action(), and wait for the on-screen keyboard to open: it covers a
        good part of the screen (its log line is DEBUG_VERBOSE).
        """
        before = self.pixels()
        action()
        until = time.time() + timeout
        while True:
            now = self.pixels()
            step = 3 * 97
            changed = sum(a != b for a, b in zip(before[2][::step], now[2][::step])) / len(now[2][::step])
            if before[:2] == now[:2] and changed > 0.03:
                return
            if time.time() > until:
                self._shot("no-keyboard")
                raise Failed("the on-screen keyboard did not open (%.1f %% of the screen changed)" % (changed * 100))
            self.quiet(0.5)

    def letter_key(self, place=lambda x, y: (x, y)):
        """
        Where a letter (about T, Y or U) is on the docked keyboard, on the
        panel.  The keyboard is at the bottom, or at the top when the text
        cursor is under it: the screen says which, on a black picture.
        place() turns a point of the picture into one of the panel.
        """
        found = re.findall(r"OnScreenKeyboard: screen (\d+)x(\d+), keyboard (\d+) high", self.text)
        width, height, high = map(int, found[-1])
        self.quiet(0.5)
        across, _, data = self.pixels()
        for y in (height - high // 2, high // 2):
            at = place(width // 2, y)
            spots = [place(width // 2 + dx, y + dy) for dx in (-9, 0, 9) for dy in (-9, 0, 9)]
            if all(max(data[3 * (b * across + a):][:3]) > 16 for a, b in spots):
                return at
        self._shot("no-keyboard")
        raise Failed("no keyboard at the bottom or at the top")

    # -- the touch screen (Include/Protocol/QemuTestMailbox.h) --

    def _mailbox(self, fingers, x=0, y=0):
        found = re.findall(r"QEMUTEST: mailbox 0x([0-9A-Fa-f]+)", self.text)
        if not found:
            raise Failed("no mailbox in this image")
        if self._ram is None:
            with open(os.path.join(self._scratch, "ram"), "r+b") as f:
                self._ram = mmap.mmap(f.fileno(), RAM_SIZE)
        at = int(found[-1], 16) - RAM_BASE
        if self._ram[at:at + 4] != b"QTMB":
            raise Failed("no mailbox at 0x%s" % found[-1])
        # The place first: the firmware looks at it once it sees a finger.
        if fingers:
            self._ram[at + 12:at + 20] = struct.pack("<II", int(x), int(y))
        self._ram[at + 8:at + 12] = struct.pack("<I", fingers)

    def touch(self, x, y, to=None, fingers=1, hold=0.15):
        """Tap at x, y (pixels of the panel), or drag from there to `to`."""
        self._mailbox(fingers, x, y)
        self.quiet(hold)
        if to is not None:
            for step in range(1, 11):
                self._mailbox(fingers, x + (to[0] - x) * step / 10, y + (to[1] - y) * step / 10)
                self.quiet(0.08)
        self._mailbox(0)
        self.quiet(0.3)


# ---- the setup menus ----

FRONT_PAGE = r"Select Language|\u9009\u62e9\u8bed\u8a00"


def to_setup(m, tries=40, key=F2):
    """Type F2 until setup is there: from power on, so also far too early."""
    wanted = re.compile(FRONT_PAGE)
    start = m.mark
    for _ in range(tries):
        if wanted.search(m.text, start):
            m.expect(FRONT_PAGE)
            m.quiet(1)
            return
        m.send(key, gap=1)
    m.expect(FRONT_PAGE, timeout=5)


def choose(m, text, help_text, tries=20, enter=True):
    """
    Move down until the entry whose help starts with help_text is selected,
    and open it.  The help is drawn when an entry is selected, so its text is
    what says where the highlight is; the line breaks in it do not count.
    """
    help_text = r"\s+".join(help_text.split())
    wanted = re.compile(help_text)
    for _ in range(tries):
        if wanted.search(m.text, m.mark):
            m.expect(help_text)
            if enter:
                m.send(ENTER, gap=1)
            return
        # Not the next key before this one is drawn: it would open the entry
        # after the one that is asked for.
        m.send(DOWN, gap=0)
        m.settle()
    raise Failed("no entry %s in this menu; the last lines were:\n%s" % (text, "\n".join(m.text.split("\n")[-15:])))


# ---- running them ----

CASES = []


class Case:
    def __init__(self, function, name, limit, known, setup):
        self.function, self.name, self.limit, self.known, self.setup = function, name, limit, known, setup
        self.deadline = None


def add_case(function, name, limit=90, known=None, **setup):
    """known: the text of a fault that is known and not fixed yet."""
    if any(c.name == name for c in CASES):
        raise ValueError("two tests called %s" % name)
    CASES.append(Case(function, name, limit, known, setup))


def case(name, **options):
    def wrap(function):
        add_case(function, name, **options)
        return function
    return wrap


# Now and then QEMU's SD card does not identify itself to EDK2's PCI SD driver
# (which no board here uses), and there is no card in that start.
NO_SD_CARD = re.compile(r"SdCardIdentification: Executing \w+ fails")


def run_case(one, options, prepare):
    for _ in range(3):
        done, no_card = run_once(one, options, prepare)
        if done[1] in ("pass", "not run") or not no_card:
            break
    return done


def run_once(one, options, prepare):
    folder = os.path.join(options.out, one.name)
    os.makedirs(folder, exist_ok=True)
    begin = time.time()
    if begin > options.until:
        return (one, "not run", "no time left", 0), False
    one.deadline = begin + one.limit
    machine = None
    result, detail = "pass", ""
    try:
        machine = Machine(one, options, folder)
        prepare(machine, **one.setup)
        one.function(machine)
        machine._check()
    except Fault as error:
        result, detail = "fault", str(error)
    except Failed as error:
        result, detail = "fail", str(error)
    except Exception:                                 # the test itself is broken
        result, detail = "error", traceback.format_exc()
    finally:
        if machine is not None:
            machine.stop()
    if one.known is not None:
        if result != "pass" and re.search(one.known, detail):
            result = "known"
        elif result == "pass":
            detail = "listed as a known fault (%s), but it passes now: take that off" % one.known
    with open(os.path.join(folder, "result.txt"), "w") as f:
        f.write("%s\n%s\n" % (result, detail))
    no_card = machine is not None and NO_SD_CARD.search(machine.text) is not None
    return (one, result, detail, time.time() - begin), no_card


def main(prepare):
    parser = argparse.ArgumentParser()
    parser.add_argument("--code", required=True, help="QEMU_EFI.fd")
    parser.add_argument("--vars", required=True, help="QEMU_VARS.fd, the empty variable store")
    parser.add_argument("--out", default="qemu-boot-results")
    parser.add_argument("--qemu", default="qemu-system-aarch64")
    parser.add_argument("--jobs", type=int, default=os.cpu_count())
    parser.add_argument("--budget", type=int, default=420, help="seconds for all of them")
    parser.add_argument("--list", action="store_true")
    parser.add_argument("only", nargs="*", help="tests to run: names or the start of names")
    options, options.loader = parser.parse_args(), None
    cases = [c for c in CASES if not options.only or any(c.name.startswith(o) for o in options.only)]
    if options.list:
        print("\n".join(c.name for c in cases))
        return 0
    if not cases:
        parser.error("no such test")

    build = os.path.dirname(os.path.abspath(options.code))
    loader = os.path.join(build, "..", "AARCH64", "TestLoader.efi")
    if os.path.exists(loader):
        with open(loader, "rb") as f:
            options.loader = f.read()
    os.makedirs(options.out, exist_ok=True)
    # /dev/shm: the RAM files are sparse, but the test disks are written often.
    options.scratch = os.path.join("/dev/shm" if os.path.isdir("/dev/shm") else options.out,
                                   "qemu-boot-%d" % os.getpid())
    code = os.path.join(options.scratch, "code.fd")
    os.makedirs(options.scratch)
    shutil.copy(options.code, code)
    os.truncate(code, FLASH_SIZE)
    options.code = code
    options.until = time.time() + options.budget

    rows, bad = [], 0
    try:
        with concurrent.futures.ThreadPoolExecutor(options.jobs) as pool:
            for done in concurrent.futures.as_completed([pool.submit(run_case, c, options, prepare) for c in cases]):
                one, result, detail, seconds = done.result()
                rows.append((one.name, result, detail, seconds))
                bad += result not in ("pass", "known")
                print("%-8s %-32s %5.1f s  %s" % (result, one.name, seconds, detail.split("\n")[0]), flush=True)
    finally:
        shutil.rmtree(options.scratch, ignore_errors=True)

    for name, result, detail, _ in sorted(rows):
        if result not in ("pass", "known"):
            print("\n==== %s: %s\n%s" % (name, result, detail))
    counts = {}
    for row in rows:
        counts[row[1]] = counts.get(row[1], 0) + 1
    total = ", ".join("%d %s" % (n, r) for r, n in sorted(counts.items()))
    print("\n%d tests: %s" % (len(rows), total))
    summary = os.environ.get("GITHUB_STEP_SUMMARY")
    if summary:
        with open(summary, "a") as f:
            f.write("### Boot tests in QEMU: %s\n\n| test | result | s | |\n|---|---|---|---|\n" % total)
            for name, result, detail, seconds in sorted(rows, key=lambda r: (r[1] == "pass", r[0])):
                f.write("| %s | %s | %.0f | %s |\n" % (name, result, seconds,
                                                      detail.split("\n")[0].replace("|", "\\|")))
    return 1 if bad else 0
