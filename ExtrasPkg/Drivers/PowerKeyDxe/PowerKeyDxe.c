/** @file
 *
 *  The power key in the firmware: held for a second, it switches the board off.
 *
 *  An operating system has a driver for the key; here nobody read it.  A timer
 *  looks at the PMIC's status register ten times a second, from the end of DXE
 *  until ExitBootServices.  Only reads: the interrupt registers and the PMIC's
 *  own long press (which forces the power off) stay as they were.
 *
 *  A tap does nothing.  Neither does the press that switched the board on: the
 *  key has to be seen up first (HoldPlan.h).
 *
 *  The timer runs at TPL_CALLBACK, so it never comes between the parts of what
 *  runs there or higher: saving the settings, a file system or a partition
 *  being written.  A driver that writes for longer, USB disk mode, takes the
 *  key (Protocol/PowerKey.h) and asks first.
 *
 *  Copyright (c) 2026, Jiaxing Hu <gahing@gahingwoo.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#include <Uefi.h>
#include <Guid/EventGroup.h>
#include <Guid/MdeModuleHii.h>
#include <Library/BaseLib.h>
#include <Library/DebugLib.h>
#include <Library/HiiLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PowerKeyPmicLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Protocol/PowerKey.h>

#include "HoldPlan.h"
#include "Rk806Key.h"

#define RELEASE_MS  3000                 // wait this long for the key to come up
#define LOOK_MS     20
#define TRIES       50                   // 5 s without an answer: give up

STATIC EFI_GUID        mStringsGuid = { 0x5b0d1f0e, 0x3c55, 0x4d0a, { 0x8e, 0x0b, 0x6a, 0x71, 0x3f, 0x5e, 0x90, 0x2c } };
STATIC EFI_HII_HANDLE  mHii;
STATIC EFI_EVENT       mTimer;
STATIC HOLD_PLAN       mPlan;
STATIC BOOLEAN         mFound;
STATIC UINTN           mTries;
STATIC BOOLEAN         mTaken;
STATIC BOOLEAN         mHeld;

STATIC
UINT64
Milliseconds (
  VOID
  )
{
  return DivU64x32 (GetTimeInNanoSecond (GetPerformanceCounter ()), 1000000);
}

/**
  The PMIC, and nothing else, answers.  A dead bus reads as a pressed key.
**/
STATIC
BOOLEAN
PmicAnswers (
  VOID
  )
{
  UINT8  Name;
  UINT8  Version;

  return (BOOLEAN)(!EFI_ERROR (PowerKeyPmicRead (RK806_CHIP_NAME, &Name)) &&
                   !EFI_ERROR (PowerKeyPmicRead (RK806_CHIP_VER, &Version)) &&
                   (RK806_ID (Name, Version) == RK806_ID_EXPECTED));
}

STATIC
HOLD_KEY
Look (
  VOID
  )
{
  UINT8  Status;

  if (EFI_ERROR (PowerKeyPmicRead (RK806_SYS_STS, &Status))) {
    return HoldKeyUnknown;
  }

  return ((Status & RK806_PWRON_STS) != 0) ? HoldKeyUp : HoldKeyDown;
}

STATIC
BOOLEAN
FindPmic (
  VOID
  )
{
  UINT8  Key;
  UINT8  Status;

  if (EFI_ERROR (PowerKeyPmicInit ()) || !PmicAnswers () ||
      EFI_ERROR (PowerKeyPmicRead (RK806_PWRON_KEY, &Key)) ||
      EFI_ERROR (PowerKeyPmicRead (RK806_SYS_STS, &Status)))
  {
    return FALSE;
  }

  //
  // The PMIC's own long press, for the notes about each board.
  //
  DEBUG ((
    DEBUG_WARN,
    "PowerKey: key %a (SYS_STS 0x%02x); PWRON_KEY 0x%02x: on time %u, long press action %u, off time %u, interrupt time %u, debounce %u\n",
    ((Status & RK806_PWRON_STS) != 0) ? "up" : "down",
    Status,
    Key,
    RK806_PWRON_ON_TIME (Key),
    RK806_PWRON_LP_ACT (Key),
    RK806_PWRON_LP_OFF_TIME (Key),
    RK806_PWRON_LP_TM_SEL (Key),
    RK806_PWRON_DB_SEL (Key)
    ));
  return TRUE;
}

STATIC
VOID
SayPoweringOff (
  VOID
  )
{
  CHAR16  *Text;
  UINTN   Columns;
  UINTN   Rows;
  UINTN   Width;
  UINTN   Index;
  UINTN   Cell;

  if (gST->ConOut == NULL) {
    return;
  }

  gST->ConOut->SetAttribute (gST->ConOut, EFI_TEXT_ATTR (EFI_WHITE, EFI_BLACK));
  gST->ConOut->ClearScreen (gST->ConOut);
  gST->ConOut->EnableCursor (gST->ConOut, FALSE);
  Text = (mHii != NULL) ? HiiGetString (mHii, STRING_TOKEN (STR_POWERING_OFF), NULL) : NULL;
  if ((Text == NULL) || EFI_ERROR (gST->ConOut->QueryMode (gST->ConOut, gST->ConOut->Mode->Mode, &Columns, &Rows))) {
    gST->ConOut->OutputString (gST->ConOut, (Text != NULL) ? Text : L"Powering off");
  } else {
    Width = 0;
    Cell  = 1;
    for (Index = 0; Text[Index] != L'\0'; Index++) {
      if (Text[Index] == WIDE_CHAR) {
        Cell = 2;
      } else if (Text[Index] == NARROW_CHAR) {
        Cell = 1;
      } else {
        Width += Cell;
      }
    }

    gST->ConOut->SetCursorPosition (gST->ConOut, (Columns > Width) ? (Columns - Width) / 2 : 0, Rows / 2);
    gST->ConOut->OutputString (gST->ConOut, Text);
  }

  if (Text != NULL) {
    FreePool (Text);
  }
}

