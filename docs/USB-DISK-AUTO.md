# USB disk mode for an installer: the contract

Version 1. An installer on a PC (Maskrom Studio) writes the firmware and a
small request over MaskROM and resets the board. The firmware then shows the
wanted storage as a USB disk, at USB 3 speed where the board has it, without
a key press. The installer writes the image, ends the session, and the board
starts the new system.

Status: this text is the interface. The firmware side is on the branches
`usb-disk-auto` of edk2-extras, edk2-rk3576, edk2-rk3588 and quartz64_uefi.
Its parser, rules and SCSI part pass their tests on a PC, and the way from the
request to the session runs in QEMU (`scripts/tests/qemu-boot` of edk2-rk3576).
On a board (TaishanPi 3M) only a read-only session from the menu has run.

**The card starts nothing.** Only a request at sector 56 does, and it is gone
after one start. A board with the card at sector 60 alone starts as always;
the log then says "not asked for".

`scripts/usb-disk-auto.py` makes and decodes every block described here.
All numbers are little endian. A sector is 512 bytes, also on disks with
larger blocks. "The block" is always the same 4096 bytes:

> **bytes 0x7000 to 0x7FFF, sectors 56 to 63**

On the firmware's storage its first sector (56) holds the request and its
fifth (60) the card of the firmware. On the open USB disk a read of the block
returns the info block and a write can be a command. Each structure is 512
bytes with a CRC-32 (IEEE, as in GPT and zlib) of bytes 0 to 507 at byte 508.
The rest of the block is zero.

## The steps

1. **Does this firmware know the contract?** Read its card, sector 60 (see
   "The card"), from the firmware image, or over MaskROM from the board. A good
   card with request version 1 or later: yes. Anything else: use the classic
   transfer.
2. Over MaskROM: write the firmware, then **the request last**, at sector 56
   of the storage the firmware starts from. Write all 8 sectors: the request,
   three sectors of zeros, and sectors 60 to 63 from the firmware image. An
   image that starts at sector 34 covers this place; one that starts at sector
   64 does not.
   ROCK 4D: this is the SPI NOR flash, not the disk to be written.
3. Reset the board. Wait for the USB disk with your token in its serial number.
4. Open it, read the info block, compare token and board, read the protected
   regions and the link speed.
5. Write and verify, leaving out the protected regions.
6. End: write the command "restart", or eject the disk.
7. No disk within the timeout plus 40 seconds: classic transfer. With the
   request flag "MaskROM at timeout" the board is back in MaskROM by itself.

A storage with 4096-byte blocks is refused by the app; the firmware can show one.

## The request

| Byte | Size | Field |
|---|---|---|
| 0 | 8 | `USBDAUTO` |
| 8 | 4 | version: 1, or 2 for bit 3 of the flags |
| 12 | 4 | storage: 1 eMMC, 2 SD card, 3 NVMe |
| 16 | 4 | flags, below |
| 20 | 4 | timeout in seconds, 30 to 600; the app uses 300 |
| 24 | 16 | token: random, not all zero, new for every request |
| 40 | 468 | zero |
| 508 | 4 | CRC-32 |

| Flag | Meaning |
|---|---|
| bit 0 | the PC can write; without it the disk is read only |
| bit 1 | whole disk: nothing is protected, for an image that replaces the firmware. Needs bit 0 |
| bit 2 | at a timeout go to MaskROM instead of restarting |
| bit 3 | version 2 only: a person uses the disk, see "A session for a person". Not with bit 1 |

Everything is checked: a wrong CRC, an unknown version, storage or flag, a
nonzero reserved byte or a timeout out of range means there is no request.
The board then starts as always and writes nothing.

**One shot.** A valid request is erased, flushed and read back before
anything else happens. If it cannot be erased, the mode does not start. A
crash or power cut later therefore leads to a normal start. The card stays.

If the storage is not there, or there are two of that kind, the screen says so
for 10 seconds and the board takes the timeout action.

## Finding the disk

| | Installer's request | Started from the menu |
|---|---|---|
| USB ID | Not fixed, see below | same |
| manufacturer | `Rockchip` | same |
| product | `USB Disk eMMC`, `USB Disk SD`, `USB Disk NVMe` | same |
| serial number | 56 digits: board (8), unit (16), token (32) | unit (16) |
| SCSI INQUIRY vendor | `Rockchip`, all 8 characters | same |
| SCSI INQUIRY product | the USB product above; never more than 16 characters | same |
| SCSI INQUIRY revision | `1.0` | same |
| SCSI unit serial number (page 80h) | the USB serial number | same |

All digits are 0-9 and A-F.

**The USB ID changes over time**, so do not look for one ID alone: take the
manufacturer and the product, with any of these IDs, and expect new ones.

