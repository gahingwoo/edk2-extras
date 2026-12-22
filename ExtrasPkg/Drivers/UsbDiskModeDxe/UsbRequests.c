/** @file
 *
 *  UsbDiskModeDxe: descriptors and control requests of the USB disk.
 *
 *  One configuration, one interface (mass storage, SCSI, bulk-only), two
 *  bulk endpoints: 0x01 OUT and 0x81 IN.  USB 2.0 and USB 3.2 chapter 9.
 *
 *  The link power states U1 and U2 are not used: the exit latencies are 0,
 *  which tells the host so, and a request to enable them is refused.  The
 *  disk is busy or about to be unplugged, there is nothing to save.
 *
 *  Copyright (c) 2026, Jiaxing Hu <gahing@gahingwoo.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#include "UsbDiskCore.h"

#define REQ_GET_STATUS         0
#define REQ_CLEAR_FEATURE      1
#define REQ_SET_FEATURE        3
#define REQ_SET_ADDRESS        5
#define REQ_GET_DESCRIPTOR     6
#define REQ_GET_CONFIGURATION  8
#define REQ_SET_CONFIGURATION  9
#define REQ_GET_INTERFACE      10
#define REQ_SET_INTERFACE      11
#define REQ_SET_SEL            48
#define REQ_SET_ISOCH_DELAY    49
#define REQ_BULK_ONLY_RESET    0xFF
#define REQ_GET_MAX_LUN        0xFE

#define DESC_DEVICE            1
#define DESC_CONFIGURATION     2
#define DESC_STRING            3
#define DESC_INTERFACE         4
#define DESC_ENDPOINT          5
#define DESC_QUALIFIER         6
#define DESC_OTHER_SPEED       7
#define DESC_BOS               15
#define DESC_CAPABILITY        16
#define DESC_SS_COMPANION      48

#define FEATURE_ENDPOINT_HALT     0
#define FEATURE_FUNCTION_SUSPEND  0

#define STRING_MANUFACTURER  1
#define STRING_PRODUCT       2
#define STRING_SERIAL        3

//
// bmRequestType, whole
//
#define TYPE_TO_DEVICE        0x00
#define TYPE_TO_INTERFACE     0x01
#define TYPE_TO_ENDPOINT      0x02
#define TYPE_FROM_DEVICE      0x80
#define TYPE_FROM_INTERFACE   0x81
#define TYPE_FROM_ENDPOINT    0x82
#define TYPE_CLASS_OUT        0x21
#define TYPE_CLASS_IN         0xA1

STATIC
VOID
Put8 (
  IN OUT USB_REPLY  *Reply,
  IN     UINT8      Value
  )
{
  Reply->Buffer[Reply->Length++] = Value;
}

STATIC
VOID
Put16 (
  IN OUT USB_REPLY  *Reply,
  IN     UINT16     Value
  )
{
  Put8 (Reply, (UINT8)Value);
  Put8 (Reply, (UINT8)(Value >> 8));
}

STATIC
VOID
PutDevice (
  IN     CONST USB_FUNCTION  *Function,
  IN OUT USB_REPLY           *Reply
  )
{
  Put8 (Reply, 18);
  Put8 (Reply, DESC_DEVICE);
  //
  // 2.10 at high speed says there is a BOS descriptor, in which the host
  // reads that this device could do SuperSpeed.
  //
  Put16 (Reply, (Function->Speed == UsbSpeedSuper) ? 0x0300 : Function->SuperSpeedCapable ? 0x0210 : 0x0200);
  Put8 (Reply, 0);                       // class: see the interface
  Put8 (Reply, 0);
  Put8 (Reply, 0);
  Put8 (Reply, (Function->Speed == UsbSpeedSuper) ? 9 : 64);   // 2^9
  Put16 (Reply, Function->VendorId);
  Put16 (Reply, Function->ProductId);
  Put16 (Reply, 0x0100);
  Put8 (Reply, STRING_MANUFACTURER);
  Put8 (Reply, STRING_PRODUCT);
  Put8 (Reply, STRING_SERIAL);
  Put8 (Reply, 1);
}

STATIC
VOID
PutConfiguration (
  IN     USB_SPEED  Speed,
  IN     UINT8      Type,
  IN OUT USB_REPLY  *Reply
  )
{
  UINT16  MaxPacket;
  UINTN   Index;
  UINT16  Total;

  MaxPacket = (Speed == UsbSpeedSuper) ? 1024 : (Speed == UsbSpeedHigh) ? 512 : 64;
  Total     = 9 + 9 + 2 * 7 + ((Speed == UsbSpeedSuper) ? 2 * 6 : 0);

  Put8 (Reply, 9);
  Put8 (Reply, Type);
  Put16 (Reply, Total);
  Put8 (Reply, 1);                       // interfaces
  Put8 (Reply, 1);                       // configuration value
  Put8 (Reply, 0);
  Put8 (Reply, 0xC0);                    // self powered
  Put8 (Reply, 0);                       // takes nothing from the bus

  Put8 (Reply, 9);
  Put8 (Reply, DESC_INTERFACE);
  Put8 (Reply, 0);
  Put8 (Reply, 0);
  Put8 (Reply, 2);                       // endpoints
  Put8 (Reply, 0x08);                    // mass storage
  Put8 (Reply, 0x06);                    // SCSI transparent command set
  Put8 (Reply, 0x50);                    // bulk-only transport
  Put8 (Reply, 0);

  for (Index = 0; Index < 2; Index++) {
    Put8 (Reply, 7);
    Put8 (Reply, DESC_ENDPOINT);
    Put8 (Reply, (Index == 0) ? 0x01 : 0x81);
    Put8 (Reply, 0x02);                  // bulk
    Put16 (Reply, MaxPacket);
    Put8 (Reply, 0);

    if (Speed == UsbSpeedSuper) {
      Put8 (Reply, 6);
      Put8 (Reply, DESC_SS_COMPANION);
      Put8 (Reply, USB_DISK_MAX_BURST - 1);
      Put8 (Reply, 0);                   // no streams
      Put16 (Reply, 0);
    }
  }
}

STATIC
VOID
PutBos (
  IN OUT USB_REPLY  *Reply
  )
{
  Put8 (Reply, 5);
  Put8 (Reply, DESC_BOS);
  Put16 (Reply, 5 + 7 + 10);
  Put8 (Reply, 2);

  Put8 (Reply, 7);
  Put8 (Reply, DESC_CAPABILITY);
  Put8 (Reply, 2);                       // USB 2.0 extension
  Put16 (Reply, 0);                      // no link power management
  Put16 (Reply, 0);

  Put8 (Reply, 10);
  Put8 (Reply, DESC_CAPABILITY);
  Put8 (Reply, 3);                       // SuperSpeed
  Put8 (Reply, 0);
  Put16 (Reply, BIT1 | BIT2 | BIT3);     // full, high and SuperSpeed
  Put8 (Reply, 1);                       // everything works from full speed on
  Put8 (Reply, 0);                       // U1 exit latency: U1 is not used
  Put16 (Reply, 0);                      // U2 likewise
}

STATIC
BOOLEAN
PutString (
  IN     CONST USB_FUNCTION  *Function,
  IN     UINT8               Index,
  IN     UINT16              Wanted,
  IN OUT USB_REPLY           *Reply
  )
{
  CONST CHAR8  *Text;
  UINTN        Length;
  UINTN        Position;

  switch (Index) {
    case 0:
      Put8 (Reply, 4);
      Put8 (Reply, DESC_STRING);
      Put16 (Reply, 0x0409);
      return TRUE;
    case STRING_MANUFACTURER:
      Text = Function->Manufacturer;
      break;
    case STRING_PRODUCT:
      Text = Function->Product;
      break;
    case STRING_SERIAL:
      Text = Function->Serial;
      break;
    default:
      return FALSE;
  }

  for (Length = 0; (Length < 60) && (Text[Length] != '\0'); Length++) {
  }

  //
  // An answer shorter than asked for that ends on a full packet needs an
  // empty packet after it.  No string is that long: one character less.
  //
  if (((2 + 2 * Length) % 64 == 0) && (2 + 2 * Length < Wanted)) {
    Length--;
  }

  Put8 (Reply, (UINT8)(2 + 2 * Length));
  Put8 (Reply, DESC_STRING);
  for (Position = 0; Position < Length; Position++) {
    Put16 (Reply, (UINT8)Text[Position]);
  }

  return TRUE;
}

STATIC
BOOLEAN
GetDescriptor (
  IN     CONST USB_FUNCTION      *Function,
  IN     CONST USB_SETUP_PACKET  *Setup,
  IN OUT USB_REPLY               *Reply
  )
{
  UINT8  Index;

  Index = (UINT8)Setup->Value;
  switch (Setup->Value >> 8) {
    case DESC_DEVICE:
      PutDevice (Function, Reply);
      return TRUE;

    case DESC_CONFIGURATION:
      if (Index != 0) {
        return FALSE;
      }

      PutConfiguration (Function->Speed, DESC_CONFIGURATION, Reply);
      return TRUE;

    case DESC_STRING:
      return PutString (Function, Index, Setup->Length, Reply);

    case DESC_QUALIFIER:
      if (Function->Speed == UsbSpeedSuper) {
        return FALSE;
      }

      Put8 (Reply, 10);
      Put8 (Reply, DESC_QUALIFIER);
      Put16 (Reply, 0x0200);
      Put8 (Reply, 0);
      Put8 (Reply, 0);
      Put8 (Reply, 0);
      Put8 (Reply, 64);
      Put8 (Reply, 1);
      Put8 (Reply, 0);
      return TRUE;

    case DESC_OTHER_SPEED:
      if ((Function->Speed == UsbSpeedSuper) || (Index != 0)) {
        return FALSE;
      }

      PutConfiguration (
        (Function->Speed == UsbSpeedHigh) ? UsbSpeedFull : UsbSpeedHigh,
        DESC_OTHER_SPEED,
        Reply
        );
      return TRUE;

    case DESC_BOS:
      if (!Function->SuperSpeedCapable) {
        return FALSE;
      }

      PutBos (Reply);
      return TRUE;

    default:
      return FALSE;
  }
}

/**
  Which bulk endpoint an endpoint request means: 0 OUT, 1 IN.
**/
STATIC
BOOLEAN
BulkEndpoint (
  IN  CONST USB_FUNCTION  *Function,
  IN  UINT16              Index,
  OUT UINT8               *In
  )
{
  if ((Function->Configuration == 0) || ((Index & 0xFF7F) != 0x01)) {
    return FALSE;
  }

  *In = (UINT8)((Index >> 7) & 1);
  return TRUE;
}

