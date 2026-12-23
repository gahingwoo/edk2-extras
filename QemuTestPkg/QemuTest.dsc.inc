## @file
#  What a test image has on top of ArmVirtQemu.dsc.  A platform's .dsc is:
#
#    [Defines]            PLATFORM_NAME, OUTPUT_DIRECTORY, FLASH_DEFINITION ...
#    !include ArmVirtPkg/ArmVirtQemu.dsc
#    !include QemuTestPkg/QemuTest.dsc.inc
#    [Defines]            the same names again: the last value counts
#    ... its own libraries, PCDs and drivers
#
#  Copyright (c) 2026, Jiaxing Hu <gahing@gahingwoo.com>
#
#  SPDX-License-Identifier: BSD-2-Clause-Patent
##

[LibraryClasses.common]
  DmaLib|EmbeddedPkg/Library/CoherentDmaLib/CoherentDmaLib.inf

[PcdsFixedAtBuild.common]
  # Fdf/Flash.fdf.inc
  gUefiOvmfPkgTokenSpaceGuid.PcdOvmfFirmwareFdSize|0x400000

  # As the board firmware has it (Rockchip.dsc.inc of edk2-rk3576)
  gEfiMdePkgTokenSpaceGuid.PcdUefiVariableDefaultPlatformLangCodes|"en-US;zh-Hans"
  gEfiMdePkgTokenSpaceGuid.PcdUefiVariableDefaultLangCodes|"engzho"
  # F2 and Esc open setup (UiApp), not BootManagerMenuApp's popup
  gEfiMdeModulePkgTokenSpaceGuid.PcdBootManagerMenuFile|{ 0x21, 0xaa, 0x2c, 0x46, 0x14, 0x76, 0x03, 0x45, 0x83, 0x6e, 0x8a, 0xb6, 0xf4, 0x66, 0x23, 0x31 }

[Components.common]
  QemuTestPkg/Drivers/QemuTestDxe/QemuTestDxe.inf
  QemuTestPkg/Applications/TestLoader/TestLoader.inf

  #
  # A component listed again replaces the one above it.
  #
  # Nothing here is signed or hashed: no OpenSSL to fetch and build.
  #
  SecurityPkg/Hash2DxeCrypto/Hash2DxeCrypto.inf {
    <LibraryClasses>
      BaseCryptLib|CryptoPkg/Library/BaseCryptLibNull/BaseCryptLibNull.inf
  }

  MdeModulePkg/Bus/Usb/UsbMouseDxe/UsbMouseDxe.inf
  MdeModulePkg/Bus/Usb/UsbMouseAbsolutePointerDxe/UsbMouseAbsolutePointerDxe.inf

  # The SD card of a test machine (sdhci-pci)
  MdeModulePkg/Bus/Pci/SdMmcPciHcDxe/SdMmcPciHcDxe.inf
  MdeModulePkg/Bus/Sd/SdDxe/SdDxe.inf