| USB ID | Where |
|---|---|
| 1d6b:0104 | edk2-rk3576 0.7.0 and later, until the project has an ID of its own. The Linux Foundation's ID for a multifunction gadget; many other devices show it |
| 1209:ED2D | asked for as the project's own ID ([pid.codes 1490](https://github.com/pidcodes/pidcodes.github.com/pull/1490)) |
| 1209:0001 | test builds only, never released |

**The name is for people and proves nothing**: any disk may carry it. Use the
names and the serial number to find candidates, and write only to a disk whose
info block has your token (or, for a session from the menu, whose code the user
has confirmed).

What people see, by the way each system makes its names; not looked at on a
real system yet:

| System | Name |
|---|---|
| Windows, Disk Management and Device Manager | `Rockchip USB Disk eMMC USB Device` |
| macOS, Disk Utility | `Rockchip USB Disk eMMC Media` |
| Linux, `lsblk -o VENDOR,MODEL` | `Rockchip`, `USB Disk eMMC` |
| Linux, `/dev/disk/by-id/` | `usb-Rockchip_USB_Disk_eMMC_` and the serial number |

The disk is removable (RMB in INQUIRY), so Linux and Windows treat it like a
USB stick; writing to the whole disk still needs administrator rights on every
system. It has exactly the size of the storage: for an eMMC its
user area, without the boot partitions. It is one logical unit.

| Board | ID | Firmware on | Protected sectors (end not included) |
|---|---|---|---|
| TaishanPi 3M | 35760001 | eMMC | 34 to 16383, 16384 to 65536 |
| ArmSoM CM5-IO | 35760002 | eMMC or SD | 34 to 16383, 16384 to 65536 |
| ROCK 4D | 35760003 | SPI NOR | none: the flash is never shown as a disk |
| TaishanPi 4M | 35880001 | eMMC | 34 to 2047, 2048 to 18432 |
| TaishanPi 1M | 35660001 | eMMC | 34 to 8192, 20480 to 30719 |

## The info block

**Read exactly the block, 4096 bytes at byte 0x7000, as one uncached read**
(Linux `O_DIRECT`; macOS `/dev/rdiskN`; Windows `FILE_FLAG_NO_BUFFERING`).
The answer is made by the firmware. Any other read that touches the place, a
longer one or one that goes on where the last read ended, returns what is
really stored there. So a backup or a verify is never falsified. If the magic
is missing, read something else and try again: another program may have read
just before you.

| Byte | Size | Field |
|---|---|---|
| 0 | 8 | `USBDINFO` |
| 8 | 4 | version, 1 |
| 12 | 4 | board ID |
| 16 | 4 | highest request version the firmware takes |
| 20 | 4 | flags: bit 0 a session is running, bit 1 the PC can write, bit 2 whole disk, bit 3 started by a request |
| 24 | 4 | storage: 1 eMMC, 2 SD card, 3 NVMe, 4 UFS, 5 SATA |
| 28 | 4 | USB link now: 5000, 480 or 12 Mb/s |
| 32 | 8 | size of the disk in bytes |
| 40 | 4 | block size of the disk: 512 to 4096 |
| 44 | 4 | number of protected regions, 0 to 4 |
| 48 | 64 | the regions: first byte (8), end, not included (8) |
| 112 | 16 | token |
| 128 | 16 | unit, ASCII |
| 144 | 8 | the code on the board's screen: 6 ASCII digits, then zeros |
| 152 | 4 | timeout in seconds, 0 for a session from the menu |
| 156 | 4 | idle limit in seconds |
| 160 | 32 | board name, ASCII |
| 192 | 64 | firmware version, ASCII |
| 256 | 16 | zero here; see "The card" |
| 272 | 236 | zero |
| 508 | 4 | CRC-32 |

## The card

Sector 60 of a firmware image, and of the storage it was written to, holds the
same structure with session fields (flags, storage, link, size, block size,
token, unit, code, timeout) zero, the regions of the firmware's own storage,
and:

| Byte | Size | Field |
|---|---|---|
| 256 | 8 | first byte of the firmware's FIT on its storage |
| 264 | 4 | 4096 |
| 268 | 4 | CRC-32 of the 4096 bytes there |

**Check that CRC against the same storage or image.** The first 4 KiB of the
FIT have the build time and the sizes and hashes of its parts. A card left
over from another firmware, for example beside an older one that was written
from sector 64 on, does not match and does not count. The build puts the card
in; the firmware never writes it. Sector 60 is at byte 0x7800 of an image that
starts at sector 0, and at 0x3400 of one that starts at sector 34.

For the running session only the info block counts, not the card.