STATIC
VOID
PowerOff (
  VOID
  )
{
  UINT64  Start;

  DEBUG ((DEBUG_WARN, "PowerKey: held, powering off\n"));
  gBS->SetTimer (mTimer, TimerCancel, 0);
  SayPoweringOff ();

  //
  // The key may switch the board on again if it is still down when the power
  // goes.  Longer than RELEASE_MS, the PMIC's own long press comes anyway.
  //
  Start = Milliseconds ();
  while ((Look () != HoldKeyUp) && (Milliseconds () - Start < RELEASE_MS)) {
    MicroSecondDelay (LOOK_MS * 1000);
  }

  gRT->ResetSystem (EfiResetShutdown, EFI_SUCCESS, 0, NULL);
  CpuDeadLoop ();
}

STATIC
VOID
EFIAPI
PowerKeyTimer (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  if (!mFound) {
    mFound = FindPmic ();
    if (!mFound && (++mTries >= TRIES)) {
      DEBUG ((DEBUG_ERROR, "PowerKey: no RK806 answers, the power key does nothing\n"));
      gBS->SetTimer (mTimer, TimerCancel, 0);
    }

    return;
  }

  if (!HoldLook (&mPlan, Look (), Milliseconds ()) || !PmicAnswers ()) {
    return;
  }

  if (mTaken) {
    DEBUG ((DEBUG_INFO, "PowerKey: held, for the driver that took it\n"));
    mHeld = TRUE;
    return;
  }

  PowerOff ();
}

STATIC
VOID
EFIAPI
PowerKeyTake (
  IN EXTRAS_POWER_KEY_PROTOCOL  *This,
  IN BOOLEAN                    Take
  )
{
  EFI_TPL  Tpl;

  Tpl    = gBS->RaiseTPL (TPL_CALLBACK);
  mTaken = Take;
  mHeld  = FALSE;
  gBS->RestoreTPL (Tpl);
}

STATIC
BOOLEAN
EFIAPI
PowerKeyHeld (
  IN EXTRAS_POWER_KEY_PROTOCOL  *This
  )
{
  EFI_TPL  Tpl;
  BOOLEAN  Held;

  Tpl   = gBS->RaiseTPL (TPL_CALLBACK);
  Held  = mHeld;
  mHeld = FALSE;
  gBS->RestoreTPL (Tpl);
  return Held;
}

STATIC EXTRAS_POWER_KEY_PROTOCOL  mPowerKey = {
  EXTRAS_POWER_KEY_REVISION,
  PowerKeyTake,
  PowerKeyHeld
};

STATIC
VOID
EFIAPI
PowerKeyExitBootServices (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  gBS->SetTimer (mTimer, TimerCancel, 0);
}

STATIC
VOID
EFIAPI
PowerKeyEndOfDxe (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  EFI_STATUS  Status;

  gBS->CloseEvent (Event);
  Status = gBS->SetTimer (mTimer, TimerPeriodic, EFI_TIMER_PERIOD_MILLISECONDS (HOLD_POLL_MS));
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "PowerKey: no timer: %r\n", Status));
  }
}

EFI_STATUS
EFIAPI
PowerKeyDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;
  EFI_EVENT   ExitEvent;
  EFI_EVENT   EndOfDxe;

  Status = gBS->CreateEvent (EVT_TIMER | EVT_NOTIFY_SIGNAL, TPL_CALLBACK, PowerKeyTimer, NULL, &mTimer);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = gBS->CreateEventEx (
                  EVT_NOTIFY_SIGNAL,
                  TPL_NOTIFY,
                  PowerKeyExitBootServices,
                  NULL,
                  &gEfiEventExitBootServicesGuid,
                  &ExitEvent
                  );
  if (EFI_ERROR (Status)) {
    gBS->CloseEvent (mTimer);
    return Status;
  }

  //
  // Not before: until then drivers set their voltages through the PMIC.
  //
  Status = gBS->CreateEventEx (
                  EVT_NOTIFY_SIGNAL,
                  TPL_CALLBACK,
                  PowerKeyEndOfDxe,
                  NULL,
                  &gEfiEndOfDxeEventGroupGuid,
                  &EndOfDxe
                  );
  if (EFI_ERROR (Status)) {
    gBS->CloseEvent (ExitEvent);
    gBS->CloseEvent (mTimer);
    return Status;
  }

  mHii = HiiAddPackages (&mStringsGuid, ImageHandle, PowerKeyDxeStrings, NULL);
  gBS->InstallProtocolInterface (&ImageHandle, &gExtrasPowerKeyProtocolGuid, EFI_NATIVE_INTERFACE, &mPowerKey);
  return EFI_SUCCESS;
}
