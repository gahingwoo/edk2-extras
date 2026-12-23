# QemuTestPkg

Boots a firmware image in QEMU's AArch64 `virt` machine and drives it: keys on the serial console, a USB keyboard and mouse, touches, disks, saved variables. A test fails when a text does not come in time, and at once on any assert or exception. CI runs it on every push (`.github/workflows/qemu-boot.yml`) and keeps the console text and the screenshots.

`Extras.dsc` has the drivers of ExtrasPkg on EDK2 as it is upstream. edk2-rk3576 builds its own image with this package: its display driver, touch driver, system picker and patches (`Platform/QemuTest` there).

## Run it

On Linux with `qemu-system-aarch64`, `mkfs.vfat` and mtools:

```sh
EDK2_DIR=/path/to/edk2 QemuTestPkg/Scripts/build.sh
fv=Build/QemuTestExtras/DEBUG_GCC/FV
QemuTestPkg/Scripts/test-extras.py --code $fv/QEMU_EFI.fd --vars $fv/QEMU_VARS.fd
```

Add names, or the start of names, to run only some (`--list` shows them). `build.sh` fetches EDK2 when `EDK2_DIR` does not exist.

Each test leaves in `qemu-boot-results/<name>`: `serial.log` (as it came), `console.txt` (without the escape sequences), screenshots and `result.txt`.

## Add a test

`Scripts/test-extras.py` has the tests, `Scripts/qemuboot.py` what they use: `Machine`, `Disk`, `VarStore`, `bcd()`, `edid()`. A fault that is known and not fixed yet is listed with `known=`; it is reported and does not fail the run.

What it does not show: anything of a real board, its display controller, storage controllers, clocks and timing.