## A session from the menu

A session started from the menu has no token of yours. The firmware makes
one, and the screen shows six digits. Read them from the info block, show them
in the app, and let the user confirm that the board shows the same. The other
way round, typing them in, works too. Then use the token from the info block.

## A session for a person

With bit 3 the program on the PC only starts the mode, and somebody copies
files or repairs a system with the PC's own tools. The card says whether the
firmware takes it: request version 2 or later. Different from an installer's
session:

- The program needs no rights and never opens the disk. The disk has the token
  in its serial number.
- With bit 0, writes are taken at once, without a read of the info block. The
  protected regions stay refused, "write protected". Without bit 0 every write
  is refused, and the disk says that it is read only.
- There is no idle limit. The timeout counts while no PC uses the disk: before
  it is plugged in, after the cable came out, and while the PC sleeps. Use 600
  seconds.
- Ejecting the disk on the PC ends it, and the board restarts. So do Esc twice on
  the board and the command "restart".

A disk with 4096-byte blocks may be shown.

## Writing

- In an installer's session, **every write is refused until the info
  block was read** ("write protected"). A PC, or the host of a virtual machine,
  that gets the disk first can mount and read it, but changes nothing. The disk
  does not report itself as write protected meanwhile, because systems remember
  that.
- After that the disk takes writes in any order from its first byte, whatever is or is
  not on it. The firmware has let go of its partition and file system drivers
  by then: it never reads the partition table again, repairs nothing and
  writes nothing of its own. The new table counts after the restart.
- Write the partition table last. A session that breaks off then leaves no
  table that points at half a system.
- A write command that touches a protected region is refused whole, with
  "write protected". Nothing of it is written. Split your writes at the regions.
- Protected are the firmware, its settings and the block. Open stay the
  partition table (sectors 0 to 33) and the places of the
  Armbian one-shot start: its request sector and its U-Boot slot.
- A new image must not have partitions in the protected regions.
- **Whole disk** removes the protection for this session. The firmware runs
  from memory, loads nothing from the disk, has saved its settings and stopped
  saving, and ends with a plain reset. The saved settings are overwritten
  with the image. The order below matters.
- A successful status means that the disk took the data, a successful
  SYNCHRONIZE CACHE or command that it was flushed. The disk reports a write
  cache that is on (MODE SENSE page 08h, WCE = 1), alone and in "all pages",
  so that every system sends SYNCHRONIZE CACHE.
- Read back with uncached reads. Mount nothing while you write.

### The order for a whole disk

What stands at sector 64 while the session breaks off decides whether MaskROM
can still be reached (see "MaskROM"). So, on the firmware's storage:

1. write zeros to sectors 64 to 71, and flush;
2. write everything but sectors 64 to 71 of the image, and flush;
3. verify;
4. write sectors 64 to 71 of the image, flush, and read them back.

Until step 4 there is no loader, and the boot ROM ends in MaskROM by itself.

## Ending

Write exactly the block, as one uncached write:

| Byte | Size | Field |
|---|---|---|
| 0 | 8 | `USBDCMD` and a zero |
| 8 | 4 | version, 1 |
| 12 | 4 | 1 restart, 2 restart into MaskROM |
| 16 | 16 | the token |
| 32 | 476 | zero |
| 508 | 4 | CRC-32 |

The firmware flushes the disk, answers, leaves the bus after about 1.5 seconds
and resets 3 seconds later. If the flush fails, the write fails and the session goes on.
A block with the wrong token or CRC is no command: it is an ordinary write,
and refused where the place is protected. A read-only session takes no
commands. Ejecting the disk is the same as "restart".

The session also ends by itself. Everything written is flushed first.

| When | After | Then |
|---|---|---|
| nobody has read the info block yet | the timeout | the timeout action |
| the PC is gone (cable, sleep, restart) | the timeout | the timeout action |
| no read or write | the idle limit, 600 s | the timeout action |
| Esc twice on the board | at once | restart |

The timeout cannot fire while the app writes: it counts only before the info
block is read and while the PC is gone, and each read or write restarts the
idle limit. After the end the disk leaves the bus, like a pulled cable. A
later write fails with an I/O error or "no such device", never with success,
and nothing of it is stored. A write without a status counts as not stored.
Everything confirmed earlier was flushed before the restart.

A PC that only looks at the disk, as every system does, does not count. Read
the info block at least every 5 minutes during a long pause. These limits do
not apply to a session from the menu.

A power cycle afterwards starts the board normally.

## MaskROM

The end into MaskROM uses the reset of "Reset to MaskROM" in the boot menu:
EF08A53Ch in the boot mode register, then a reset. Who acts on the register?

