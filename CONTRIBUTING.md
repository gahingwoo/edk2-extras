# How to help

English | [简体中文](CONTRIBUTING.zh-CN.md)

This is a small repository: a few EDK2 drivers that work on any board, with
tests that need only gcc. A good place for a first change.

A bug: open an [issue](https://github.com/gahingwoo/edk2-extras/issues/new)
and name the board. A page that was wrong: the pencil on GitHub is enough.

## Get it and test it

On Linux (or WSL), with git, gcc, make and python3:

```sh
git clone https://github.com/gahingwoo/edk2-extras
cd edk2-extras
scripts/tests/run.sh          # 15 seconds
```

## Build it and try it on a board

The drivers become part of a firmware. Build one that uses them, with your
copy in place of its submodule:

```sh
git clone https://github.com/gahingwoo/edk2-rk3588
cd edk2-rk3588
git submodule update --init --depth 1
git -C edk2 submodule update --init --depth 1
git -C edk2-extras fetch /path/to/your/edk2-extras your-branch
git -C edk2-extras checkout FETCH_HEAD
./build.sh --device tspi-4m --release Release --extras
```

How to write it to a board, and the way back when it does not start:
[edk2-rk3588](https://github.com/gahingwoo/edk2-rk3588/blob/master/CONTRIBUTING.md),
or for the TaishanPi 1M
[quartz64_uefi](https://github.com/gahingwoo/quartz64_uefi/blob/tspi1m-v2/CONTRIBUTING.md).

## Send a pull request

`git commit -s`, push, open it against `main`. One topic each; a draft with a
question is fine. "Not tested on a board" is a fine answer. A new source file
starts with an `SPDX-License-Identifier` line.

`contributor / check` runs by itself, a minute; when GitHub is busy it waits
longer. If it is red, the summary of its run says what to do. Your first pull
request waits for a maintainer to start the check.

`-s` adds a Signed-off-by line: you wrote this or may pass it on
([DCO](https://developercertificate.org/)). Forgot it?
`git rebase --signoff origin/main`. You stay the author of your commits.

## Where things are

| You want to change | Look in |
| --- | --- |
| The on-screen keyboard | `ExtrasPkg/Drivers/OnScreenKeyboardDxe` |
| A Chinese character that shows as a box | `scripts/gen-zh-hans-font.py`, [how](README.md#zh-hans-strings-and-glyphs) |
| Screenshots, the debug report | `ExtrasPkg/Drivers/ScreenshotDxe`, `ExtrasPkg/Drivers/DebugReportDxe` |
| The board as a USB disk | `ExtrasPkg/Drivers/UsbDiskModeDxe`, its test `scripts/tests/usb-disk-host` |

What each driver does and what a platform has to provide: [README](README.md).
The check all our repositories share: [contributor-ci](docs/contributor-ci.md).
