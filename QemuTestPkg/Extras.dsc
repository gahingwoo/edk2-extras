## @file
#  A QEMU image with the drivers of ExtrasPkg on an EDK2 without any of the
#  board repositories' patches.  Built by Scripts/build.sh, driven by
#  Scripts/test-extras.py.
#
#  Copyright (c) 2026, Jiaxing Hu <gahing@gahingwoo.com>
#
#  SPDX-License-Identifier: BSD-2-Clause-Patent
##

[Defines]
  PLATFORM_NAME                  = QemuTestExtras
  PLATFORM_GUID                  = 0d7d9d0e-6b3e-4a26-8a5f-6f0f6a7a4b11
  PLATFORM_VERSION               = 0.1
  DSC_SPECIFICATION              = 0x00010005
  OUTPUT_DIRECTORY               = Build/QemuTestExtras
  SUPPORTED_ARCHITECTURES        = AARCH64
  BUILD_TARGETS                  = DEBUG|RELEASE|NOOPT
  SKUID_IDENTIFIER               = DEFAULT
  FLASH_DEFINITION               = QemuTestPkg/Extras.fdf

!include ArmVirtPkg/ArmVirtQemu.dsc
!include QemuTestPkg/QemuTest.dsc.inc

[Defines]
  PLATFORM_NAME                  = QemuTestExtras
  PLATFORM_GUID                  = 0d7d9d0e-6b3e-4a26-8a5f-6f0f6a7a4b11
  OUTPUT_DIRECTORY               = Build/QemuTestExtras
  FLASH_DEFINITION               = QemuTestPkg/Extras.fdf

[Components.common]
  ExtrasPkg/Drivers/OnScreenKeyboardDxe/OnScreenKeyboardDxe.inf
  ExtrasPkg/Drivers/ZhHansFontDxe/ZhHansFontDxe.inf
  ExtrasPkg/Drivers/ScreenshotDxe/ScreenshotDxe.inf
  ExtrasPkg/Drivers/DebugReportDxe/DebugReportDxe.inf {
    <LibraryClasses>
      # Its log is only there on a board; this says so instead of not linking.
      MemDebugLogLib|OvmfPkg/Library/MemDebugLogLib/MemDebugLogDxeLib.inf
  }
  ExtrasPkg/Drivers/UsbDiskModeDxe/UsbDiskModeDxe.inf
