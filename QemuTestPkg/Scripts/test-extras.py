#!/usr/bin/env python3
"""
ExtrasPkg's drivers in QEMU, on an EDK2 without a board repository's patches.

    QemuTestPkg/Scripts/test-extras.py --code .../QEMU_EFI.fd --vars .../QEMU_VARS.fd [test ...]

SPDX-License-Identifier: BSD-2-Clause-Patent
"""
import struct
import sys

import qemuboot
from qemuboot import DOWN, ENTER, ESC, F2, Disk, Partition, add_case, case, choose, to_setup

USB_PORT, TOUCH = 1, 2


def prepare(m, size=(1280, 800), flags=USB_PORT | TOUCH, language=None, disks=(), devices=()):
    m.size = size
    m.fw_cfg["opt/qemutest/flags"] = struct.pack("<I", flags)
    if size is not None:
        m.devices.append("virtio-gpu-pci,xres=%d,yres=%d" % size)
    m.devices += devices
    m.disks += disks
    if language is not None:
        m.vars.set("PlatformLang", language)


def open_keyboard(m):
    """A tap on the toggle in the top right corner."""
    m.expect_keyboard(lambda: m.touch(m.size[0] - 14, 12))


def screen(m):
    """Setup, the keyboard over it, and setup still there afterwards."""
    m.start()
    to_setup(m)
    m.screenshot("setup")
    open_keyboard(m)
    m.screenshot("keyboard")
    m.touch(m.size[0] / 2, m.size[1] - m.size[1] / 8)          # some key
    m.send(DOWN, DOWN)
    m.screenshot("keyboard-used")
    m.touch(m.size[0] / 2, m.size[1] / 8, to=(m.size[0] / 2, m.size[1] / 2))
    m.quiet(1)


for w, h in ((640, 480), (800, 480), (800, 600), (1024, 600), (1920, 1080), (3840, 2160), (800, 1280), (1080, 1920)):
    add_case(screen, "screen-%dx%d" % (w, h), size=(w, h))
# Nothing narrower than 640: OvmfPkg's display drivers do not offer it.  The
# board repositories' images do (Platform/QemuTest in edk2-rk3576).


@case("no-screen", size=None)
def no_screen(m):
    m.start()
    to_setup(m)
    m.send(DOWN, ENTER, gap=1)
    m.quiet(1)


@case("chinese", language=b"zh-Hans\0")
def chinese(m):
    m.start()
    m.expect(r"OnScreenKeyboard: \d+ glyphs from HII|QEMUTEST: touch screen: Success")
    to_setup(m)
    open_keyboard(m)
    m.screenshot("keyboard")


@case("mouse", flags=0, devices=("usb-mouse,bus=xhci.0",))
def mouse(m):
    m.start()
    to_setup(m)
    m.wait_seen("relative pointer added", timeout=20)
    m.mouse(3000, -3000)                                       # into the corner
    m.screenshot("cursor")
    m.expect_keyboard(lambda: m.mouse(-10, 10, click=True))


@case("typing", size=(1024, 600))
def typing(m):
    """A letter typed on the screen arrives in the Shell."""
    m.start()
    to_setup(m)
    choose(m, "Boot Manager", "take you to the Boot Manager")
    m.expect("EFI Internal Shell")
    m.send(ENTER)                                               # the only entry
    m.expect("UEFI Interactive Shell")
    m.send(ESC)
    m.expect("Shell> ")
    open_keyboard(m)
    m.touch(*m.letter_key())
    m.send(ENTER)
    m.expect(r"'[a-z]' is not recognized", timeout=10)
    m.screenshot("typed")


def usb_disk_pages(m):
    """Device Manager > USB Disk Mode > the disk > start, which has to fail
    on a controller that does not answer, and say so."""
    m.start()
    to_setup(m)
    choose(m, "Device Manager", "take you to the Device")
    choose(m, "USB Disk Mode", "Show this board")
    m.expect("OTG")
    m.screenshot("intro")
    m.send(ENTER, gap=1)
    m.screenshot("storage")
    if not m.disks:
        return
    m.send(ENTER, gap=1)
    m.expect("Show to the PC")
    m.screenshot("confirm")
    m.send(ENTER, gap=1)
    m.expect("QEMUTEST: USB port taken", timeout=20)
    m.expect("UsbDiskMode: did not start|did not start", timeout=40)
    m.screenshot("did-not-start")
    m.send(ENTER, ESC)
    m.quiet(1)


add_case(usb_disk_pages, "usb-disk-none")
add_case(usb_disk_pages, "usb-disk-nvme", disks=[Disk("nvme", [Partition({"a.txt": b"a"}, name="one")])])
add_case(usb_disk_pages, "usb-disk-many", disks=[
    Disk("nvme", [Partition({"a.txt": b"a"}, name="p%d" % i, mib=2) for i in range(20)]),
    Disk("usb", []), Disk("sd", [Partition({"a.txt": b"a"}, name="card")])])


@case("keys-flood")
def keys_flood(m):
    """Keys from power on, more than any queue holds."""
    m.start()
    for _ in range(30):
        m.send("qwertyuiop1234567890" + ENTER, gap=0.2)
    to_setup(m, key=F2)


if __name__ == "__main__":
    sys.exit(qemuboot.main(prepare))
