# Tests without a board

```sh
scripts/tests/run.sh
```

It needs gcc, make, git and python3 and takes under a minute. `scripts/tests/run.sh osk` runs only the tests with "osk" in their name. The same script runs for every push and pull request.

| Test | What it catches |
| --- | --- |
| `strings-and-font` | a Chinese string with a character the font does not have |
| `consumers` | the same for the strings of the firmware trees that use this repository, and a file they name that is gone |
| `bcd-host` | the name of a Windows from its BCD store, damaged stores too, and which entry is the default |
| `windows-target-host` | which remembered boot target is a Windows |
| `boot-entry-host` | a boot entry deleted while its drive is only unplugged, or kept when its partition is gone; the wrong drive named for U-Boot |
| `osk-toggle-host` | where the on-screen keyboard's key is on each screen size |
| `usb-disk-host` | USB disk mode: commands, transfers, a write that fails |

**A new test** is a folder here with a `Makefile` that has a `run` target.