VOID
UsbFunctionReset (
  IN OUT USB_FUNCTION  *Function
  )
{
  Function->Configuration = 0;
  Function->Halted[0]     = FALSE;
  Function->Halted[1]     = FALSE;
  Function->Wedged        = FALSE;
}

VOID
UsbFunctionSetup (
  IN OUT USB_FUNCTION            *Function,
  IN     CONST USB_SETUP_PACKET  *Setup,
  OUT    USB_REPLY               *Reply
  )
{
  BOOLEAN  Data;
  UINT8    In;

  ZeroMem (Reply, sizeof (*Reply));
  Reply->Action = UsbActionStall;
  Data          = FALSE;

  switch ((Setup->RequestType << 8) | Setup->Request) {
    case (TYPE_FROM_DEVICE << 8) | REQ_GET_DESCRIPTOR:
      Data = GetDescriptor (Function, Setup, Reply);
      break;

    case (TYPE_FROM_DEVICE << 8) | REQ_GET_CONFIGURATION:
      Put8 (Reply, Function->Configuration);
      Data = TRUE;
      break;

    case (TYPE_FROM_DEVICE << 8) | REQ_GET_STATUS:
      Put16 (Reply, BIT0);               // self powered
      Data = TRUE;
      break;

    case (TYPE_FROM_INTERFACE << 8) | REQ_GET_STATUS:
      if ((Function->Configuration != 0) && (Setup->Index == 0)) {
        Put16 (Reply, 0);
        Data = TRUE;
      }

      break;

    case (TYPE_FROM_ENDPOINT << 8) | REQ_GET_STATUS:
      if ((Setup->Index & 0xFF7F) == 0) {
        Put16 (Reply, 0);
        Data = TRUE;
      } else if (BulkEndpoint (Function, Setup->Index, &In)) {
        Put16 (Reply, Function->Halted[In] ? 1 : 0);
        Data = TRUE;
      }

      break;

    case (TYPE_FROM_INTERFACE << 8) | REQ_GET_INTERFACE:
      if ((Function->Configuration != 0) && (Setup->Index == 0)) {
        Put8 (Reply, 0);
        Data = TRUE;
      }

      break;

    case (TYPE_CLASS_IN << 8) | REQ_GET_MAX_LUN:
      if ((Function->Configuration != 0) && (Setup->Value == 0) && (Setup->Index == 0)) {
        Put8 (Reply, 0);
        Data = TRUE;
      }

      break;

    case (TYPE_TO_DEVICE << 8) | REQ_SET_ADDRESS:
      if ((Setup->Value <= 127) && (Setup->Length == 0)) {
        Reply->Action = UsbActionSetAddress;
        Reply->Value  = (UINT8)Setup->Value;
      }

      break;

    case (TYPE_TO_DEVICE << 8) | REQ_SET_CONFIGURATION:
      if (((Setup->Value & 0xFF) <= 1) && (Setup->Length == 0)) {
        UsbFunctionReset (Function);
        Function->Configuration = (UINT8)Setup->Value;
        Reply->Action           = UsbActionSetConfiguration;
        Reply->Value            = Function->Configuration;
      }

      break;

    case (TYPE_TO_DEVICE << 8) | REQ_SET_SEL:
      if ((Function->Speed == UsbSpeedSuper) && (Setup->Length == 6)) {
        Reply->Action = UsbActionReceive;
        Reply->Length = 6;
      }

      break;

    case (TYPE_TO_DEVICE << 8) | REQ_SET_ISOCH_DELAY:
      if ((Function->Speed == UsbSpeedSuper) && (Setup->Length == 0)) {
        Reply->Action = UsbActionStatus;
      }

      break;

    case (TYPE_TO_INTERFACE << 8) | REQ_SET_INTERFACE:
      if ((Function->Configuration != 0) && (Setup->Value == 0) && (Setup->Index == 0) && (Setup->Length == 0)) {
        Function->Halted[0] = FALSE;
        Function->Halted[1] = FALSE;
        Function->Wedged    = FALSE;
        Reply->Action       = UsbActionResetEndpoints;
      }

      break;

    case (TYPE_TO_INTERFACE << 8) | REQ_SET_FEATURE:
    case (TYPE_TO_INTERFACE << 8) | REQ_CLEAR_FEATURE:
      //
      // SuperSpeed: the function may suspend; it does nothing special then.
      //
      if ((Function->Speed == UsbSpeedSuper) && (Function->Configuration != 0) &&
          (Setup->Value == FEATURE_FUNCTION_SUSPEND) && ((Setup->Index & 0xFF) == 0) && (Setup->Length == 0))
      {
        Reply->Action = UsbActionStatus;
      }

      break;

    case (TYPE_TO_ENDPOINT << 8) | REQ_CLEAR_FEATURE:
      if ((Setup->Value != FEATURE_ENDPOINT_HALT) || (Setup->Length != 0)) {
        break;
      }

      if ((Setup->Index & 0xFF7F) == 0) {
        Reply->Action = UsbActionStatus;
      } else if (BulkEndpoint (Function, Setup->Index, &In)) {
        if (Function->Wedged) {
          //
          // After a bad command block only a bulk-only reset helps
          // (6.6.1); the request itself is fine.
          //
          Reply->Action = UsbActionStatus;
        } else {
          Function->Halted[In] = FALSE;
          Reply->Action        = UsbActionClearHalt;
          Reply->Value         = In;
        }
      }

      break;

    case (TYPE_TO_ENDPOINT << 8) | REQ_SET_FEATURE:
      if ((Setup->Value == FEATURE_ENDPOINT_HALT) && (Setup->Length == 0) &&
          BulkEndpoint (Function, Setup->Index, &In))
      {
        Function->Halted[In] = TRUE;
        Reply->Action        = UsbActionSetHalt;
        Reply->Value         = In;
      }

      break;

    case (TYPE_CLASS_OUT << 8) | REQ_BULK_ONLY_RESET:
      if ((Function->Configuration != 0) && (Setup->Value == 0) && (Setup->Index == 0) && (Setup->Length == 0)) {
        //
        // The halts stay until the host clears them, as its reset recovery
        // does next.
        //
        Function->Wedged = FALSE;
        Reply->Action    = UsbActionBulkOnlyReset;
      }

      break;

    default:
      break;
  }

  if (Data) {
    Reply->Length = MIN (Reply->Length, Setup->Length);
    Reply->Action = (Reply->Length != 0) ? UsbActionData : UsbActionStatus;
  }
}
