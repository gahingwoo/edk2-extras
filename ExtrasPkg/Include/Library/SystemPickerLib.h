/** @file
 *
 *  The start list, for a platform's boot manager (PlatformBootManagerLib):
 *  finds the systems (each Windows, and the Armbian or Linux that Armbian's
 *  own U-Boot starts), keeps the default one first in BootOrder, lists them
 *  on the screen for a few seconds (SystemListLib), and has the setup page
 *  "Boot Settings".
 *
 *  What differs between the boards comes in through SYSTEM_PICKER_PLATFORM.
 *  In PlatformBootManagerLib:
 *
 *    BeforeConsole            SystemPickerInit ()
 *    AfterConsole, first      SystemPickerUsbDiskAuto ()
 *      disks connected        SystemPickerUsbDiskAuto ()
 *                             SystemPickerFindSystems ()
 *      last                   SystemPickerRun ()
 *    WaitCallback             SystemPickerCountdownKey ()
 *                             SystemPickerDrawNotice ()
 *
 *  The variables DefaultBootOs, OsPickerTimeout, BootStyle and StartLast
 *  (UINT8 each) have the vendor GUID SettingsGuid.  DefaultBoot.c, OsPicker.c and
 *  BootSettings.c in Library/SystemPickerLib say what they mean.
 *
 *  Copyright (c) 2026, Jiaxing Hu <gahing@gahingwoo.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#ifndef SYSTEM_PICKER_LIB_H_
#define SYSTEM_PICKER_LIB_H_

#include <Uefi.h>
#include <Library/BootEntryLib.h>

typedef struct {
  //
  // Beside the logo.  Qr as in SYSTEM_LIST (SystemListLib.h), or NULL.
  //
  CONST CHAR16                     *Board;
  CONST CHAR16                     *Version;
  CONST CHAR16                     *Link;
  CONST CHAR16                     *LinkMore;       // or NULL
  CONST UINT32                     *Qr;
  UINTN                            QrSize;

  EFI_GUID                         *SettingsGuid;

  //
  // SD card or eMMC, for a device path that does not say it, or NULL: they
  // all do.
  //
  BOOT_ENTRY_DRIVE_OF              DriveOf;

  /**
    Does a touch screen drive the keys?
  **/
  BOOLEAN    (EFIAPI *HasTouchKeys)(
    VOID
    );

  //
  // The application in the firmware volume that starts Armbian's U-Boot
  // once, or NULL: this board has none.  The rest of this group is only
  // looked at when there is one.
  //
  EFI_GUID                         *ArmbianFile;

  /**
    Can that application start a U-Boot now?  The disks are connected.

    @param[in,out] Name       what the boot option is called; it comes as
                              "Armbian (U-Boot)"
    @param[in]     NameChars  room in Name, with the NUL
  **/
  EFI_STATUS (EFIAPI *ProbeUBoot)(
    IN OUT CHAR16  *Name,
    IN     UINTN   NameChars
    );

  //
  // Where that U-Boot looks before its own order, or NULL.
  //
  CONST BOOT_ENTRY_UBOOT_FIRST     *UBootFirst;

  //
  // "Windows ..., no graphics driver, once".  HideGpu NULL: no such entry.
  //

  /**
    Will Windows see the GPU in this start?
  **/
  BOOLEAN    (EFIAPI *WindowsHasGpu)(
    VOID
    );

  /**
    TRUE hides the GPU from the system that is started next, FALSE takes
    that back, when it did not start.
  **/
  EFI_STATUS (EFIAPI *HideGpu)(
    IN BOOLEAN  Hide
    );

  //
  // An entry for each drive with a system for Armbian's U-Boot, not only for
  // the one it takes by itself.  SendUBootTo NULL: only that one.
  //

  /**
    Can the U-Boot be sent to one drive now?  Asked when there are two or more.
  **/
  BOOLEAN    (EFIAPI *UBootTakesDrive)(
    VOID
    );

  /**
    Before ArmbianFile is started from the list: the drive its U-Boot is to
    look at, BootEntryDriveUnknown for its own order.  A failure: another
    drive than Unknown is not started.
  **/
  EFI_STATUS (EFIAPI *SendUBootTo)(
    IN BOOT_ENTRY_DRIVE  Drive
    );

  //
  // TRUE: when ProbeUBoot () fails, no disk that comes later brings the
  // U-Boot, so no start waits for one.
  //
  BOOLEAN                          NoLateUBoot;
} SYSTEM_PICKER_PLATFORM;

/**
  Before every other function here.

  @param[in] Platform  has to stay
**/
VOID
EFIAPI
SystemPickerInit (
  IN CONST SYSTEM_PICKER_PLATFORM  *Platform
  );

/**
  Has this board stored a default system yet?  For a platform that takes it
  over from an older setting of its own.
**/
BOOLEAN
EFIAPI
SystemPickerHasDefault (
  VOID
  );

/**
  Make Armbian (U-Boot) the default system, or the remembered Windows.
**/
EFI_STATUS
EFIAPI
SystemPickerSetDefaultArmbian (
  IN BOOLEAN  Armbian
  );

/**
  Once per boot, after the disks are connected and before the boot manager
  reads the options: a boot option for each Windows, none for a partition
  that is gone, the default first, the network last, and Armbian (U-Boot)
  while there is one.

  @param[in] VariableDisk  as for BootEntryDeleteGone
**/
VOID
EFIAPI
SystemPickerFindSystems (
  IN EFI_HANDLE  VariableDisk  OPTIONAL
  );

/**
  The page "Boot Settings", and with two systems or more the list, which
  starts one.  Last in PlatformBootManagerAfterConsole.  Returns when nothing
  was started, or what was started came back.
**/
VOID
EFIAPI
SystemPickerRun (
  VOID
  );

/**
  In the countdown under the logo: F3 opens the pages of USB disk mode.

  @retval TRUE  it did, and they were left: draw the screen again
**/
BOOLEAN
EFIAPI
SystemPickerCountdownKey (
  VOID
  );

/**
  In the countdown, one line above the prompt: why there is no list, or the
  key for USB disk mode.  Draws once, and again after SystemPickerCountdownKey
  gave TRUE.
**/
VOID
EFIAPI
SystemPickerDrawNotice (
  VOID
  );

/**
  Start the USB disk mode when an installer on a PC has left a request for it
  (docs/USB-DISK-AUTO.md).  Does not return then; otherwise nothing has
  changed.
**/
VOID
EFIAPI
SystemPickerUsbDiskAuto (
  VOID
  );

#endif // SYSTEM_PICKER_LIB_H_
