/** @file
 *
 *  SystemPickerLib's functions for the platform (SystemPickerLib.h), its
 *  settings and its strings.
 *
 *  Copyright (c) 2026, Jiaxing Hu <gahing@gahingwoo.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#include <Uefi.h>
#include <Guid/MdeModuleHii.h>
#include <Library/PcdLib.h>
#include <Protocol/GraphicsOutput.h>
#include <Protocol/SimpleTextOut.h>

#include "SystemPicker.h"
#include "WindowsBootPlan.h"

extern UINT8  SystemPickerLibStrings[];

STATIC EFI_GUID  mStringsGuid = {
  0x0d2b0a4e, 0x6b8f, 0x4c55, { 0x9a, 0x1d, 0x2e, 0x5f, 0x83, 0x7c, 0x41, 0xb6 }
};

CONST SYSTEM_PICKER_PLATFORM  *gSystemPicker;

EFI_HII_HANDLE
PlatformPickerStrings (
  VOID
  )
{
  STATIC EFI_HII_HANDLE  HiiHandle;

  if (HiiHandle == NULL) {
    HiiHandle = HiiAddPackages (&mStringsGuid, NULL, SystemPickerLibStrings, NULL);
  }

  return HiiHandle;
}

UINT8
PlatformGetSetting (
  IN CONST CHAR16  *Name,
  IN UINT8         Default
  )
{
  UINT8  Value;
  UINTN  Size;

  Size = sizeof (Value);
  if (  EFI_ERROR (gRT->GetVariable ((CHAR16 *)Name, gSystemPicker->SettingsGuid, NULL, &Size, &Value))
     || (Size != sizeof (Value)))
  {
    return Default;
  }

  return Value;
}

EFI_STATUS
PlatformSetSetting (
  IN CONST CHAR16  *Name,
  IN UINT8         Value
  )
{
  return gRT->SetVariable (
                (CHAR16 *)Name,
                gSystemPicker->SettingsGuid,
                EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS,
                sizeof (Value),
                &Value
                );
}

UINT8
PlatformPickerTimeout (
  VOID
  )
{
  return PlatformGetSetting (OS_PICKER_TIMEOUT_VARIABLE, FixedPcdGet8 (PcdSystemPickerTimeout));
}

VOID
EFIAPI
SystemPickerInit (
  IN CONST SYSTEM_PICKER_PLATFORM  *Platform
  )
{
  gSystemPicker = Platform;
}

BOOLEAN
EFIAPI
SystemPickerHasDefault (
  VOID
  )
{
  UINTN  Size;

  Size = 0;
  return (BOOLEAN)(gRT->GetVariable (DEFAULT_BOOT_OS_VARIABLE, gSystemPicker->SettingsGuid, NULL, &Size, NULL) == EFI_BUFFER_TOO_SMALL);
}

EFI_STATUS
EFIAPI
SystemPickerSetDefaultArmbian (
  IN BOOLEAN  Armbian
  )
{
  return PlatformSetSetting (DEFAULT_BOOT_OS_VARIABLE, Armbian ? WBP_DEFAULT_ARMBIAN : WBP_DEFAULT_REMEMBERED);
}

VOID
EFIAPI
SystemPickerFindSystems (
  IN EFI_HANDLE  VariableDisk  OPTIONAL
  )
{
  //
  // Windows first, then without what is left over from a replaced system: the
  // disk of a new entry is remembered, and a default that went with its
  // partition is forgotten.  Armbian is kept off the front behind the default,
  // or put in front of it when it is the default.
  //
  PlatformSyncWindowsBootOptions ();
  BootEntryDeleteGone (VariableDisk);
  PlatformApplyDefaultBootEntry ();
  PlatformSyncArmbianOnceOption ();

  //
  // Local media before the network, whatever order the options were found in.
  //
  PlatformDemoteBootOptions ();
}

VOID
EFIAPI
SystemPickerRun (
  VOID
  )
{
  //
  // For Setup, which the list can open too.
  //
  PlatformInstallBootSettings ();

  //
  // BootOrder is final for this boot unless someone changes it in setup or
  // the Shell, which then sets the default (DefaultBoot.c).
  //
  PlatformWatchDefaultBootEntry ();
  PlatformPickOs ();
}

STATIC BOOLEAN  mNoticeDrawn;

/**
  PlatformPickerNotice () in one line above the boot prompt, or else the key
  for USB disk mode where the firmware has it.  Drawn once: the progress bar
  clears only its own lines.
**/
VOID
EFIAPI
SystemPickerDrawNotice (
  VOID
  )
{
  EFI_GRAPHICS_OUTPUT_PROTOCOL         *GraphicsOutput;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL_UNION  Black;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL_UNION  Color;
  CHAR16                               *Text;
  UINTN                                Index;
  UINTN                                Width;
  UINTN                                Cell;
  UINT32                               SizeOfX;
  UINT32                               SizeOfY;

  if (mNoticeDrawn) {
    return;
  }

  mNoticeDrawn = TRUE;
  Color.Raw    = 0x00FFFF00;
  Text         = PlatformPickerNotice ();
  if ((Text == NULL) && PlatformUsbDiskBuilt () && (PlatformPickerStrings () != NULL)) {
    Color.Raw = 0x00C0C0C0;
    Text      = HiiGetString (PlatformPickerStrings (), STRING_TOKEN (STR_USB_DISK_HINT), NULL);
  }

  if (Text == NULL) {
    return;
  }

  if (!EFI_ERROR (gBS->HandleProtocol (gST->ConsoleOutHandle, &gEfiGraphicsOutputProtocolGuid, (VOID **)&GraphicsOutput))) {
    SizeOfX = GraphicsOutput->Mode->Info->HorizontalResolution;
    SizeOfY = GraphicsOutput->Mode->Info->VerticalResolution;
    Width   = 0;
    Cell    = EFI_GLYPH_WIDTH;
    for (Index = 0; Text[Index] != L'\0'; Index++) {
      if (Text[Index] == WIDE_CHAR) {
        Cell = 2 * EFI_GLYPH_WIDTH;
      } else if (Text[Index] == NARROW_CHAR) {
        Cell = EFI_GLYPH_WIDTH;
      } else {
        Width += Cell;
      }
    }

    Black.Raw = 0x00000000;
    if (SizeOfY * 48 / 50 > 3 * EFI_GLYPH_HEIGHT) {
      PrintXY (
        (SizeOfX > Width) ? (SizeOfX - Width) / 2 : 0,
        SizeOfY * 48 / 50 - 2 * EFI_GLYPH_HEIGHT - 6,
        &Color.Pixel,
        &Black.Pixel,
        L"%s",
        Text
        );
    }
  }

  FreePool (Text);
}

BOOLEAN
EFIAPI
SystemPickerCountdownKey (
  VOID
  )
{
  if (!PlatformUsbDiskKey ()) {
    return FALSE;
  }

  mNoticeDrawn = FALSE;
  return TRUE;
}
