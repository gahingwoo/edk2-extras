# edk2-extras

Board-independent EDK2 drivers for the Rockchip UEFI ports. They work
through GOP, HII and the pointer protocols only, so any platform with a
screen can use them. [quartz64_uefi](https://github.com/gahingwoo/quartz64_uefi)
and [edk2-rk3588](https://github.com/gahingwoo/edk2-rk3588) build them from
this repository; [edk2-rk3576](https://github.com/gahingwoo/edk2-rk3576) still
has its own copies. USB disk mode also needs a DWC3 USB controller.

## What is in it

| Path | What it does |
| --- | --- |
| `ExtrasPkg/Drivers/OnScreenKeyboardDxe` | On-screen keyboard for a board with a touch screen or a mouse and no keyboard. Its keys go into ConIn. Draws nothing without a pointer device. |
| `ExtrasPkg/Drivers/ZhHansFontDxe` | Adds the wide glyphs the Simplified Chinese (`zh-Hans`) strings use to the HII font database. |
| `ExtrasPkg/Drivers/ScreenshotDxe` | Ctrl+Alt+F12 (F12 on serial) saves the screen as a PNG under `\uefi-screenshots` on a USB stick. Produces the screenshot protocol. |
| `ExtrasPkg/Drivers/DebugReportDxe` | Device Manager > Debug Report, or Ctrl+Alt+F11: saves a summary, ACPI tables, the device tree, screenshots of every setup page and the firmware log to `\uefi-debug` on a USB stick. Needs ScreenshotDxe for the pictures. |
| `ExtrasPkg/Drivers/UsbDiskModeDxe` | Device Manager > USB Disk Mode: shows the eMMC, an NVMe drive or an SD card to a PC as a USB disk (USB 3 or USB 2). Needs two small protocols from the platform, see below. |
| `ExtrasPkg/Library/BootEntryLib` | For a platform's boot manager: deletes the boot entries of partitions that are gone from an eMMC or NVMe drive that is there, and says whether an entry's partition is connected and which drive has a system U-Boot can start, and which one it takes. |
| `ExtrasPkg/Library/SystemListLib` | For a platform's boot manager: draws the list of systems to start in a size that suits the screen, with the logo, the board, the version and a QR code above it, as plain text on a serial console, and takes keys, touches and clicks. |
| `ExtrasPkg/Library/MemLogDebugLib`, `MemLogPlatformPeiLib` | Optional: keep the DEBUG output in memory too, for the report's `firmware-log.txt`. |
| `ExtrasPkg/Include/Protocol/RockchipOnScreenKeyboard.h` | The keyboard's protocol for touch screen drivers, plus the click protocols the patched setup browser uses. |
| `ExtrasPkg/Include/Protocol/RockchipScreenshot.h` | The screenshot protocol. The keyboard hides itself while a screenshot driver that produces it takes a picture. |
| `scripts/gen-zh-hans-font.py` | Checks a platform's zh-Hans strings and regenerates the glyph table. |

The protocol names keep the `Rockchip` prefix they had in RockchipPkg, so
existing users build unchanged.

## Add it to a platform

1. Add the submodule:

   ```sh
   git submodule add https://github.com/gahingwoo/edk2-extras third_party/edk2-extras
   ```

2. Put it on `PACKAGES_PATH` in the build script:

   ```sh
   export PACKAGES_PATH="$WORKSPACE:$EDK2:$WORKSPACE/third_party/edk2-extras:..."
   ```

3. In the platform `.dsc`, `[Components]`:

   ```
   !if $(OSK_ENABLE) == TRUE
     ExtrasPkg/Drivers/OnScreenKeyboardDxe/OnScreenKeyboardDxe.inf
   !endif
   !if $(ZH_HANS_ENABLE) == TRUE
     ExtrasPkg/Drivers/ZhHansFontDxe/ZhHansFontDxe.inf
   !endif
   ```

   and in the `.fdf`, in the DXE firmware volume:

   ```
   !if $(OSK_ENABLE) == TRUE
     INF ExtrasPkg/Drivers/OnScreenKeyboardDxe/OnScreenKeyboardDxe.inf
   !endif
   !if $(ZH_HANS_ENABLE) == TRUE
     INF ExtrasPkg/Drivers/ZhHansFontDxe/ZhHansFontDxe.inf
   !endif
   ```

   `OSK_ENABLE` and `ZH_HANS_ENABLE` are the platform's own defines (set them
   in `[Defines]` or with `build -D`); edk2-rk3576 uses these names, default
   `TRUE`.

4. For Chinese menus, offer the language in `[PcdsFixedAtBuild]`:

   ```
   gEfiMdePkgTokenSpaceGuid.PcdUefiVariableDefaultPlatformLangCodes|"en-US;zh-Hans"
   gEfiMdePkgTokenSpaceGuid.PcdUefiVariableDefaultLangCodes|"engzho"
   ```

   Without ZhHansFontDxe, leave zh-Hans out of both lists.

## Debug report

In `[Components]` and the DXE firmware volume, add
`ExtrasPkg/Drivers/ScreenshotDxe/ScreenshotDxe.inf` and
`ExtrasPkg/Drivers/DebugReportDxe/DebugReportDxe.inf`. DebugReportDxe needs
`MemDebugLogLib|OvmfPkg/Library/MemDebugLogLib/MemDebugLogDxeLib.inf`
(as a `<LibraryClasses>` override if the platform has no MemDebugLogLib).

PCDs (`ExtrasPkg.dec`): `PcdDebugReportTitle` and `PcdDebugReportSoc` name
the platform in the report; `PcdScreenshotTarget` picks where screenshots
go (0 automatic, 1 USB only, 2 SD only, 3 internal only). Make it dynamic
to drive it from a setup option.

For `firmware-log.txt`, a platform built on ArmPlatformPkg PrePi also sets
`DebugLib` to `MemLogDebugLib`, `PlatformPeiLib` (SEC) to
`MemLogPlatformPeiLib`, `MemDebugLogLib` to the matching OvmfPkg instances
(SEC, DXE) and `gUefiOvmfPkgTokenSpaceGuid.PcdMemDebugLogPages`. Keep it
optional: the extra write per DEBUG print once made USB time out on an
RK3576 board, fixed by giving the USB drivers the plain serial `DebugLib`.

A module of the platform that includes `RockchipOnScreenKeyboard.h` or
`RockchipScreenshot.h` lists `ExtrasPkg/ExtrasPkg.dec` under `[Packages]`.

## Power key

`ExtrasPkg/Drivers/PowerKeyDxe/PowerKeyDxe.inf` switches the board off when its
power key is held for a second, anywhere in the firmware. A tap does nothing.
The key is on an RK806 PMIC; the platform gives the way to its registers with a
`PowerKeyPmicLib` (`Include/Library/PowerKeyPmicLib.h`, two functions, SPI or
I2C). The driver only reads, and stops when an operating system takes over. A
driver that must not be switched off in the middle takes the key
(`Include/Protocol/PowerKey.h`), as USB disk mode does.

## USB disk mode

The board shows one storage device to a PC as an ordinary USB mass storage
disk, so an OS image can be written with any tool on any PC. Everything
except the board's own wiring is in `UsbDiskModeDxe`: SCSI, Bulk-Only
Transport, the DWC3 controller in device mode, the pages and the texts.

The platform provides, for a port whose controller is a DWC3:

1. `gExtrasUsbDevicePortProtocolGuid` (`Include/Protocol/UsbDevicePort.h`):
   base address, name of the port, and four functions.
   `Enter` takes the port from the host stack (open its PCI I/O protocol
   `EXCLUSIVE`) and turns VBUS off. `GetState` says whether a PC is plugged
   in and which way round. `Connect` sets up the PHYs, resets the core and
   sets VBUS valid. `Disconnect` clears it.
2. `gExtrasDiskHandoverProtocolGuid` (`Include/Protocol/DiskHandover.h`),
   from the driver that saves the UEFI variables: it saves what is pending
   and then writes nothing until the reset. Without it only read-only mode
   is offered.
3. In the `.dsc`, `DmaLib` (`NonCoherentDmaLib` when USB is not cache
   coherent) and `ExtrasPkg/Drivers/UsbDiskModeDxe/UsbDiskModeDxe.inf`; the
   same `INF` in the DXE firmware volume.
4. `PcdUsbDiskVendorId` and `PcdUsbDiskProductId`. The defaults are a
   pid.codes test ID and must not be released: set others in the `.dsc`.

5. Optional, for an installer on the PC ([docs/USB-DISK-AUTO.md](docs/USB-DISK-AUTO.md)):
   `gExtrasUsbDiskPlatformProtocolGuid` (`Include/Protocol/UsbDiskAuto.h`),
   two calls in the boot manager, and `scripts/usb-disk-auto.py stamp` on
   every image the build makes.

With `SuperSpeedLanes` false the port runs at high speed. With it true,
SuperSpeed is tried first; a port, cable or PC without it connects at high
speed, and so does a link that keeps failing (`LinkWatch.h`).

The mode always ends with a reset: the firmware's picture of the disk is out
of date by then.

`make -C scripts/tests/usb-disk-host run` tests it on a PC, with the
controller replaced by a model.

## zh-Hans strings and glyphs

Each platform keeps its own translations in its own `.uni` files. Wide
characters must sit between `\wide` and `\narrow`, and every string of a
`.uni` file that defines zh-Hans needs a zh-Hans entry (the setup browser
does not fall back to English).

![The TaishanPi 1M setup front page in Simplified Chinese](docs/imgs/tspi1m-setup-zh-hans.png)

Check a platform tree against the glyph table (CI-friendly, no network):

```sh
python3 third_party/edk2-extras/scripts/gen-zh-hans-font.py check \
    --root . --edk2 third_party/edk2
```

`--root` is repeatable. Text added to TianoCore `.uni` files through
`<root>/patches/*.patch` and `<root>/edk2-ui-patches/*.patch` is checked too.

When a string needs a character the table lacks, regenerate it here and
commit the new `ZhHansGlyphs.c` to this repository:

```sh
python3 scripts/gen-zh-hans-font.py generate --root /path/to/platform \
    --edk2 /path/to/platform/third_party/edk2
```

`generate` keeps the glyphs already in the table, because other platforms
may use them. `--prune` drops unused ones; use it only with every
platform's tree given as `--root`.

## Setup browser clicks (optional)

The keyboard also turns mouse and touch clicks into "select this entry" in
the setup browser. That needs three TianoCore patches the platform applies
to its EDK2 tree: `0013`, `0014` and `0015` in edk2-rk3576's `patches/`.
Without them the keyboard works the same and clicks act as Enter.

## Standalone build

```sh
build -p ExtrasPkg/ExtrasPkg.dsc -a AARCH64 -t GCC -b RELEASE
```

## Help

Test, build and send a change: [CONTRIBUTING](CONTRIBUTING.md)
([简体中文](CONTRIBUTING.zh-CN.md)).

## License

BSD-2-Clause-Patent, see [LICENSE](LICENSE). The glyph bitmaps in
`ZhHansGlyphs.c` are a subset of GNU Unifont, under
`OFL-1.1 OR GPL-2.0-or-later WITH Font-exception-2.0`
(`ExtrasPkg/Drivers/ZhHansFontDxe/OFL-1.1.txt`). `ScreenshotDxe` contains
LodePNG, under the Zlib licence.
