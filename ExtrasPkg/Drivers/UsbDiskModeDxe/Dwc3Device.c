/** @file
 *
 *  UsbDiskModeDxe: a DesignWare USB 3 controller (DWC3) as a USB device.
 *
 *  The controller works with transfers: a TRB in memory names a buffer, an
 *  endpoint command starts it, and an event in the event buffer says it is
 *  complete.  Endpoint 0 goes through setup, data and status stages with a
 *  transfer each; the status stage is started only once the controller says
 *  that the host has begun it ("transfer not ready").
 *
 *  Register names and bits are the controller's own, as in the public
 *  register descriptions of SoCs that contain it.
 *
 *  Copyright (c) 2026, Jiaxing Hu <gahing@gahingwoo.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#include "Dwc3Device.h"

#ifndef USB_DISK_HOST_TEST
#include <Library/CacheMaintenanceLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/TimerLib.h>
#endif

#define GSBUSCFG0          0xC100
#define GCTL               0xC110
#define GUCTL1             0xC11C
#define GSNPSID            0xC120
#define GHWPARAMS0         0xC140
#define GHWPARAMS3         0xC14C
#define GHWPARAMS7         0xC15C
#define GUSB2PHYCFG        0xC200
#define GUSB3PIPECTL       0xC2C0
#define GTXFIFOSIZ(n)      (0xC300 + 4 * (n))
#define GRXFIFOSIZ(n)      (0xC380 + 4 * (n))
#define GEVNTADRLO         0xC400
#define GEVNTADRHI         0xC404
#define GEVNTSIZ           0xC408
#define GEVNTCOUNT         0xC40C
#define DCFG               0xC700
#define DCTL               0xC704
#define DEVTEN             0xC708
#define DSTS               0xC70C
#define DALEPENA           0xC720
#define DEPCMDPAR2(n)      (0xC800 + 0x10 * (n))
#define DEPCMDPAR1(n)      (0xC804 + 0x10 * (n))
#define DEPCMDPAR0(n)      (0xC808 + 0x10 * (n))
#define DEPCMD(n)          (0xC80C + 0x10 * (n))

#define GSNPSID_CORE_MASK        0xFFFF0000
#define GSNPSID_CORE_USB3        0x55330000

#define GCTL_PRTCAPDIR_MASK      (BIT13 | BIT12)
#define GCTL_PRTCAPDIR_DEVICE    BIT13

#define GUSB2PHYCFG_SUSPHY       BIT6
#define GUSB2PHYCFG_ENBLSLPM     BIT8
#define GUSB3PIPECTL_SUSPHY      BIT17

#define GEVNTSIZ_MASK_INTERRUPT  BIT31

#define DCFG_SPEED_MASK          (BIT2 | BIT1 | BIT0)
#define DCFG_SPEED_HIGH          0
#define DCFG_SPEED_SUPER         4
#define DCFG_ADDRESS(n)          ((UINT32)(n) << 3)
#define DCFG_ADDRESS_MASK        DCFG_ADDRESS (0x7F)
#define DCFG_NUMP(n)             ((UINT32)(n) << 17)
#define DCFG_NUMP_MASK           DCFG_NUMP (0x1F)
#define DCFG_LPM_CAPABLE         BIT22

#define DCTL_RUN                 BIT31
#define DCTL_SOFT_RESET          BIT30
#define DCTL_LINK_POWER_MASK     (BIT12 | BIT11 | BIT10 | BIT9)   // U1/U2 accept and initiate
#define DCTL_TEST_MASK           (BIT4 | BIT3 | BIT2 | BIT1)

#define DEVTEN_DISCONNECT        BIT0
#define DEVTEN_RESET             BIT1
#define DEVTEN_CONNECT_DONE      BIT2
#define DEVTEN_LINK_CHANGE       BIT3
#define DEVTEN_WAKEUP            BIT4
#define DEVTEN_SUSPEND           BIT6
#define DEVTEN_ERRATIC           BIT9
#define DEVTEN_OVERFLOW          BIT11

#define DSTS_SPEED_MASK          (BIT2 | BIT1 | BIT0)
#define DSTS_SPEED_HIGH          0
#define DSTS_SPEED_SUPER         4
#define DSTS_HALTED              BIT22

#define CMD_SET_CONFIG           0x01
#define CMD_SET_RESOURCE         0x02
#define CMD_SET_STALL            0x04
#define CMD_CLEAR_STALL          0x05
#define CMD_START_TRANSFER       0x06
#define CMD_END_TRANSFER         0x08
#define CMD_START_CONFIG         0x09
#define CMD_ACTIVE               BIT10
#define CMD_FORCE                BIT11
#define CMD_STATUS(n)            (((n) >> 12) & 0xF)
#define CMD_PARAMETER(n)         ((UINT32)(n) << 16)
#define CMD_RESOURCE(n)          (((n) >> 16) & 0x7F)

#define CFG0_TYPE(n)             ((UINT32)(n) << 1)               // 0 control, 2 bulk
#define CFG0_MAX_PACKET(n)       ((UINT32)(n) << 3)
#define CFG0_FIFO(n)             ((UINT32)(n) << 17)
#define CFG0_BURST(n)            ((UINT32)((n) - 1) << 22)
#define CFG0_MODIFY              BIT31
#define CFG1_COMPLETE            BIT8
#define CFG1_NOT_READY           BIT10
#define CFG1_ENDPOINT(n)         ((UINT32)(n) << 25)

#define TRB_OWNED                BIT0                             // by the controller
#define TRB_LAST                 BIT1
#define TRB_TYPE(n)              ((UINT32)(n) << 4)
#define TRB_SHORT_OK             BIT10                            // interrupt on a short packet
#define TRB_INTERRUPT            BIT11
#define TRB_NORMAL               1
#define TRB_SETUP                2
#define TRB_STATUS_2             3
#define TRB_STATUS_3             4
#define TRB_DATA                 5
#define TRB_SIZE_MASK            0x00FFFFFF
#define TRB_RESULT(n)            ((n) >> 28)
#define TRB_RESULT_SETUP         2                                // a new request came instead

//
// Events
//
#define EVENT_IS_DEVICE          BIT0
#define EVENT_EP(e)              (((e) >> 1) & 0x1F)
#define EVENT_EP_TYPE(e)         (((e) >> 6) & 0xF)
#define EVENT_EP_STATUS(e)       (((e) >> 12) & 0xF)
#define EVENT_DEVICE_TYPE(e)     (((e) >> 8) & 0xF)
#define EVENT_EP_COMPLETE        1
#define EVENT_EP_NOT_READY       3
#define COMPLETE_BUS_ERROR       BIT0
#define NOT_READY_DATA           1
#define NOT_READY_STATUS         2
#define EVENT_DISCONNECT         0
#define EVENT_RESET              1
#define EVENT_CONNECT_DONE       2
#define EVENT_LINK_CHANGE        3
#define EVENT_WAKEUP             4
#define EVENT_SUSPEND            6
#define EVENT_ERRATIC            9
#define EVENT_OVERFLOW           11

STATIC
UINT32
Rd (
  IN DWC3_DEVICE  *Device,
  IN UINTN        Offset
  )
{
  return MmioRead32 (Device->Base + Offset);
}

STATIC
VOID
Wr (
  IN DWC3_DEVICE  *Device,
  IN UINTN        Offset,
  IN UINT32       Value
  )
{
  MmioWrite32 (Device->Base + Offset, Value);
}

STATIC
VOID
Change (
  IN DWC3_DEVICE  *Device,
  IN UINTN        Offset,
  IN UINT32       Clear,
  IN UINT32       Set
  )
{
  Wr (Device, Offset, (Rd (Device, Offset) & ~Clear) | Set);
}

/**
  Wait up to Us microseconds for the bits in Mask to read Expected.
**/
STATIC
BOOLEAN
WaitBits (
  IN DWC3_DEVICE  *Device,
  IN UINTN        Offset,
  IN UINT32       Mask,
  IN UINT32       Expected,
  IN UINTN        Us
  )
{
  UINTN  Waited;

  for (Waited = 0; (Rd (Device, Offset) & Mask) != Expected; Waited++) {
    if (Waited >= Us) {
      return FALSE;
    }

    MicroSecondDelay (1);
  }

  return TRUE;
}

