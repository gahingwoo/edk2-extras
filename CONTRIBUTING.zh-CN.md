# 参与进来

[English](CONTRIBUTING.md) | 简体中文

这是个小仓库：几个在任何板子上都能用的 EDK2 驱动，测试只需要 gcc。很适合第一次改代码。

发现问题：开一个 [issue](https://github.com/gahingwoo/edk2-extras/issues/new)，写上是哪块板子，中文也可以。哪一页写错了，直接点 GitHub 上的铅笔图标。

## 下载和测试

在 Linux（或 WSL）上，需要 git、gcc、make 和 python3：

```sh
git clone https://github.com/gahingwoo/edk2-extras
cd edk2-extras
scripts/tests/run.sh          # 15 秒
```

## 编译并在板子上试

这些驱动要编进固件里。找一个用到它们的固件，把其中的子模块换成你的版本：

```sh
git clone https://github.com/gahingwoo/edk2-rk3588
cd edk2-rk3588
git submodule update --init --depth 1
git -C edk2 submodule update --init --depth 1
git -C edk2-extras fetch /path/to/your/edk2-extras your-branch
git -C edk2-extras checkout FETCH_HEAD
./build.sh --device tspi-4m --release Release --extras
```

怎样写到板子上、启动不了怎么恢复：见 [edk2-rk3588](https://github.com/gahingwoo/edk2-rk3588/blob/master/CONTRIBUTING.zh-CN.md)，泰山派 1M 见 [quartz64_uefi](https://github.com/gahingwoo/quartz64_uefi/blob/tspi1m-v2/CONTRIBUTING.zh-CN.md)。

## 提交 PR

`git commit -s`，推送，向 `main` 开 PR。一个 PR 只做一件事；带着问题的草稿也可以。“没有上板测试”也完全可以。新的源文件第一行写 `SPDX-License-Identifier`。

`contributor / check` 会自动运行，一分钟，GitHub 繁忙时要多等一会儿。变红了，看那次运行的 summary，上面写着怎么办。第一次提 PR 要等维护者点一下才开始检查。

`-s` 会加一行 Signed-off-by，意思是代码是你写的，或者你有权提交（[DCO](https://developercertificate.org/)）。忘了加？`git rebase --signoff origin/main`。提交的作者始终是你。

## 代码在哪里

| 想改什么 | 看哪里 |
| --- | --- |
| 屏幕键盘 | `ExtrasPkg/Drivers/OnScreenKeyboardDxe` |
| 某个汉字显示成方框 | `scripts/gen-zh-hans-font.py`，[方法](README.md#zh-hans-strings-and-glyphs)（英文） |
| 截图、调试报告 | `ExtrasPkg/Drivers/ScreenshotDxe`、`ExtrasPkg/Drivers/DebugReportDxe` |
| 把板子当作 USB 磁盘 | `ExtrasPkg/Drivers/UsbDiskModeDxe`，测试在 `scripts/tests/usb-disk-host` |

每个驱动做什么、平台要提供什么：[README](README.md)（英文）。各仓库共用的检查：[contributor-ci](docs/contributor-ci.md)（英文）。