| SoC | Register | First loader stage (DDR init, from sector 64) | Boot ROM itself |
|---|---|---|---|
| RK3576: 3M, CM5-IO, ROCK 4D | 26024040h | yes | yes, says TF-A: it hands the value on in OS_REG0 for the boot ROM |
| RK3588: 4M | FD588080h | yes | no, says U-Boot |
| RK3566: 1M | FDC20200h | yes | no, says U-Boot |

"Yes" for the first stage was read from the code in our images: as its very
first step it compares the register with the value and returns to the boot
ROM, without a reset, and the boot ROM then waits on USB. U-Boot's bootrom.c
says of the boot ROM in general that it never looks at the register. The first
stage comes from the disk. So:

| At sector 64 | The end into MaskROM |
|---|---|
| our loader: every session without "whole disk", and ROCK 4D always (its loader is on the SPI flash) | works, as from the menu |
| no loader: a whole disk session before step 4 | works: the boot ROM finds nothing to start. An SD card with a loader for the same SoC would start instead: take it out |
| the new image's loader with Rockchip's DDR init, such as Armbian's | expected to work, the same check |
| another loader, or half a one | do not rely on it |

The menu entry has been used on the TaishanPi 3M, 4M and 1M; no test of it is
recorded for the CM5-IO and the ROCK 4D. No whole disk case has run on a board.

## After the restart

The settings are kept, so old boot entries may point at partitions that are
gone. The firmware skips them and looks for `\EFI\BOOT\BOOTAA64.EFI`: put one
on the new EFI system partition.

## Why the place is free

| Layout | What is around it |
|---|---|
| partition table | sector 0, header in 1, entries in 2 to 33 |
| **the block** | **56 to 63** |
| boot ROM, eMMC, SD card and SPI NOR, all five boards | first loader at sector 64 |
| RK3576 on eMMC or SD | FIT from 16384 with the settings inside, Armbian request 16383, slot 65536 |
| ROCK 4D, SPI NOR (sector = byte / 512) | FIT from 768, settings 32256 to the end |
| TaishanPi 4M | Armbian request 2047, FIT from 2048, settings 15872 to 16255 |
| TaishanPi 1M | slot 8192, FIT from 20480 with the settings at 26368, Armbian request 30719 |

The images of the 3M, 4M and 1M were checked: sectors 34 to 63 are zero
before the build puts the card in.
It is a whole 4 KiB erase block of the SPI flash and a whole block of a disk
with 4096-byte blocks. A partition may in theory start at sector 34; no image
used on these boards does.

On a disk that does not hold the firmware the place belongs to the disk. Only
the exact read above is answered specially, and only an exact write with a
valid token and CRC is taken as a command.

## Security

A request shows a disk to a PC without anybody pressing a key on the board.
That is acceptable for these reasons:

- Writing one needs write access to the raw boot storage: MaskROM, or
  administrator rights in the running system. Either could already read and
  replace everything on it, and the menu offers the same to anybody at the board.
- It is read only from the storage the firmware itself started from. A USB
  stick, another disk or the network cannot carry one.
- It works once, for one named storage, and needs a cable to a PC at the
  board's port. Unclaimed, it is over after 10 minutes at most.
- The screen shows the whole time that an installer asked for it, which
  storage, whether the PC can write, the code and the time left. Esc stops it.
- The token tells the PC which board it has. It is not a password: any PC on
  the cable can read it. Encrypted data (BitLocker, LUKS) stays encrypted.

What remains: malicious software with administrator rights could make the
next restart expose the disk to whoever holds the cable. It could as well send
the data away directly.

## Test vectors

Bytes up to the last one that is not zero; token 10 11 12 ... 1F.
`usb-disk-auto.py vectors` prints them.

```
request, eMMC, write, 120 s
  555342444155544f01000000010000000100000078000000101112131415161718191a1b1c1d1e1f
  CRC-32 C6B39F07
request, eMMC, write + whole disk + MaskROM at timeout, 300 s
  555342444155544f0100000001000000070000002c010000101112131415161718191a1b1c1d1e1f
  CRC-32 B9D6A653
request, eMMC, a person, read only, 600 s
  555342444155544f02000000010000000800000058020000101112131415161718191a1b1c1d1e1f
  CRC-32 CD944343
command, end into MaskROM
  55534244434d44000100000002000000101112131415161718191a1b1c1d1e1f
  CRC-32 47CC0AFE
card, TaishanPi 4M, FIT head of 4096 zeros
  55534244494e464f01000000010088350200000000000000000000000000000000000000000000000000000002000000004400000000000000fe0f00000000000000100000000000000090000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000580200005461697368616e506920344d00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000001000000000000010000011001cc7
  CRC-32 C994709D
```
