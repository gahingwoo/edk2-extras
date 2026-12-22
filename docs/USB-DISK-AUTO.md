# USB disk mode for an installer: the contract

Version 1. An installer on a PC (Maskrom Studio) writes the firmware and a
small request over MaskROM and resets the board. The firmware then shows the
wanted storage as a USB disk, at USB 3 speed where the board has it, without
a key press. The installer writes the image, ends the session, and the board
starts the new system.

Status: this text is the interface. The firmware side is being written on the
branch `usb-disk-auto`; nothing of it has run on a board yet.

`scripts/usb-disk-auto.py` makes and decodes every block described here.
All numbers are little endian. A sector is 512 bytes, also on disks with
larger blocks. "The block" is always the same 4096 bytes:

> **bytes 0x7000 to 0x7FFF, sectors 56 to 63**

It has three uses: the request on the firmware's storage, the info block and
commands on the open USB disk, and the info block inside a firmware image.
Each structure is 512 bytes with a CRC-32 (IEEE, as in GPT and zlib) of bytes
0 to 507 at byte 508. The other 3584 bytes are zero.

## The steps

1. **Does this firmware know the contract?** Read the block from the firmware
   image (or over MaskROM from the board). `USBDINFO` with a good CRC and
   request version 1 or later: yes. Anything else: use the classic transfer.
   The place counts from sector 0 of the disk: in an image file that starts at
   sector 34 it is at byte 0x2C00, and one that starts at sector 64 has none.
2. Over MaskROM: write the firmware, then **the request last**, 8 sectors at
   sector 56 of the storage the firmware starts from. An image that starts at
   sector 34 covers this place; one that starts at sector 64 does not.
   ROCK 4D: this is the SPI NOR flash, not the disk to be written.
3. Reset the board. Wait for the USB disk with your token in its serial number.
4. Open it, read the info block, compare token and board, read the protected
   regions and the link speed.
5. Write and verify, leaving out the protected regions.
6. End: write the command "restart", or eject the disk.
7. No disk within the timeout plus 40 seconds: classic transfer. With the
   request flag "MaskROM at timeout" the board is back in MaskROM by itself.

## The request

| Byte | Size | Field |
|---|---|---|
| 0 | 8 | `USBDAUTO` |
| 8 | 4 | version, 1 |
| 12 | 4 | storage: 1 eMMC, 2 SD card, 3 NVMe |
| 16 | 4 | flags, below |
| 20 | 4 | timeout in seconds, 30 to 600 |
| 24 | 16 | token: random, not all zero, new for every request |
| 40 | 468 | zero |
| 508 | 4 | CRC-32 |

| Flag | Meaning |
|---|---|
| bit 0 | the PC can write; without it the disk is read only |
| bit 1 | whole disk: nothing is protected, for an image that replaces the firmware. Needs bit 0 |
| bit 2 | at a timeout go to MaskROM instead of restarting |

Everything is checked: a wrong CRC, an unknown version, storage or flag, a
nonzero reserved byte or a timeout out of range means there is no request.
The board then starts as always and writes nothing.

**One shot.** A valid request is erased, flushed and read back before
anything else happens. If it cannot be erased, the mode does not start. A
crash or power cut later therefore leads to a normal start. The firmware puts
its stored info block in the same place.

If the storage is not there, or there are two of that kind, the screen says so
for 10 seconds and the board takes the timeout action.

## Finding the disk

| | Installer's request | Started from the menu |
|---|---|---|
| USB ID | 1209:0001, a test ID that will change before a release | same |
| manufacturer | `UEFI` | same |
| product | `eMMC USB disk`, `SD USB disk`, `NVMe USB disk` | same |
| serial number | 56 digits: board (8), unit (16), token (32) | unit (16) |

All digits are 0-9 and A-F. Do not match on the USB ID alone: take the
manufacturer, the product and the serial number.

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
| 256 | 252 | zero |
| 508 | 4 | CRC-32 |

In a firmware image and on the board's storage the same structure has flags,
storage, link, size, token, unit and code zero; its regions are those of the
firmware's own storage. Take the regions from the running session.

**A session started from the menu** has no token of yours. The firmware makes
one, and the screen shows six digits. Read them from the info block, show them
in the app, and let the user confirm that the board shows the same. The other
way round, typing them in, works too. Then use the token from the info block.

## Writing

- The disk takes writes in any order from its first byte, whatever is or is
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
  saving, and ends with a plain reset. The saved settings are
  overwritten with the image. Broken off in the middle, the
  board may only start into MaskROM, or need its button.
- A successful status means that the disk took the data, a successful
  SYNCHRONIZE CACHE or command that it was flushed.
- Read back with uncached reads. Mount nothing while you write.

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

A PC that only looks at the disk, as every system does, does not count. Read
the info block at least every 5 minutes during a long pause. These limits do
not apply to a session from the menu.

**MaskROM** uses the reset that "Reset to MaskROM" in the boot menu uses:

| Board | How | From the menu |
|---|---|---|
| TaishanPi 3M | boot mode register, then TF-A resets into the boot ROM | in use |
| CM5-IO, ROCK 4D | the same code as the TaishanPi 3M | not recorded as tested |
| TaishanPi 4M | boot mode register, then a soft reset | in use |
| TaishanPi 1M | boot mode register, then a reset | tested |

The request is one shot as well: a power cycle starts the board normally. The
MaskROM device appears on the same port with the SoC's own USB ID.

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

The images of the 3M, 4M and 1M were checked: sectors 34 to 63 are zero.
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
command, end into MaskROM
  55534244434d44000100000002000000101112131415161718191a1b1c1d1e1f
  CRC-32 47CC0AFE
stored info block, TaishanPi 4M
  55534244494e464f01000000010088350100000000000000000000000000000000000000000000000000000002000000004400000000000000fe0f00000000000000100000000000000090000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000580200005461697368616e506920344d
  CRC-32 55E3DC38
```