/**
  One endpoint command.

  @param  Answer  DEPCMD afterwards, if wanted.
**/
STATIC
EFI_STATUS
Command (
  IN  DWC3_DEVICE  *Device,
  IN  UINT8        Ep,
  IN  UINT32       Cmd,
  IN  UINT32       Par0,
  IN  UINT32       Par1,
  OUT UINT32       *Answer OPTIONAL
  )
{
  UINT32  Value;

  Wr (Device, DEPCMDPAR0 (Ep), Par0);
  Wr (Device, DEPCMDPAR1 (Ep), Par1);
  Wr (Device, DEPCMDPAR2 (Ep), 0);
  MemoryFence ();
  Wr (Device, DEPCMD (Ep), Cmd | CMD_ACTIVE);

  if (!WaitBits (Device, DEPCMD (Ep), CMD_ACTIVE, 0, 10000)) {
    DEBUG ((DEBUG_ERROR, "Dwc3Device: endpoint %u did not take command 0x%x\n", Ep, Cmd));
    return EFI_TIMEOUT;
  }

  Value = Rd (Device, DEPCMD (Ep));
  if (Answer != NULL) {
    *Answer = Value;
  }

  if (CMD_STATUS (Value) != 0) {
    DEBUG ((DEBUG_ERROR, "Dwc3Device: endpoint %u refused command 0x%x (0x%x)\n", Ep, Cmd, CMD_STATUS (Value)));
    return EFI_DEVICE_ERROR;
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
StartTransfer (
  IN DWC3_DEVICE  *Device,
  IN UINT8        Ep,
  IN UINT32       Type,
  IN VOID         *Buffer,
  IN UINT32       Length
  )
{
  EFI_STATUS         Status;
  volatile DWC3_TRB  *Trb;
  UINT64             Address;
  UINT32             Answer;

  Trb              = &Device->Shared->Trb[Ep];
  Trb->AddressLow  = (UINT32)(UINTN)Buffer;
  Trb->AddressHigh = (UINT32)RShiftU64 ((UINTN)Buffer, 32);
  Trb->Size        = Length;
  MemoryFence ();
  Trb->Control = TRB_OWNED | TRB_LAST | TRB_TYPE (Type) | TRB_INTERRUPT |
                 (((Ep & 1) == 0) ? TRB_SHORT_OK : 0);

  Address = (UINTN)Trb;
  Status  = Command (Device, Ep, CMD_START_TRANSFER, (UINT32)RShiftU64 (Address, 32), (UINT32)Address, &Answer);
  if (EFI_ERROR (Status)) {
    Device->Failed = "start transfer";
    return EFI_DEVICE_ERROR;
  }

  Device->Ep[Ep].Active   = TRUE;
  Device->Ep[Ep].Resource = (UINT8)CMD_RESOURCE (Answer);
  Device->Ep[Ep].Buffer   = Buffer;
  Device->Ep[Ep].Length   = Length;
  Device->Ep[Ep].Done     = 0;
  Device->Ep[Ep].BusError = FALSE;
  return EFI_SUCCESS;
}

/**
  Take back a transfer that is not complete.
**/
STATIC
VOID
EndTransfer (
  IN DWC3_DEVICE  *Device,
  IN UINT8        Ep
  )
{
  if (!Device->Ep[Ep].Active) {
    return;
  }

  Command (Device, Ep, CMD_END_TRANSFER | CMD_FORCE | CMD_PARAMETER (Device->Ep[Ep].Resource), 0, 0, NULL);
  //
  // The controller may touch the buffer and the TRB for a little longer.
  //
  MicroSecondDelay (100);
  Device->Ep[Ep].Active = FALSE;
}

STATIC
VOID
EndBulkTransfers (
  IN DWC3_DEVICE  *Device
  )
{
  EndTransfer (Device, EP_BULK_OUT);
  EndTransfer (Device, EP_BULK_IN);
}

STATIC
UINT32
BulkMaxPacket (
  IN USB_SPEED  Speed
  )
{
  return (Speed == UsbSpeedSuper) ? 1024 : (Speed == UsbSpeedHigh) ? 512 : 64;
}

STATIC
EFI_STATUS
ConfigureControl (
  IN DWC3_DEVICE  *Device,
  IN BOOLEAN      Modify
  )
{
  EFI_STATUS  Status;
  UINT32      Par0;
  UINT8       Ep;

  Par0 = CFG0_TYPE (0) |
         CFG0_MAX_PACKET ((Device->Function.Speed == UsbSpeedSuper) ? 512 : 64) |
         (Modify ? CFG0_MODIFY : 0);

  for (Ep = EP_CONTROL_OUT; Ep <= EP_CONTROL_IN; Ep++) {
    Status = Command (Device, Ep, CMD_SET_CONFIG, Par0, CFG1_COMPLETE | CFG1_NOT_READY | CFG1_ENDPOINT (Ep), NULL);
    if (EFI_ERROR (Status)) {
      return Status;
    }

    if (!Modify) {
      Status = Command (Device, Ep, CMD_SET_RESOURCE, 1, 0, NULL);
      if (EFI_ERROR (Status)) {
        return Status;
      }
    }
  }

  return EFI_SUCCESS;
}

/**
  The bulk pipes, new: data toggles and sequence numbers at zero.
**/
STATIC
EFI_STATUS
ConfigureBulk (
  IN DWC3_DEVICE  *Device
  )
{
  EFI_STATUS  Status;
  UINT32      Par0;
  UINT8       Ep;

  Device->Pipe.MaxPacket = BulkMaxPacket (Device->Function.Speed);

  //
  // Transfer resources from number 2 on; 0 and 1 are endpoint 0's.
  //
  Status = Command (Device, 0, CMD_START_CONFIG | CMD_PARAMETER (2), 0, 0, NULL);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  for (Ep = EP_BULK_OUT; Ep <= EP_BULK_IN; Ep++) {
    Par0 = CFG0_TYPE (2) | CFG0_MAX_PACKET (Device->Pipe.MaxPacket);
    if ((Ep & 1) != 0) {
      Par0 |= CFG0_FIFO (Ep >> 1);
    }

    if (Device->Function.Speed == UsbSpeedSuper) {
      Par0 |= CFG0_BURST (USB_DISK_MAX_BURST);
    }

    Status = Command (Device, Ep, CMD_SET_CONFIG, Par0, CFG1_COMPLETE | CFG1_ENDPOINT (Ep), NULL);
    if (!EFI_ERROR (Status)) {
      Status = Command (Device, Ep, CMD_SET_RESOURCE, 1, 0, NULL);
    }

    if (!EFI_ERROR (Status)) {
      Status = Command (Device, Ep, CMD_CLEAR_STALL, 0, 0, NULL);
    }

    if (EFI_ERROR (Status)) {
      return Status;
    }
  }

  Change (Device, DALEPENA, 0, BIT2 | BIT3);
  return EFI_SUCCESS;
}

STATIC
VOID
ArmSetup (
  IN DWC3_DEVICE  *Device
  )
{
  Device->ControlState = ControlSetup;
  StartTransfer (Device, EP_CONTROL_OUT, TRB_SETUP, Device->Shared->Setup, 8);
}

/**
  Refuse the request; the next one clears the stall by itself.
**/
STATIC
VOID
StallControl (
  IN DWC3_DEVICE  *Device
  )
{
  EndTransfer (Device, EP_CONTROL_OUT);
  EndTransfer (Device, EP_CONTROL_IN);
  Command (Device, EP_CONTROL_OUT, CMD_SET_STALL, 0, 0, NULL);
  ArmSetup (Device);
}

/**
  Something voided the command in progress.
**/
STATIC
VOID
VoidCommand (
  IN DWC3_DEVICE  *Device
  )
{
  EndBulkTransfers (Device);
  Device->Generation++;
}

STATIC
VOID
HandleSetup (
  IN DWC3_DEVICE  *Device
  )
{
  USB_SETUP_PACKET  Setup;
  USB_REPLY         Reply;
  UINT8             Ep;
  EFI_STATUS        Status;

  CopyMem (&Setup, Device->Shared->Setup, sizeof (Setup));
  UsbFunctionSetup (&Device->Function, &Setup, &Reply);

  Device->Suspended         = FALSE;
  Device->ControlThreeStage = FALSE;
  Device->ControlStatusEp   = EP_CONTROL_IN;
  Status                    = EFI_SUCCESS;

  switch (Reply.Action) {
    case UsbActionData:
      CopyMem (Device->Shared->Control, Reply.Buffer, Reply.Length);
      Device->ControlThreeStage = TRUE;
      Device->ControlDataEp     = EP_CONTROL_IN;
      Device->ControlStatusEp   = EP_CONTROL_OUT;
      Device->ControlState      = ControlData;
      Status                    = StartTransfer (Device, EP_CONTROL_IN, TRB_DATA, Device->Shared->Control, Reply.Length);
      if (EFI_ERROR (Status)) {
        StallControl (Device);
      }

      return;

    case UsbActionReceive:
      Device->ControlThreeStage = TRUE;
      Device->ControlDataEp     = EP_CONTROL_OUT;
      Device->ControlState      = ControlData;
      Status                    = StartTransfer (Device, EP_CONTROL_OUT, TRB_DATA, Device->Shared->Control, 512);
      if (EFI_ERROR (Status)) {
        StallControl (Device);
      }

      return;

    case UsbActionSetAddress:
      //
      // The controller uses it only after the status stage.
      //
      Change (Device, DCFG, DCFG_ADDRESS_MASK, DCFG_ADDRESS (Reply.Value));
      break;

    case UsbActionSetConfiguration:
      VoidCommand (Device);
      Change (Device, DALEPENA, BIT2 | BIT3, 0);
      if (Reply.Value != 0) {
        Status = ConfigureBulk (Device);
        Device->Configured++;
      }

      break;

    case UsbActionResetEndpoints:
      VoidCommand (Device);
      Change (Device, DALEPENA, BIT2 | BIT3, 0);
      Status = ConfigureBulk (Device);
      break;

    case UsbActionBulkOnlyReset:
      VoidCommand (Device);
      break;

    case UsbActionSetHalt:
      Ep = EP_BULK_OUT + Reply.Value;
      EndTransfer (Device, Ep);
      Device->Generation++;
      Status = Command (Device, Ep, CMD_SET_STALL, 0, 0, NULL);
      break;

    case UsbActionClearHalt:
      //
      // Also resets the data toggle, on a pipe that was not halted too: the
      // host does that after a bulk-only reset, when the next command
      // block's transfer may be queued already.  Queue it again.
      //
      Ep = EP_BULK_OUT + Reply.Value;
      if (Device->Ep[Ep].Active) {
        EndTransfer (Device, Ep);
        Status = Command (Device, Ep, CMD_CLEAR_STALL, 0, 0, NULL);
        if (!EFI_ERROR (Status)) {
          Status = StartTransfer (Device, Ep, TRB_NORMAL, Device->Ep[Ep].Buffer, Device->Ep[Ep].Length);
        }
      } else {
        Status = Command (Device, Ep, CMD_CLEAR_STALL, 0, 0, NULL);
      }

      break;

    case UsbActionStatus:
      break;

    default:
      StallControl (Device);
      return;
  }

  if (EFI_ERROR (Status)) {
    StallControl (Device);
    return;
  }

  Device->ControlState = ControlStatusWait;
}

/**
  A transfer of endpoint 0 is complete.
**/
STATIC
VOID
ControlComplete (
  IN DWC3_DEVICE  *Device,
  IN UINT8        Ep,
  IN UINT32       Size
  )
{
  if ((Device->ControlState != ControlSetup) && (TRB_RESULT (Size) == TRB_RESULT_SETUP)) {
    ArmSetup (Device);                   // the host gave up and sends a new request
    return;
  }

  switch (Device->ControlState) {
    case ControlSetup:
      if (Device->Ep[Ep].Done == 8) {
        HandleSetup (Device);
      } else {
        StallControl (Device);
      }

      break;

    case ControlData:
      Device->ControlState = ControlStatusWait;
      break;

    case ControlStatus:
      ArmSetup (Device);
      break;

    default:
      break;
  }
}

STATIC
VOID
ControlNotReady (
  IN DWC3_DEVICE  *Device,
  IN UINT8        Ep,
  IN UINT32       Stage
  )
{
  if (Stage == NOT_READY_STATUS) {
    if ((Device->ControlState == ControlStatusWait) && (Ep == Device->ControlStatusEp)) {
      Device->ControlState = ControlStatus;
      if (EFI_ERROR (
            StartTransfer (
              Device,
              Ep,
              Device->ControlThreeStage ? TRB_STATUS_3 : TRB_STATUS_2,
              Device->Shared->Control,
              0
              )
            ))
      {
        StallControl (Device);
      }
    }

    return;
  }

  //
  // The host wants data moved that we do not have, or the other way.
  //
  if ((Stage == NOT_READY_DATA) &&
      ((Device->ControlState == ControlStatusWait) ||
       ((Device->ControlState == ControlData) && (Ep != Device->ControlDataEp))))
  {
    StallControl (Device);
  }
}

STATIC
VOID
BusReset (
  IN DWC3_DEVICE  *Device
  )
{
  VoidCommand (Device);
  UsbFunctionReset (&Device->Function);
  Change (Device, DCTL, DCTL_TEST_MASK, 0);
  Change (Device, DCFG, DCFG_ADDRESS_MASK, 0);
  Change (Device, DALEPENA, BIT2 | BIT3, 0);

  if (Device->ControlState != ControlSetup) {
    StallControl (Device);
  }
}

STATIC
VOID
ConnectDone (
  IN DWC3_DEVICE  *Device
  )
{
  switch (Rd (Device, DSTS) & DSTS_SPEED_MASK) {
    case DSTS_SPEED_SUPER:
      Device->Function.Speed = UsbSpeedSuper;
      break;
    case DSTS_SPEED_HIGH:
      Device->Function.Speed = UsbSpeedHigh;
      break;
    default:
      Device->Function.Speed = UsbSpeedFull;
      break;
  }

  Device->Connected = TRUE;
  Device->Suspended = FALSE;
  Device->Connects++;
  ConfigureControl (Device, TRUE);
}

STATIC
VOID
DeviceEvent (
  IN DWC3_DEVICE  *Device,
  IN UINT32       Event
  )
{
  switch (EVENT_DEVICE_TYPE (Event)) {
    case EVENT_DISCONNECT:
      BusReset (Device);
      Device->Connected = FALSE;
      break;

    case EVENT_RESET:
      BusReset (Device);
      Device->Suspended = FALSE;
      Device->Resets++;
      break;

    case EVENT_CONNECT_DONE:
      ConnectDone (Device);
      break;

    case EVENT_SUSPEND:
      Device->Suspended = TRUE;
      break;

    case EVENT_WAKEUP:
      Device->Suspended = FALSE;
      break;

    case EVENT_LINK_CHANGE:
      if (((Event >> 16) & 0xF) == 0) {
        Device->Suspended = FALSE;       // U0, the link carries data
      }

      break;

    case EVENT_ERRATIC:
    case EVENT_OVERFLOW:
      Device->LinkErrors++;
      break;

    default:
      break;
  }
}

STATIC
VOID
EndpointEvent (
  IN DWC3_DEVICE  *Device,
  IN UINT32       Event
  )
{
  volatile DWC3_TRB  *Trb;
  UINT8              Ep;
  UINT32             Size;

  Ep = (UINT8)EVENT_EP (Event);
  if (Ep >= EP_COUNT) {
    return;
  }

  if (EVENT_EP_TYPE (Event) == EVENT_EP_NOT_READY) {
    if (Ep <= EP_CONTROL_IN) {
      ControlNotReady (Device, Ep, EVENT_EP_STATUS (Event) & 3);
    }

    return;
  }

  Trb = &Device->Shared->Trb[Ep];
  if ((EVENT_EP_TYPE (Event) != EVENT_EP_COMPLETE) || !Device->Ep[Ep].Active ||
      ((Trb->Control & TRB_OWNED) != 0))
  {
    return;                              // of a transfer that was taken back
  }

  Size                  = Trb->Size;
  Device->Ep[Ep].Active = FALSE;
  Device->Ep[Ep].Done   = Device->Ep[Ep].Length - MIN (Size & TRB_SIZE_MASK, Device->Ep[Ep].Length);
  if ((EVENT_EP_STATUS (Event) & COMPLETE_BUS_ERROR) != 0) {
    Device->Ep[Ep].BusError = TRUE;
    Device->LinkErrors++;
  }

  if (Ep <= EP_CONTROL_IN) {
    ControlComplete (Device, Ep, Size);
  }
}

VOID
Dwc3DevicePoll (
  IN OUT DWC3_DEVICE  *Device
  )
{
  UINT32  Bytes;
  UINT32  Event;

  if (!Device->Running) {
    return;
  }

  Bytes = Rd (Device, GEVNTCOUNT) & 0xFFFC;
  while (Bytes != 0) {
    MemoryFence ();
    Event               = Device->Events[Device->EventOffset / sizeof (UINT32)];
    Device->EventOffset = (Device->EventOffset + sizeof (UINT32)) % DWC3_EVENT_BUFFER_SIZE;
    Wr (Device, GEVNTCOUNT, sizeof (UINT32));
    Bytes -= sizeof (UINT32);

    if ((Event & EVENT_IS_DEVICE) != 0) {
      DeviceEvent (Device, Event);
    } else {
      EndpointEvent (Device, Event);
    }
  }
}

//
// The pipes, for BulkOnly.c
//

STATIC
EFI_STATUS
PipePoll (
  IN VOID  *Context
  )
{
  DWC3_DEVICE  *Device;
  EFI_STATUS   Status;

  Device = Context;
  Dwc3DevicePoll (Device);
  Status = Device->Idle (Device->IdleContext);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  return ((Device->Generation == Device->CommandGeneration) && (Device->Function.Configuration != 0))
         ? EFI_SUCCESS : EFI_ABORTED;
}

STATIC
VOID
PipeBegin (
  IN VOID  *Context
  )
{
  DWC3_DEVICE  *Device;

  Device                    = Context;
  Device->CommandGeneration = Device->Generation;
}

STATIC
EFI_STATUS
PipeStart (
  IN DWC3_DEVICE  *Device,
  IN UINT8        Ep,
  IN VOID         *Buffer,
  IN UINT32       Length
  )
{
  EFI_STATUS  Status;

  Status = PipePoll (Device);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  if (Ep == EP_BULK_OUT) {
    //
    // The controller takes whole packets only.
    //
    Length = ALIGN_VALUE (Length, Device->Pipe.MaxPacket);
  }

  WriteBackInvalidateDataCacheRange (Buffer, Length);

  if (Device->Function.Halted[Ep - EP_BULK_OUT]) {
    //
    // The host halted the pipe itself.  The transfer starts when the host
    // clears the halt, which PipeFinish waits for.
    //
    Status = Device->Pipe.WaitClear (Device, (BOOLEAN)(Ep == EP_BULK_IN));
    if (EFI_ERROR (Status)) {
      return Status;
    }
  }

  return StartTransfer (Device, Ep, TRB_NORMAL, Buffer, Length);
}

STATIC
EFI_STATUS
PipeFinish (
  IN DWC3_DEVICE  *Device,
  IN UINT8        Ep
  )
{
  EFI_STATUS  Status;

  do {
    Status = PipePoll (Device);
    if (EFI_ERROR (Status)) {
      return Status;
    }
  } while (Device->Ep[Ep].Active);

  if (Device->Ep[Ep].BusError) {
    //
    // What is in the buffer is anybody's guess: it must not reach the disk.
    // The command ends here without a status, which the PC takes as failed.
    //
    Device->Failed = "memory bus error";
    return EFI_DEVICE_ERROR;
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
PipeStartOut (
  IN VOID    *Context,
  IN VOID    *Buffer,
  IN UINT32  Length
  )
{
  return PipeStart (Context, EP_BULK_OUT, Buffer, Length);
}

STATIC
EFI_STATUS
PipeWaitOut (
  IN  VOID    *Context,
  OUT UINT32  *Received
  )
{
  DWC3_DEVICE  *Device;
  EFI_STATUS   Status;

  Device = Context;
  Status = PipeFinish (Device, EP_BULK_OUT);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  InvalidateDataCacheRange (Device->Ep[EP_BULK_OUT].Buffer, Device->Ep[EP_BULK_OUT].Length);
  *Received = Device->Ep[EP_BULK_OUT].Done;
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
PipeStartIn (
  IN VOID    *Context,
  IN VOID    *Buffer,
  IN UINT32  Length
  )
{
  return PipeStart (Context, EP_BULK_IN, Buffer, Length);
}

STATIC
EFI_STATUS
PipeWaitIn (
  IN VOID  *Context
  )
{
  return PipeFinish (Context, EP_BULK_IN);
}

STATIC
EFI_STATUS
PipeHalt (
  IN VOID     *Context,
  IN BOOLEAN  In
  )
{
  DWC3_DEVICE  *Device;
  EFI_STATUS   Status;

  Device = Context;
  Status = PipePoll (Device);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Device->Function.Halted[In ? 1 : 0] = TRUE;
  return Command (Device, In ? EP_BULK_IN : EP_BULK_OUT, CMD_SET_STALL, 0, 0, NULL);
}

STATIC
EFI_STATUS
PipeWaitClear (
  IN VOID     *Context,
  IN BOOLEAN  In
  )
{
  DWC3_DEVICE  *Device;
  EFI_STATUS   Status;

  Device = Context;
  do {
    Status = PipePoll (Device);
    if (EFI_ERROR (Status)) {
      return Status;
    }
  } while (Device->Function.Halted[In ? 1 : 0]);

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
PipeWedge (
  IN VOID  *Context
  )
{
  DWC3_DEVICE  *Device;
  EFI_STATUS   Status;

  Device = Context;
  Status = PipeHalt (Device, TRUE);
  if (!EFI_ERROR (Status)) {
    Status = PipeHalt (Device, FALSE);
  }

  Device->Function.Wedged = !EFI_ERROR (Status);
  while (!EFI_ERROR (Status)) {
    Status = PipePoll (Device);
  }

  return Status;
}

/**
  How many 1024-byte packets the receive FIFO takes in one burst.
**/
STATIC
UINT32
ReceiveBurst (
  IN DWC3_DEVICE  *Device
  )
{
  UINT32  Bytes;

  Bytes = (Rd (Device, GHWPARAMS7) >> 16) * (((Rd (Device, GHWPARAMS0) >> 8) & 0xFF) / 8);
  if (Bytes < 1024 + 40) {
    return 1;
  }

  return MIN ((Bytes - 40) / 1024, 16);  // 40: three setup packets and the FIFO's own use
}

EFI_STATUS
Dwc3DeviceStart (
  IN OUT DWC3_DEVICE  *Device,
  IN     UINTN        Base,
  IN     VOID         *Dma
  )
{
  EFI_STATUS  Status;

  Device->Base   = Base;
  Device->Failed = NULL;
  if ((Rd (Device, GSNPSID) & GSNPSID_CORE_MASK) != GSNPSID_CORE_USB3) {
    Device->Failed = "controller ID";
    return EFI_NOT_FOUND;
  }

  Device->Running      = FALSE;
  Device->Connected    = FALSE;
  Device->Suspended    = FALSE;
  Device->EventOffset  = 0;
  Device->Resets       = 0;
  Device->Connects     = 0;
  Device->Configured   = 0;
  Device->LinkErrors   = 0;
  Device->Generation++;
  ZeroMem (Device->Ep, sizeof (Device->Ep));
  UsbFunctionReset (&Device->Function);
  Device->Function.Speed = Device->Function.SuperSpeedCapable ? UsbSpeedSuper : UsbSpeedHigh;

  Device->Pipe.Context   = Device;
  Device->Pipe.MaxPacket = 512;
  Device->Pipe.Begin     = PipeBegin;
  Device->Pipe.StartOut  = PipeStartOut;
  Device->Pipe.WaitOut   = PipeWaitOut;
  Device->Pipe.StartIn   = PipeStartIn;
  Device->Pipe.WaitIn    = PipeWaitIn;
  Device->Pipe.Halt      = PipeHalt;
  Device->Pipe.WaitClear = PipeWaitClear;
  Device->Pipe.Wedge     = PipeWedge;
  Device->Pipe.Poll      = PipePoll;

  ZeroMem (Dma, EFI_PAGES_TO_SIZE (DWC3_DMA_PAGES));
  Device->Events = Dma;
  Device->Shared = (VOID *)((UINTN)Dma + DWC3_EVENT_BUFFER_SIZE);

  //
  // Stop, then reset the device half.  The PHYs must not be suspended for
  // that, nor while endpoint commands run, so they are not at all.
  //
  Change (Device, DCTL, DCTL_RUN, 0);
  if (!WaitBits (Device, DSTS, DSTS_HALTED, DSTS_HALTED, 100 * 1000)) {
    DEBUG ((DEBUG_WARN, "Dwc3Device: not halted before the reset (DSTS 0x%08x)\n", Rd (Device, DSTS)));
  }

  Change (Device, GCTL, GCTL_PRTCAPDIR_MASK, GCTL_PRTCAPDIR_DEVICE);
  Change (Device, GUSB2PHYCFG, GUSB2PHYCFG_SUSPHY | GUSB2PHYCFG_ENBLSLPM, 0);
  Change (
    Device,
    GUSB3PIPECTL,
    GUSB3PIPECTL_SUSPHY,
    Device->Function.SuperSpeedCapable ? 0 : GUSB3PIPECTL_SUSPHY
    );

  Wr (Device, DCTL, DCTL_SOFT_RESET);
  if (!WaitBits (Device, DCTL, DCTL_SOFT_RESET, 0, 200 * 1000)) {
    Device->Failed = "soft reset";
    return EFI_TIMEOUT;
  }

  Change (
    Device,
    DCFG,
    DCFG_SPEED_MASK | DCFG_ADDRESS_MASK | DCFG_NUMP_MASK | DCFG_LPM_CAPABLE,
    (Device->Function.SuperSpeedCapable ? DCFG_SPEED_SUPER : DCFG_SPEED_HIGH) | DCFG_NUMP (ReceiveBurst (Device))
    );

  Wr (Device, GEVNTADRLO, (UINT32)(UINTN)Device->Events);
  Wr (Device, GEVNTADRHI, (UINT32)RShiftU64 ((UINTN)Device->Events, 32));
  Wr (Device, GEVNTSIZ, GEVNTSIZ_MASK_INTERRUPT | DWC3_EVENT_BUFFER_SIZE);
  Wr (Device, GEVNTCOUNT, Rd (Device, GEVNTCOUNT) & 0xFFFC);   // drop what is left

  Status = Command (Device, 0, CMD_START_CONFIG, 0, 0, NULL);
  if (!EFI_ERROR (Status)) {
    Status = ConfigureControl (Device, FALSE);
  }

  if (EFI_ERROR (Status)) {
    Device->Failed = "endpoint 0";
    return Status;
  }

  Wr (Device, DALEPENA, BIT0 | BIT1);
  Device->ControlState = ControlSetup;
  Status               = StartTransfer (Device, EP_CONTROL_OUT, TRB_SETUP, Device->Shared->Setup, 8);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Wr (
    Device,
    DEVTEN,
    DEVTEN_DISCONNECT | DEVTEN_RESET | DEVTEN_CONNECT_DONE | DEVTEN_LINK_CHANGE | DEVTEN_WAKEUP |
    DEVTEN_SUSPEND | DEVTEN_ERRATIC | DEVTEN_OVERFLOW
    );

  Device->Running = TRUE;
  Change (Device, DCTL, DCTL_LINK_POWER_MASK | DCTL_TEST_MASK, DCTL_RUN);
  if (!WaitBits (Device, DSTS, DSTS_HALTED, 0, 100 * 1000)) {
    Device->Failed  = "run";
    Device->Running = FALSE;
    return EFI_TIMEOUT;
  }

  DEBUG ((
    DEBUG_INFO,
    "Dwc3Device: running, core 0x%08x, up to %a, receive burst %u, RAM 0x%08x, TX FIFO 1 0x%08x, "
    "RX FIFO 0x%08x, PIPECTL 0x%08x, GUCTL1 0x%08x, bus 0x%08x, PHY interfaces 0x%08x\n",
    Rd (Device, GSNPSID),
    Device->Function.SuperSpeedCapable ? "SuperSpeed" : "high speed",
    ReceiveBurst (Device),
    Rd (Device, GHWPARAMS7),
    Rd (Device, GTXFIFOSIZ (1)),
    Rd (Device, GRXFIFOSIZ (0)),
    Rd (Device, GUSB3PIPECTL),
    Rd (Device, GUCTL1),
    Rd (Device, GSBUSCFG0),
    Rd (Device, GHWPARAMS3)
    ));
  return EFI_SUCCESS;
}

VOID
Dwc3DeviceStop (
  IN OUT DWC3_DEVICE  *Device
  )
{
  UINTN  Waited;

  if (!Device->Running) {
    return;
  }

  EndBulkTransfers (Device);
  EndTransfer (Device, EP_CONTROL_OUT);
  EndTransfer (Device, EP_CONTROL_IN);
  Device->Running = FALSE;
  Device->Generation++;
  Wr (Device, DEVTEN, 0);
  Change (Device, DCTL, DCTL_RUN, 0);

  //
  // It halts only once its events have been taken.
  //
  for (Waited = 0; Waited < 100; Waited++) {
    Wr (Device, GEVNTCOUNT, Rd (Device, GEVNTCOUNT) & 0xFFFC);
    if ((Rd (Device, DSTS) & DSTS_HALTED) != 0) {
      break;
    }

    MicroSecondDelay (1000);
  }

  UsbFunctionReset (&Device->Function);
  Device->Connected = FALSE;
}
