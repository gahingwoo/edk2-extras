# edk2-extras

Board-independent EDK2 drivers for the Rockchip UEFI ports. They work
through GOP, HII and the pointer protocols only, so any platform with a
screen can use them. [quartz64_uefi](https://github.com/gahingwoo/quartz64_uefi)
and [edk2-rk3588](https://github.com/gahingwoo/edk2-rk3588) build them from
this repository; [edk2-rk3576](https://github.com/gahingwoo/edk2-rk3576) still
has its own copies.

## What is in it

| Path | What it does |
| --- | --- |
| `ExtrasPkg/Drivers/OnScreenKeyboardDxe` | On-screen keyboard for a board with a touch screen or a mouse and no keyboard. Its keys go into ConIn. Draws nothing without a pointer device. |
| `ExtrasPkg/Drivers/ZhHansFontDxe` | Adds the wide glyphs the Simplified Chinese (`zh-Hans`) strings use to the HII font database. |
| `ExtrasPkg/Drivers/ScreenshotDxe` | Ctrl+Alt+F12 (F12 on serial) saves the screen as a PNG under `\uefi-screenshots` on a USB stick. Produces the screenshot protocol. |
| `ExtrasPkg/Drivers/DebugReportDxe` | Device Manager > Debug Report, or Ctrl+Alt+F11: saves a summary, ACPI tables, the device tree, screenshots of every setup page and the firmware log to `\uefi-debug` on a USB stick. Needs ScreenshotDxe for the pictures. |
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

## License

BSD-2-Clause-Patent, see [LICENSE](LICENSE). The glyph bitmaps in
`ZhHansGlyphs.c` are a subset of GNU Unifont, under
`OFL-1.1 OR GPL-2.0-or-later WITH Font-exception-2.0`
(`ExtrasPkg/Drivers/ZhHansFontDxe/OFL-1.1.txt`).
