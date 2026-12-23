/** @file
 *
 *  The part of a test image that talks to the test on the host:
 *
 *    - the mailbox (Include/Protocol/QemuTestMailbox.h);
 *    - a USB port that can be a device, for UsbDiskModeDxe's pages.  Its
 *      controller is a piece of zeroed memory: it never answers, as a
 *      controller without its clock would not;
 *    - a touch screen for the on-screen keyboard, for an image without a
 *      touch screen driver of its own.
 *
 *  Copyright (c) 2026, Jiaxing Hu <gahing@gahingwoo.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#include <PiDxe.h>
#include <Guid/EventGroup.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/QemuFwCfgLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Protocol/AbsolutePointer.h>
#include <Protocol/DiskHandover.h>
#include <Protocol/GraphicsOutput.h>
#include <Protocol/QemuTestMailbox.h>
#include <Protocol/RockchipOnScreenKeyboard.h>
#include <Protocol/UsbDevicePort.h>

#define FLAGS_FILE   "opt/qemutest/flags"
#define DWC3_SIZE    SIZE_1MB
#define TOUCH_100NS  (20 * 10000)      // 20 ms, as TouchKeysDxe polls

STATIC QEMU_TEST_MAILBOX  *mMailbox;

//
// The USB port.
//

STATIC
EFI_STATUS
EFIAPI
PortEnter (
  IN EXTRAS_USB_DEVICE_PORT_PROTOCOL  *This
  )
{
  DEBUG ((DEBUG_INFO, "QEMUTEST: USB port taken from the host stack\n"));
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
PortGetState (
  IN  EXTRAS_USB_DEVICE_PORT_PROTOCOL  *This,
  OUT EXTRAS_USB_DEVICE_PORT_STATE     *State
  )
{
  ZeroMem (State, sizeof (*State));
  State->Attached = TRUE;
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
PortConnect (
  IN     EXTRAS_USB_DEVICE_PORT_PROTOCOL  *This,
  IN OUT BOOLEAN                          *SuperSpeed
  )
{
  DEBUG ((DEBUG_INFO, "QEMUTEST: USB port connect\n"));
  *SuperSpeed = FALSE;
  return EFI_SUCCESS;
}

STATIC
VOID
EFIAPI
PortDisconnect (
  IN EXTRAS_USB_DEVICE_PORT_PROTOCOL  *This
  )
{
}

STATIC EXTRAS_USB_DEVICE_PORT_PROTOCOL  mPort = {
  EXTRAS_USB_DEVICE_PORT_REVISION,
  0,
  TRUE,
  ExtrasUsbConnectorTypeC,
  L"OTG",
  "0123456789AB",
  PortEnter,
  PortGetState,
  PortConnect,
  PortDisconnect
};

STATIC
EFI_STATUS
EFIAPI
HandoverQuery (
  IN  EXTRAS_DISK_HANDOVER_PROTOCOL  *This,
  IN  EFI_HANDLE                     Disk,
  OUT UINT32                         *Flags
  )
{
  *Flags = 0;
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
HandoverRelease (
  IN EXTRAS_DISK_HANDOVER_PROTOCOL  *This,
  IN EFI_HANDLE                     Disk
  )
{
  DEBUG ((DEBUG_INFO, "QEMUTEST: disk handed over\n"));
  return EFI_SUCCESS;
}

STATIC EXTRAS_DISK_HANDOVER_PROTOCOL  mHandover = {
  EXTRAS_DISK_HANDOVER_REVISION,
  HandoverQuery,
  HandoverRelease
};

//
// The touch screen, for an image without a driver for one.
//

STATIC EFI_ABSOLUTE_POINTER_MODE  mTouchMode;
STATIC BOOLEAN                    mTouchDown;
STATIC EFI_HANDLE                 mTouchHandle;

STATIC
EFI_STATUS
EFIAPI
TouchReset (
  IN EFI_ABSOLUTE_POINTER_PROTOCOL  *This,
  IN BOOLEAN                        ExtendedVerification
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
TouchGetState (
  IN  EFI_ABSOLUTE_POINTER_PROTOCOL  *This,
  OUT EFI_ABSOLUTE_POINTER_STATE     *State
  )
{
  return EFI_NOT_READY;
}

STATIC
VOID
EFIAPI
TouchWait (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
}

STATIC EFI_ABSOLUTE_POINTER_PROTOCOL  mTouch = {
  TouchReset,
  TouchGetState,
  NULL,
  &mTouchMode
};

STATIC
VOID
EFIAPI
TouchPoll (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  ROCKCHIP_ON_SCREEN_KEYBOARD_PROTOCOL  *Osk;
  EFI_GRAPHICS_OUTPUT_PROTOCOL          *Gop;

  if ((mMailbox->Fingers == 0) && !mTouchDown) {
    return;
  }

  Osk = Context;
  if (EFI_ERROR (gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&Gop))) {
    return;
  }

  mTouchDown = (BOOLEAN)(mMailbox->Fingers != 0);
  Osk->Touch (
         Osk,
         mTouchDown,
         mMailbox->X,
         mMailbox->Y,
         Gop->Mode->Info->HorizontalResolution - 1,
         Gop->Mode->Info->VerticalResolution - 1,
         mMailbox->Fingers
         );
  mMailbox->Reports++;
}

STATIC
VOID
EFIAPI
TouchStart (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  EFI_STATUS                            Status;
  ROCKCHIP_ON_SCREEN_KEYBOARD_PROTOCOL  *Osk;
  EFI_EVENT                             Timer;

  gBS->CloseEvent (Event);
  Status = gBS->LocateProtocol (&gRockchipOnScreenKeyboardProtocolGuid, NULL, (VOID **)&Osk);
  if (!EFI_ERROR (Status)) {
    Status = gBS->CreateEvent (EVT_NOTIFY_WAIT, TPL_NOTIFY, TouchWait, NULL, &mTouch.WaitForInput);
  }

  if (!EFI_ERROR (Status)) {
    Status = Osk->AddTouchScreen (Osk, &mTouch);
  }

  if (!EFI_ERROR (Status)) {
    Status = gBS->InstallProtocolInterface (&mTouchHandle, &gEfiAbsolutePointerProtocolGuid, EFI_NATIVE_INTERFACE, &mTouch);
  }

  if (!EFI_ERROR (Status)) {
    Status = gBS->CreateEvent (EVT_TIMER | EVT_NOTIFY_SIGNAL, TPL_CALLBACK, TouchPoll, Osk, &Timer);
  }

  if (!EFI_ERROR (Status)) {
    Status = gBS->SetTimer (Timer, TimerPeriodic, TOUCH_100NS);
  }

  DEBUG ((DEBUG_INFO, "QEMUTEST: touch screen: %r\n", Status));
}

EFI_STATUS
EFIAPI
QemuTestEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS            Status;
  FIRMWARE_CONFIG_ITEM  Item;
  UINTN                 Size;
  UINT32                Flags;
  EFI_EVENT             Event;

  Flags = 0;
  if (!EFI_ERROR (QemuFwCfgFindFile (FLAGS_FILE, &Item, &Size)) && (Size == sizeof (Flags))) {
    QemuFwCfgSelectItem (Item);
    QemuFwCfgReadBytes (sizeof (Flags), &Flags);
  }

  mMailbox = AllocatePages (1);
  if (mMailbox == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  ZeroMem (mMailbox, EFI_PAGE_SIZE);
  mMailbox->Magic = QEMU_TEST_MAILBOX_MAGIC;
  mMailbox->Flags = Flags;
  DEBUG ((DEBUG_INFO, "QEMUTEST: mailbox 0x%lx flags 0x%x\n", (UINT64)(UINTN)mMailbox, Flags));

  Status = gBS->InstallProtocolInterface (&ImageHandle, &gQemuTestMailboxProtocolGuid, EFI_NATIVE_INTERFACE, mMailbox);
  ASSERT_EFI_ERROR (Status);

  if ((Flags & QEMU_TEST_USB_PORT) != 0) {
    mPort.Dwc3Base = (UINTN)AllocatePages (EFI_SIZE_TO_PAGES (DWC3_SIZE));
    if (mPort.Dwc3Base == 0) {
      return EFI_SUCCESS;
    }

    ZeroMem ((VOID *)mPort.Dwc3Base, DWC3_SIZE);
    Status = gBS->InstallMultipleProtocolInterfaces (
                    &ImageHandle,
                    &gExtrasUsbDevicePortProtocolGuid,
                    &mPort,
                    &gExtrasDiskHandoverProtocolGuid,
                    &mHandover,
                    NULL
                    );
    ASSERT_EFI_ERROR (Status);
  }

  if ((Flags & QEMU_TEST_TOUCH_OSK) != 0) {
    mTouchMode.AbsoluteMaxX = 4095;
    mTouchMode.AbsoluteMaxY = 4095;
    Status                  = gBS->CreateEventEx (
                                     EVT_NOTIFY_SIGNAL,
                                     TPL_CALLBACK,
                                     TouchStart,
                                     NULL,
                                     &gEfiEndOfDxeEventGroupGuid,
                                     &Event
                                     );
    ASSERT_EFI_ERROR (Status);
  }

  return EFI_SUCCESS;
}
