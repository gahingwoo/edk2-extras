/** @file
 *
 *  UsbDiskModeDxe: the mode itself.
 *
 *  In this order, so that a failure leaves as much as possible as it was:
 *
 *    1. memory;
 *    2. the driver that saves the UEFI variables writes out what is pending
 *       and stops (DiskHandover.h).  From here on only a restart goes back;
 *    3. the disk is opened for this driver alone, which makes the partition
 *       and file system drivers let go of it, so that neither a screenshot
 *       nor a log can be written to it;
 *    4. the USB port is taken from the host stack.
 *
 *  Then one loop serves the PC.  Everything else (keys, the screen, what is
 *  plugged in) happens in SessionIdle, which the USB side calls while it
 *  waits.  SessionIdle never starts or stops the controller, since it runs
 *  in the middle of a command; it leaves a request, which ends the command,
 *  and the loop acts on it.
 *
 *  Copyright (c) 2026, Jiaxing Hu <gahing@gahingwoo.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#include "UsbDiskMode.h"
#include "Dwc3Device.h"
#include "LinkWatch.h"

#include <Guid/MdeModuleHii.h>
#include <IndustryStandard/Emmc.h>
#include <Library/DevicePathLib.h>
#include <Library/DmaLib.h>
#include <Library/PcdLib.h>
#include <Library/TimerLib.h>
#include <Protocol/PowerKey.h>
#include <Protocol/SdMmcPassThru.h>
#include <Protocol/SimpleTextIn.h>
#include <Protocol/SimpleTextOut.h>

#define TICK_MS          50
#define DRAW_MS          500
#define PORT_MS          1000
#define PORT_CONFIRM_MS  100             // look again this soon when something seems to have changed
#define PORT_CONFIRM     3               // and believe it when seen this many times in a row
#define SPEED_MS         2000            // the transfer rate is over this long
#define ASK_MS           10000           // how long "press Esc again" stands
#define EJECT_MS         1500            // for the PC to finish after an eject
#define OFF_BUS_US       300000          // so that the PC sees the disk leave
#define RESTART_SECONDS  15
#define AUTO_SECONDS     3               // the same with an installer waiting
#define REFUSE_SECONDS   10
#define LINE_SIZE        200             // CHAR16s

#define ROW_TITLE       0
#define ROW_AUTO        1
#define ROW_STORAGE     2
#define ROW_PORT        3
#define ROW_CONNECTION  4
#define ROW_CODE        5
#define ROW_READ        6
#define ROW_WRITTEN     7
#define ROW_ACTIVITY    8
#define ROW_ERRORS      9
#define ROW_LEFT        10
#define ROW_ADVICE      11
#define ROW_KEYS        13
#define ROW_ASK         15
#define ROW_COUNT       16

//
// eMMC device status (JESD84-B51, 6.13), the errors of a write.
//
#define EMMC_STATUS_WRITE_ERRORS  (BIT31 | BIT30 | BIT26 | BIT20 | BIT19)  // range, alignment, protected, controller, general

typedef enum {
  EndNone,
  EndEjected,
  EndByUser,
  EndDiskBusy,                           // the disk could not be opened alone
  EndPortBusy,
  EndByCommand,                          // the installer is done
  EndTimeout                             // docs/USB-DISK-AUTO.md, "Ending"
} END_REASON;

typedef struct {
  EFI_HII_HANDLE                     Hii;
  EXTRAS_USB_DEVICE_PORT_PROTOCOL    *Port;
  CONST STORAGE                      *Storage;
  EFI_BLOCK_IO_PROTOCOL              *BlockIo;
  UINT32                             MediaId;
  BOOLEAN                            ReadOnly;
  EFI_SD_MMC_PASS_THRU_PROTOCOL      *Emmc;          // to ask an eMMC how a write went, else NULL
  UINT8                              EmmcSlot;

  //
  // For an installer.  Platform is NULL when the platform has nothing to
  // say, Request when the session was started from the menu.
  //
  EXTRAS_USB_DISK_PLATFORM_PROTOCOL  *Platform;
  CONST AUTO_REQUEST                 *Request;
  UINT8                              Token[AUTO_TOKEN_SIZE];
  CHAR8                              Code[8];
  CHAR8                              Serial[80];
  AUTO_REGION                        Region[USB_DISK_REGIONS];
  UINT32                             RegionCount;
  AUTO_WATCH                         Auto;
  UINT64                             AutoLeft;       // ms
  BOOLEAN                            Claimed;        // the info block was read
  BOOLEAN                            Commanded;
  BOOLEAN                            ToMaskrom;
  EXTRAS_POWER_KEY_PROTOCOL          *PowerKey;      // NULL: the firmware does not read one
  BOOLEAN                            AskPower;       // the question on the screen came from it
  BOOLEAN                            PowerOff;       // power off at the end, do not restart

  USB_DISK                           Disk;
  DWC3_DEVICE                        Device;
  VOID                               *Dma;
  EFI_EVENT                          Tick;

  EXTRAS_USB_DEVICE_PORT_STATE       PortState;
  EXTRAS_USB_DEVICE_PORT_STATE       PortSeen;       // a change that is not believed yet
  UINTN                              PortSeenCount;
  BOOLEAN                            HighSpeedOnly;
  BOOLEAN                            FellBack;       // SuperSpeed was tried and did not work
  BOOLEAN                            NoSuperPhy;     // the SuperSpeed PHY did not come up
  BOOLEAN                            Reconnect;      // ask the loop to start the controller again
  BOOLEAN                            Stop;
  END_REASON                         End;
  LINK_WATCH                         Watch;
  UINT32                             Drops;
  BOOLEAN                            FlushedAway;    // the PC is gone and the flush for that was made

  UINT64                             Now;            // ms
  UINT64                             NextDraw;
  UINT64                             NextPort;
  UINT64                             NextSpeed;
  UINT64                             AskUntil;
  UINT64                             EjectedAt;
  UINT64                             LastActivity;
  UINT32                             LastCommands;
  UINT64                             LastRead;
  UINT64                             LastWritten;
  UINT64                             SpeedAt;
  UINT64                             ReadSpeed;      // bytes a second
  UINT64                             WriteSpeed;

  UINTN                              Columns;
  CHAR16                             Shown[ROW_COUNT][LINE_SIZE];
} SESSION;

STATIC
UINT64
Milliseconds (
  VOID
  )
{
  return DivU64x32 (GetTimeInNanoSecond (GetPerformanceCounter ()), 1000000);
}

//
// The disk
//

STATIC
EFI_STATUS
DiskRead (
  IN  VOID    *Context,
  IN  UINT64  Lba,
  IN  UINT32  Blocks,
  OUT VOID    *Buffer
  )
{
  SESSION  *Session;

  Session = Context;
  return Session->BlockIo->ReadBlocks (
                             Session->BlockIo,
                             Session->MediaId,
                             Lba,
                             (UINTN)Blocks * Session->BlockIo->Media->BlockSize,
                             Buffer
                             );
}

/**
  Find the way to an eMMC's status register.
**/
STATIC
VOID
EmmcStatusInit (
  IN OUT SESSION  *Session
  )
{
  EFI_DEVICE_PATH_PROTOCOL  *Path;
  EFI_HANDLE                Handle;

  Session->Emmc = NULL;
  Path          = DevicePathFromHandle (Session->Storage->Handle);
  if ((Session->Storage->Kind != StorageEmmc) || (Path == NULL) ||
      EFI_ERROR (gBS->LocateDevicePath (&gEfiSdMmcPassThruProtocolGuid, &Path, &Handle)) ||
      EFI_ERROR (gBS->HandleProtocol (Handle, &gEfiSdMmcPassThruProtocolGuid, (VOID **)&Session->Emmc)))
  {
    Session->Emmc = NULL;
    return;
  }

  if (EFI_ERROR (Session->Emmc->GetSlotNumber (Session->Emmc, Path, &Session->EmmcSlot))) {
    Session->Emmc = NULL;
  }
}

/**
  Whether the eMMC took the last write.

  A write that the eMMC could not program, or refused because the area is
  write protected, is no error on its bus.  It is said in the device status
  only, which EmmcDxe does not read: ask for it (SEND_STATUS).  An eMMC that
  does not answer the question is not asked again, and its writes count as
  they did without it.
**/
STATIC
EFI_STATUS
EmmcWriteStatus (
  IN OUT SESSION  *Session,
  IN     UINT64   Lba
  )
{
  EFI_STATUS                           Status;
  EFI_SD_MMC_COMMAND_BLOCK             Command;
  EFI_SD_MMC_STATUS_BLOCK              Response;
  EFI_SD_MMC_PASS_THRU_COMMAND_PACKET  Packet;

  if (Session->Emmc == NULL) {
    return EFI_SUCCESS;
  }

  ZeroMem (&Command, sizeof (Command));
  ZeroMem (&Response, sizeof (Response));
  ZeroMem (&Packet, sizeof (Packet));
  Command.CommandIndex    = EMMC_SEND_STATUS;
  Command.CommandType     = SdMmcCommandTypeAc;
  Command.ResponseType    = SdMmcResponseTypeR1;
  Command.CommandArgument = (UINT32)(Session->EmmcSlot + 1) << 16;   // the address SdMmcPciHcDxe gives it
  Packet.SdMmcCmdBlk      = &Command;
  Packet.SdMmcStatusBlk   = &Response;
  Packet.Timeout          = 1000 * 1000;                             // us

  Status = Session->Emmc->PassThru (Session->Emmc, Session->EmmcSlot, &Packet, NULL);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_WARN, "UsbDiskMode: the eMMC does not say how a write went: %r\n", Status));
    Session->Emmc = NULL;
    return EFI_SUCCESS;
  }

  if ((Response.Resp0 & EMMC_STATUS_WRITE_ERRORS) != 0) {
    DEBUG ((DEBUG_ERROR, "UsbDiskMode: the eMMC did not take the write at %lu, status 0x%08x\n", Lba, Response.Resp0));
    return EFI_DEVICE_ERROR;
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
DiskWrite (
  IN VOID        *Context,
  IN UINT64      Lba,
  IN UINT32      Blocks,
  IN CONST VOID  *Buffer
  )
{
  SESSION     *Session;
  EFI_STATUS  Status;

  Session = Context;
  if (Session->ReadOnly) {
    return EFI_WRITE_PROTECTED;          // checked before; this is the last line
  }

  Status = Session->BlockIo->WriteBlocks (
                               Session->BlockIo,
                               Session->MediaId,
                               Lba,
                               (UINTN)Blocks * Session->BlockIo->Media->BlockSize,
                               (VOID *)Buffer
                               );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  return EmmcWriteStatus (Session, Lba);
}

STATIC
EFI_STATUS
DiskFlush (
  IN VOID  *Context
  )
{
  SESSION  *Session;

  Session = Context;
  return Session->BlockIo->FlushBlocks (Session->BlockIo);
}

/**
  The answer to a read of the place: docs/USB-DISK-AUTO.md, "The info block".
**/
STATIC
EFI_STATUS
DiskInfo (
  IN  VOID  *Context,
  OUT VOID  *Buffer
  )
{
  SESSION    *Session;
  AUTO_INFO  *Info;

  Session = Context;
  Info    = Buffer;
  ZeroMem (Buffer, USB_DISK_PLACE_SIZE);

  Info->BoardId = Session->Platform->BoardId;
  Info->Flags   = AUTO_INFO_SESSION;
  if (!Session->Disk.Backend.ReadOnly) {
    Info->Flags |= AUTO_INFO_WRITABLE;
  }

  if (Session->Request != NULL) {
    Info->Flags  |= AUTO_INFO_REQUESTED;
    Info->Timeout = Session->Request->Timeout;
    if ((Session->Request->Flags & AUTO_REQUEST_WHOLE_DISK) != 0) {
      Info->Flags |= AUTO_INFO_WHOLE_DISK;
    }
  }

  Info->Storage = (UINT32)Session->Storage->Kind + AUTO_STORAGE_EMMC;
  switch (Session->Device.Function.Speed) {
    case UsbSpeedSuper:
      Info->LinkMbps = 5000;
      break;
    case UsbSpeedHigh:
      Info->LinkMbps = 480;
      break;
    default:
      Info->LinkMbps = 12;
      break;
  }

  Info->BlockSize   = Session->Disk.Backend.BlockSize;
  Info->DiskBytes   = MultU64x32 (Session->Disk.Backend.LastLba + 1, Info->BlockSize);
  Info->RegionCount = Session->RegionCount;
  CopyMem (Info->Region, Session->Region, sizeof (Info->Region));
  CopyMem (Info->Token, Session->Token, sizeof (Info->Token));
  CopyMem (Info->Unit, Session->Port->Serial, MIN (AsciiStrLen (Session->Port->Serial), sizeof (Info->Unit)));
  CopyMem (Info->Code, Session->Code, sizeof (Info->Code));
  AsciiStrCpyS (Info->BoardName, sizeof (Info->BoardName), Session->Platform->BoardName);
  FirmwareVersion (Info->Firmware, sizeof (Info->Firmware));
  AutoInfoSeal (Info);

  if (!Session->Claimed) {
    DEBUG ((DEBUG_INFO, "UsbDiskMode: the installer read who this is, link %u Mb/s\n", Info->LinkMbps));
  }

  Session->Claimed             = TRUE;
  Session->Disk.Backend.Locked = FALSE;
  return EFI_SUCCESS;
}

/**
  A write of the place: maybe the installer ends the session.
**/
STATIC
EFI_STATUS
DiskCommand (
  IN VOID        *Context,
  IN CONST VOID  *Buffer
  )
{
  SESSION     *Session;
  EFI_STATUS  Status;
  UINT32      Command;

  Session = Context;
  Command = AutoCommandParse (Buffer, Session->Token);
  if (Command == 0) {
    return EFI_NOT_FOUND;
  }

  Status = UsbDiskFlush (&Session->Disk);
  if (EFI_ERROR (Status)) {
    return EFI_DEVICE_ERROR;
  }

  Session->Commanded = TRUE;
  Session->ToMaskrom = (BOOLEAN)(Command == AUTO_COMMAND_MASKROM);
  return EFI_SUCCESS;
}

/**
  Who this session is: the token, the code on the screen, the serial number,
  and what the PC must not write.
**/
STATIC
VOID
SessionIdentity (
  IN OUT SESSION  *Session
  )
{
  UINT64  Seed[3];
  UINT32  Index;
  UINTN   Length;

  if (Session->Request != NULL) {
    CopyMem (Session->Token, Session->Request->Token, sizeof (Session->Token));
  } else {
    //
    // Tells one session from another; it is no secret.
    //
    ZeroMem (Seed, sizeof (Seed));
    CopyMem (Seed, Session->Port->Serial, MIN (AsciiStrLen (Session->Port->Serial), sizeof (UINT64) * 2));
    for (Index = 0; Index < AUTO_TOKEN_SIZE / sizeof (UINT32); Index++) {
      Seed[2] = GetPerformanceCounter () + LShiftU64 (Index + 1, 56);
      WriteUnaligned32 ((UINT32 *)(Session->Token + Index * sizeof (UINT32)), CalculateCrc32 (Seed, sizeof (Seed)));
    }
  }

  AutoCode (Session->Token, Session->Code);

  if (Session->Request == NULL) {
    AsciiStrCpyS (Session->Serial, sizeof (Session->Serial), Session->Port->Serial);
  } else {
    AsciiSPrint (Session->Serial, sizeof (Session->Serial), "%08X%a", Session->Platform->BoardId, Session->Port->Serial);
    for (Index = 0; Index < AUTO_TOKEN_SIZE; Index++) {
      Length = AsciiStrLen (Session->Serial);
      AsciiSPrint (Session->Serial + Length, sizeof (Session->Serial) - Length, "%02X", Session->Token[Index]);
    }
  }

  if ((Session->Request == NULL) || ((Session->Request->Flags & AUTO_REQUEST_WHOLE_DISK) != 0) ||
      ((Session->Storage->Flags & (EXTRAS_DISK_RUNNING_FIRMWARE | EXTRAS_DISK_SETTINGS)) == 0))
  {
    return;
  }

  Session->RegionCount = Session->Platform->RegionCount;
  for (Index = 0; Index < Session->RegionCount; Index++) {
    Session->Region[Index].First = Session->Platform->Regions[Index].First;
    Session->Region[Index].End   = Session->Platform->Regions[Index].End;
  }
}

/**
  What SessionIdentity found out, for the SCSI side.
**/
STATIC
VOID
SessionProtect (
  IN OUT SESSION  *Session
  )
{
  USB_DISK_BACKEND  *Backend;
  UINT32            Index;

  if (Session->Platform == NULL) {
    return;
  }

  Backend              = &Session->Disk.Backend;
  Backend->Info        = DiskInfo;
  Backend->Command     = DiskCommand;
  Backend->Locked      = (BOOLEAN)((Session->Request != NULL) && ((Session->Request->Flags & AUTO_REQUEST_PERSON) == 0));
  Backend->RegionCount = Session->RegionCount;
  for (Index = 0; Index < Session->RegionCount; Index++) {
    Backend->Region[Index].First = DivU64x32 (Session->Region[Index].First, Backend->BlockSize);
    Backend->Region[Index].End   = DivU64x32 (Session->Region[Index].End + Backend->BlockSize - 1, Backend->BlockSize);
  }
}

/**
  Restart the board.  Does not return.
**/
STATIC
VOID
Restart (
  IN EXTRAS_USB_DISK_PLATFORM_PROTOCOL  *Platform OPTIONAL,
  IN BOOLEAN                            ToMaskrom
  )
{
  CHAR16  Data[8 + sizeof (EFI_GUID) / sizeof (CHAR16)];

  if (ToMaskrom && (Platform != NULL)) {
    //
    // ResetData is a string, then the GUID.
    //
    DEBUG ((DEBUG_INFO, "UsbDiskMode: restarting into MaskROM\n"));
    StrCpyS (Data, ARRAY_SIZE (Data), L"MASKROM");
    CopyMem (Data + 8, Platform->MaskromReset, sizeof (EFI_GUID));
    gRT->ResetSystem (EfiResetPlatformSpecific, EFI_SUCCESS, sizeof (Data), Data);
  }

  gRT->ResetSystem (EfiResetCold, EFI_SUCCESS, 0, NULL);
  CpuDeadLoop ();
}

//
// The screen
//

/**
  How many columns a string takes.  Between \wide and \narrow a character
  takes two, as in the console drivers.
**/
STATIC
UINTN
TextColumns (
  IN CONST CHAR16  *Text
  )
{
  UINTN  Columns;
  UINTN  Width;

  Columns = 0;
  for (Width = 1; *Text != L'\0'; Text++) {
    if (*Text == WIDE_CHAR) {
      Width = 2;
    } else if (*Text == NARROW_CHAR) {
      Width = 1;
    } else {
      Columns += Width;
    }
  }

  return Columns;
}

/**
  Put a line on the screen, if it is not there already.
**/
STATIC
VOID
DrawLine (
  IN OUT SESSION       *Session,
  IN     UINTN         Row,
  IN     UINTN         Attribute,
  IN     CONST CHAR16  *Text
  )
{
  UINTN  Old;
  UINTN  New;

  if (StrCmp (Session->Shown[Row], Text) == 0) {
    return;
  }

  Old = TextColumns (Session->Shown[Row]);
  New = TextColumns (Text);
  StrCpyS (Session->Shown[Row], LINE_SIZE, Text);

  gST->ConOut->SetAttribute (gST->ConOut, Attribute);
  gST->ConOut->SetCursorPosition (gST->ConOut, 2, 1 + Row);
  gST->ConOut->OutputString (gST->ConOut, (CHAR16 *)Text);
  for ( ; (New < Old) && (New + 3 < Session->Columns); New++) {
    gST->ConOut->OutputString (gST->ConOut, L" ");
  }
}

/**
  Draw a string of UsbDiskModeStrings.uni, filled in.
**/
STATIC
VOID
EFIAPI
DrawText (
  IN OUT SESSION        *Session,
  IN     UINTN          Row,
  IN     UINTN          Attribute,
  IN     EFI_STRING_ID  Id,
  ...
  )
{
  VA_LIST  Marker;
  CHAR16   *Format;
  CHAR16   Text[LINE_SIZE];

  Format = HiiGetString (Session->Hii, Id, NULL);
  if (Format == NULL) {
    return;
  }

  VA_START (Marker, Id);
  UnicodeVSPrint (Text, sizeof (Text), Format, Marker);
  VA_END (Marker);
  FreePool (Format);
  DrawLine (Session, Row, Attribute, Text);
}

#define COLOR_NORMAL   EFI_TEXT_ATTR (EFI_LIGHTGRAY, EFI_BLACK)
#define COLOR_BRIGHT   EFI_TEXT_ATTR (EFI_WHITE, EFI_BLACK)
#define COLOR_WARNING  EFI_TEXT_ATTR (EFI_YELLOW, EFI_BLACK)
#define COLOR_ERROR    EFI_TEXT_ATTR (EFI_LIGHTRED, EFI_BLACK)

STATIC
EFI_STRING_ID
ConnectionText (
  IN CONST SESSION  *Session
  )
{
  if (Session->Device.Failed != NULL) {
    return STRING_TOKEN (STR_CONN_FAILED);
  }

  if (!Session->PortState.Attached) {
    return STRING_TOKEN (STR_CONN_NO_CABLE);
  }

  if (Session->Device.Suspended) {
    return STRING_TOKEN (STR_CONN_IDLE);
  }

  if (Session->Device.Function.Configuration == 0) {
    return STRING_TOKEN (STR_CONN_WAIT_PC);
  }

  if (Session->Device.Function.Speed == UsbSpeedSuper) {
    return STRING_TOKEN (STR_CONN_SUPER);
  }

  if (Session->Device.Function.Speed == UsbSpeedFull) {
    return STRING_TOKEN (STR_CONN_FULL);
  }

  if (!Session->Port->SuperSpeedLanes) {
    return STRING_TOKEN (STR_CONN_HIGH_PORT);
  }

  if (Session->FellBack) {
    return STRING_TOKEN (STR_CONN_HIGH_FELL_BACK);
  }

  if (Session->NoSuperPhy) {
    return STRING_TOKEN (STR_CONN_HIGH_NO_PHY);
  }

  if (Session->HighSpeedOnly) {
    return STRING_TOKEN (STR_CONN_HIGH_CHOSEN);
  }

  return STRING_TOKEN (STR_CONN_HIGH);
}

STATIC
VOID
Draw (
  IN OUT SESSION  *Session
  )
{
  CHAR16         Read[24];
  CHAR16         Written[24];
  EFI_STRING_ID  Connection;

  Connection = ConnectionText (Session);
  DrawText (
    Session,
    ROW_CONNECTION,
    (Connection == STRING_TOKEN (STR_CONN_FAILED)) ? COLOR_ERROR : COLOR_BRIGHT,
    Connection,
    Session->Device.Failed
    );

  SizeText (Read, sizeof (Read), Session->Disk.BytesRead);
  SizeText (Written, sizeof (Written), Session->Disk.BytesWritten);
  DrawText (Session, ROW_READ, COLOR_NORMAL, STRING_TOKEN (STR_READ_FMT), Read, (UINT32)DivU64x32 (Session->ReadSpeed, 1000000));
  DrawText (Session, ROW_WRITTEN, COLOR_NORMAL, STRING_TOKEN (STR_WRITTEN_FMT), Written, (UINT32)DivU64x32 (Session->WriteSpeed, 1000000));

  if (Session->Disk.Commands == 0) {
    DrawText (Session, ROW_ACTIVITY, COLOR_NORMAL, STRING_TOKEN (STR_NO_ACTIVITY));
  } else {
    DrawText (
      Session,
      ROW_ACTIVITY,
      COLOR_NORMAL,
      STRING_TOKEN (STR_ACTIVITY_FMT),
      (UINT32)DivU64x32 (Session->Now - Session->LastActivity, 1000)
      );
  }

  if ((Session->Disk.DiskErrors != 0) || (Session->Disk.Refused != 0)) {
    DrawText (
      Session,
      ROW_ERRORS,
      (Session->Disk.DiskErrors != 0) ? COLOR_ERROR : COLOR_WARNING,
      STRING_TOKEN (STR_ERRORS_FMT),
      Session->Disk.DiskErrors,
      Session->Disk.Refused
      );
  }

  if (Session->Request != NULL) {
    if (Session->Auto.Working || (Session->End != EndNone)) {
      DrawLine (Session, ROW_LEFT, COLOR_NORMAL, L"");
    } else {
      DrawText (Session, ROW_LEFT, COLOR_NORMAL, STRING_TOKEN (STR_AUTO_LEFT_FMT), (UINT32)DivU64x32 (Session->AutoLeft + 999, 1000));
    }
  }

  if (Session->AskUntil != 0) {
    if (Session->AskPower && !Session->Disk.Dirty) {
      DrawText (Session, ROW_ASK, COLOR_WARNING, STRING_TOKEN (STR_ASK_POWER));
    } else {
      DrawText (Session, ROW_ASK, COLOR_WARNING, Session->Disk.Dirty ? STRING_TOKEN (STR_ASK_STOP_DIRTY) : STRING_TOKEN (STR_ASK_STOP));
    }
  } else {
    DrawLine (Session, ROW_ASK, COLOR_NORMAL, L"");
  }
}

STATIC
VOID
DrawAll (
  IN OUT SESSION  *Session
  )
{
  CHAR16  Size[24];
  CHAR16  *Name;
  UINTN   Rows;

  Session->Columns = 80;
  gST->ConOut->QueryMode (gST->ConOut, gST->ConOut->Mode->Mode, &Session->Columns, &Rows);
  gST->ConOut->SetAttribute (gST->ConOut, COLOR_NORMAL);
  gST->ConOut->EnableCursor (gST->ConOut, FALSE);
  gST->ConOut->ClearScreen (gST->ConOut);
  ZeroMem (Session->Shown, sizeof (Session->Shown));

  DrawText (Session, ROW_TITLE, COLOR_BRIGHT, STRING_TOKEN (STR_FORMSET_TITLE));

  if (Session->Request != NULL) {
    DrawText (Session, ROW_AUTO, COLOR_WARNING, STRING_TOKEN (STR_AUTO_STARTED));
  }

  if (Session->Platform != NULL) {
    DrawText (Session, ROW_CODE, COLOR_BRIGHT, STRING_TOKEN (STR_CODE_FMT), Session->Code);
  }

  SizeText (
    Size,
    sizeof (Size),
    MultU64x32 (Session->Storage->BlockIo->Media->LastBlock + 1, Session->Storage->BlockIo->Media->BlockSize)
    );
  DrawText (
    Session,
    ROW_STORAGE,
    Session->ReadOnly ? COLOR_BRIGHT : COLOR_WARNING,
    Session->ReadOnly ? STRING_TOKEN (STR_SHARING_READ_FMT) : STRING_TOKEN (STR_SHARING_WRITE_FMT),
    StorageName (Session->Storage->Kind),
    Size
    );

  Name = PortName (Session->Hii, Session->Port);
  if (Name != NULL) {
    DrawText (Session, ROW_PORT, COLOR_NORMAL, STRING_TOKEN (STR_INTRO_PORT_FMT), Name);
    FreePool (Name);
  }

  DrawText (Session, ROW_ADVICE, COLOR_NORMAL, STRING_TOKEN (STR_ADVICE));
  DrawText (Session, ROW_KEYS, COLOR_NORMAL, STRING_TOKEN (STR_KEYS));
  if (Session->Port->SuperSpeedLanes) {
    DrawText (Session, ROW_KEYS + 1, COLOR_NORMAL, STRING_TOKEN (STR_KEY_USB2));
  }

  Draw (Session);
}

//
// What goes on while the USB side waits
//

STATIC
VOID
SessionKeys (
  IN OUT SESSION  *Session
  )
{
  EFI_INPUT_KEY  Key;

  //
  // The power key asks as Esc does; the second time ends the session, and
  // the board goes off instead of restarting.
  //
  if ((Session->PowerKey != NULL) && Session->PowerKey->Held (Session->PowerKey)) {
    if (Session->AskUntil != 0) {
      Session->End      = EndByUser;
      Session->PowerOff = TRUE;
      Session->Stop     = TRUE;
      return;
    }

    Session->AskUntil = Session->Now + ASK_MS;
    Session->AskPower = TRUE;
    Session->NextDraw = 0;
  }

  while (!EFI_ERROR (gST->ConIn->ReadKeyStroke (gST->ConIn, &Key))) {
    if (Key.ScanCode == SCAN_ESC) {
      if (Session->AskUntil != 0) {
        Session->End  = EndByUser;
        Session->Stop = TRUE;
        return;
      }

      Session->AskUntil = Session->Now + ASK_MS;
      Session->AskPower = FALSE;
      Session->NextDraw = 0;
      continue;
    }

    Session->AskUntil = 0;
    Session->NextDraw = 0;
    if ((Key.UnicodeChar == L'2') && Session->Port->SuperSpeedLanes && !Session->HighSpeedOnly) {
      Session->HighSpeedOnly = TRUE;
      Session->Reconnect     = TRUE;
    }
  }
}

STATIC
VOID
SessionPort (
  IN OUT SESSION  *Session
  )
{
  EXTRAS_USB_DEVICE_PORT_STATE  State;

  if (EFI_ERROR (Session->Port->GetState (Session->Port, &State))) {
    return;                              // an I2C error, say: next time
  }

  if ((State.Attached == Session->PortState.Attached) &&
      (!State.Attached || (State.Orientation == Session->PortState.Orientation)))
  {
    Session->PortSeenCount = 0;
    return;
  }

  //
  // One look is not enough to act on.  A PC with USB PD talks on the CC line,
  // and a measurement that falls into a message reads as "nothing there";
  // acting on it would pull the disk from under a PC that is writing.
  //
  if ((Session->PortSeenCount == 0) || (State.Attached != Session->PortSeen.Attached) ||
      (State.Orientation != Session->PortSeen.Orientation))
  {
    Session->PortSeen      = State;
    Session->PortSeenCount = 0;
  }

  Session->PortSeenCount++;
  if (Session->PortSeenCount < PORT_CONFIRM) {
    Session->NextPort = Session->Now + PORT_CONFIRM_MS;
    return;
  }

  Session->PortSeenCount = 0;

  DEBUG ((DEBUG_INFO, "UsbDiskMode: %a, orientation %u\n", State.Attached ? "plugged in" : "unplugged", State.Orientation));
  if (State.Attached && !Session->PortState.Attached) {
    //
    // Maybe another cable or another PC: a new chance for SuperSpeed.
    //
    Session->HighSpeedOnly = FALSE;
    Session->FellBack      = FALSE;
  }

  Session->PortState = State;
  Session->Reconnect = TRUE;
}

STATIC
EFI_STATUS
SessionIdle (
  IN VOID  *Context
  )
{
  SESSION  *Session;
  BOOLEAN  Present;

  Session = Context;
  if (!EFI_ERROR (gBS->CheckEvent (Session->Tick))) {
    Session->Now = Milliseconds ();
    SessionKeys (Session);

    if (Session->Now >= Session->NextPort) {
      Session->NextPort = Session->Now + PORT_MS;
      SessionPort (Session);
    }

    if (Session->Disk.Commands != Session->LastCommands) {
      Session->LastCommands = Session->Disk.Commands;
      Session->LastActivity = Session->Now;
    }

    if (Session->Now >= Session->NextSpeed) {
      Session->ReadSpeed   = DivU64x64Remainder (
                               MultU64x32 (Session->Disk.BytesRead - Session->LastRead, 1000),
                               MAX (Session->Now - Session->SpeedAt, 1),
                               NULL
                               );
      Session->WriteSpeed  = DivU64x64Remainder (
                               MultU64x32 (Session->Disk.BytesWritten - Session->LastWritten, 1000),
                               MAX (Session->Now - Session->SpeedAt, 1),
                               NULL
                               );
      Session->LastRead    = Session->Disk.BytesRead;
      Session->LastWritten = Session->Disk.BytesWritten;
      Session->SpeedAt     = Session->Now;
      Session->NextSpeed   = Session->Now + SPEED_MS;
    }

    if ((Session->AskUntil != 0) && (Session->Now >= Session->AskUntil)) {
      Session->AskUntil = 0;
    }

    if (Session->Now >= Session->NextDraw) {
      Session->NextDraw = Session->Now + DRAW_MS;
      Draw (Session);
    }

    //
    // The PC is gone, politely or not: what it wrote is kept safe now, not
    // at some later time.
    //
    Present = (BOOLEAN)(Session->PortState.Attached && Session->Device.Connected && !Session->Device.Suspended);
    if (Present) {
      Session->FlushedAway = FALSE;
    } else if (Session->Disk.Dirty && !Session->FlushedAway) {
      Session->FlushedAway = TRUE;       // once; SessionFinish tries again
      UsbDiskFlush (&Session->Disk);
    }

    if (Session->Device.Running && Session->Device.Function.SuperSpeedCapable &&
        (LinkWatchCheck (
           &Session->Watch,
           Session->Now,
           Present,
           (BOOLEAN)(Session->Device.Function.Configuration != 0),
           Session->Device.Connects,
           Session->Drops
           ) == LinkWatchHighSpeed))
    {
      DEBUG ((
        DEBUG_WARN,
        "UsbDiskMode: SuperSpeed does not work here (%u connects, %u drops), high speed from now on\n",
        Session->Device.Connects,
        Session->Drops
        ));
      Session->HighSpeedOnly = TRUE;
      Session->FellBack      = TRUE;
      Session->Reconnect     = TRUE;
    }

    if ((Session->Request != NULL) && !Session->Disk.Ejected &&
        AutoIsOver (
          AutoWatchCheck (
           &Session->Auto,
           Session->Now,
           (BOOLEAN)(Present && (Session->Device.Function.Configuration != 0)),
           (BOOLEAN)(Session->Claimed || ((Session->Request->Flags & AUTO_REQUEST_PERSON) != 0)),
           Session->Disk.Transfers,
           &Session->AutoLeft
           ),
          Session->Request->Flags
          ))
    {
      Session->End       = EndTimeout;
      Session->ToMaskrom = (BOOLEAN)((Session->Request->Flags & AUTO_REQUEST_TIMEOUT_MASKROM) != 0);
      Session->Stop      = TRUE;
    }

    if (Session->Disk.Ejected) {
      if (Session->EjectedAt == 0) {
        Session->EjectedAt = Session->Now;
      } else if (Session->Now - Session->EjectedAt >= EJECT_MS) {
        Session->End  = Session->Commanded ? EndByCommand : EndEjected;
        Session->Stop = TRUE;
      }
    }
  }

  return (Session->Stop || Session->Reconnect) ? EFI_ABORTED : EFI_SUCCESS;
}

/**
  Start the controller for what is plugged in now, or leave it stopped.
**/
STATIC
VOID
SessionConnect (
  IN OUT SESSION  *Session
  )
{
  EFI_STATUS  Status;
  BOOLEAN     Super;
  BOOLEAN     Wanted;

  Session->Reconnect = FALSE;
  if (Session->Device.Running) {
    Dwc3DeviceStop (&Session->Device);
    Session->Port->Disconnect (Session->Port);
    gBS->Stall (OFF_BUS_US);
  }

  UsbDiskReset (&Session->Disk);
  Session->Device.Failed = NULL;
  Session->NextDraw      = 0;
  if (!Session->PortState.Attached) {
    return;
  }

  for (Wanted = (BOOLEAN)(Session->Port->SuperSpeedLanes && !Session->HighSpeedOnly); ; Wanted = FALSE) {
    Super  = Wanted;
    Status = Session->Port->Connect (Session->Port, &Super);
    if (EFI_ERROR (Status)) {
      Session->Device.Failed = "platform";
    } else {
      Session->Device.Function.SuperSpeedCapable = Super;
      Status = Dwc3DeviceStart (&Session->Device, Session->Port->Dwc3Base, Session->Dma);
    }

    DEBUG ((
      EFI_ERROR (Status) ? DEBUG_ERROR : DEBUG_INFO,
      "UsbDiskMode: controller start, SuperSpeed wanted %u, PHY %a: %r (%a)\n",
      Wanted,
      Super ? "up" : "not up",
      Status,
      (Session->Device.Failed != NULL) ? Session->Device.Failed : "ok"
      ));

    if (Wanted && !Super) {
      Session->NoSuperPhy = TRUE;
    }

    if (!EFI_ERROR (Status)) {
      LinkWatchStart (&Session->Watch, Session->Now);
      Session->Drops = 0;
      break;
    }

    Session->Port->Disconnect (Session->Port);
    if (!Wanted || !Super) {
      break;                             // high speed did not work either
    }

    Session->FellBack      = TRUE;
    Session->HighSpeedOnly = TRUE;
  }
}

STATIC
VOID
SessionServe (
  IN OUT SESSION  *Session
  )
{
  EFI_STATUS  Status;

  while (!Session->Stop) {
    if (Session->Reconnect) {
      SessionConnect (Session);
    }

    if (Session->Device.Function.Configuration == 0) {
      Dwc3DevicePoll (&Session->Device);
      SessionIdle (Session);
      continue;
    }

    Session->Disk.Pipe = Session->Device.Pipe;
    Status             = UsbDiskServeOne (&Session->Disk);
    if (Status == EFI_ABORTED) {
      UsbDiskReset (&Session->Disk);
      if ((Session->Device.Function.Configuration == 0) && !Session->Reconnect && !Session->Stop &&
          (Session->Device.Function.Speed == UsbSpeedSuper))
      {
        Session->Drops++;
      }
    } else if (EFI_ERROR (Status)) {
      //
      // The controller did not do what it should.  Start it again; the PC
      // sees the disk leave and come back, and the command failed.
      //
      DEBUG ((DEBUG_ERROR, "UsbDiskMode: controller error %r (%a)\n", Status, Session->Device.Failed));
      Session->Drops++;
      Session->Reconnect = TRUE;
    }
  }
}

/**
  The last page, then a restart.  Never returns.
**/
STATIC
VOID
SessionFinish (
  IN OUT SESSION  *Session
  )
{
  EFI_STATUS     Status;
  EFI_STRING_ID  Reason;
  EFI_INPUT_KEY  Key;
  UINTN          Seconds;
  UINTN          Slice;

  if (Session->Device.Running) {
    Dwc3DeviceStop (&Session->Device);
    Session->Port->Disconnect (Session->Port);
  }

  Status = (Session->Disk.Backend.Context != NULL) ? UsbDiskFlush (&Session->Disk) : EFI_SUCCESS;
  DEBUG ((
    DEBUG_INFO,
    "UsbDiskMode: over, reason %u, flush %r, read %lu, written %lu bytes, %u commands, %u disk errors, %u refused\n",
    Session->End,
    Status,
    Session->Disk.BytesRead,
    Session->Disk.BytesWritten,
    Session->Disk.Commands,
    Session->Disk.DiskErrors,
    Session->Disk.Refused
    ));

  switch (Session->End) {
    case EndEjected:
      Reason = STRING_TOKEN (STR_END_EJECTED);
      break;
    case EndDiskBusy:
      Reason = STRING_TOKEN (STR_END_DISK_BUSY);
      break;
    case EndPortBusy:
      Reason = STRING_TOKEN (STR_END_PORT_BUSY);
      break;
    case EndByCommand:
      Reason = STRING_TOKEN (STR_END_COMMAND);
      break;
    case EndTimeout:
      Reason = STRING_TOKEN (STR_END_TIMEOUT);
      break;
    default:
      Reason = STRING_TOKEN (STR_END_STOPPED);
      break;
  }

  if ((Session->Request != NULL) && ((Session->End == EndDiskBusy) || (Session->End == EndPortBusy))) {
    Session->ToMaskrom = (BOOLEAN)((Session->Request->Flags & AUTO_REQUEST_TIMEOUT_MASKROM) != 0);
  }

  Session->AskUntil = 0;
  DrawLine (Session, ROW_LEFT, COLOR_NORMAL, L"");
  DrawLine (Session, ROW_CONNECTION, COLOR_NORMAL, L"");
  DrawLine (Session, ROW_ADVICE, COLOR_NORMAL, L"");
  DrawLine (Session, ROW_KEYS, COLOR_NORMAL, L"");
  DrawLine (Session, ROW_KEYS + 1, COLOR_NORMAL, L"");
  DrawText (Session, ROW_ADVICE, COLOR_BRIGHT, Reason);
  if (EFI_ERROR (Status)) {
    DrawText (Session, ROW_ERRORS, COLOR_ERROR, STRING_TOKEN (STR_END_FLUSH_FAILED));
  }

  gST->ConIn->Reset (gST->ConIn, FALSE);
  Seconds = Session->PowerOff ? AUTO_SECONDS : RESTART_SECONDS;
  if (((Session->Request != NULL) || (Session->End == EndByCommand)) && !EFI_ERROR (Status) && (Session->Disk.DiskErrors == 0)) {
    Seconds = AUTO_SECONDS;
  }

  while (Seconds != 0) {
    if ((Session->Request == NULL) && (EFI_ERROR (Status) || (Session->Disk.DiskErrors != 0))) {
      DrawText (Session, ROW_ASK, COLOR_WARNING, STRING_TOKEN (STR_RESTART_KEY));   // somebody should read this
    } else {
      DrawText (Session, ROW_ASK, COLOR_WARNING, Session->PowerOff ? STRING_TOKEN (STR_POWER_OFF_FMT) : STRING_TOKEN (STR_RESTART_FMT), (UINT32)Seconds);
      Seconds--;
    }

    for (Slice = 0; Slice < 20; Slice++) {
      if (!EFI_ERROR (gST->ConIn->ReadKeyStroke (gST->ConIn, &Key))) {
        Seconds = 0;
        break;
      }

      gBS->Stall (50 * 1000);
    }
  }

  if (Session->PowerOff) {
    gRT->ResetSystem (EfiResetShutdown, EFI_SUCCESS, 0, NULL);
  }

  Restart (Session->Platform, Session->ToMaskrom);
}

VOID
SessionRefuse (
  IN EFI_HII_HANDLE                     Hii,
  IN EXTRAS_USB_DISK_PLATFORM_PROTOCOL  *Platform,
  IN CONST AUTO_REQUEST                 *Request,
  IN EFI_STRING_ID                      Reason
  )
{
  STATIC CONST EFI_STRING_ID  Title[] = { STRING_TOKEN (STR_FORMSET_TITLE), STRING_TOKEN (STR_AUTO_STARTED) };
  EFI_INPUT_KEY               Key;
  CHAR16                      *Text;
  UINTN                       Index;

  DEBUG ((DEBUG_ERROR, "UsbDiskMode: the request cannot be met (string %u)\n", Reason));
  gBS->SetWatchdogTimer (0, 0, 0, NULL);
  gST->ConOut->SetAttribute (gST->ConOut, COLOR_WARNING);
  gST->ConOut->ClearScreen (gST->ConOut);
  for (Index = 0; Index <= ARRAY_SIZE (Title); Index++) {
    Text = HiiGetString (Hii, (Index < ARRAY_SIZE (Title)) ? Title[Index] : Reason, NULL);
    if (Text != NULL) {
      gST->ConOut->OutputString (gST->ConOut, L"\r\n  ");
      gST->ConOut->OutputString (gST->ConOut, Text);
      FreePool (Text);
    }
  }

  gST->ConIn->Reset (gST->ConIn, FALSE);
  for (Index = 0; Index < REFUSE_SECONDS * 20; Index++) {
    if (!EFI_ERROR (gST->ConIn->ReadKeyStroke (gST->ConIn, &Key))) {
      break;
    }

    gBS->Stall (50 * 1000);
  }

  Restart (Platform, (BOOLEAN)((Request->Flags & AUTO_REQUEST_TIMEOUT_MASKROM) != 0));
}

EFI_STATUS
SessionRun (
  IN EFI_HII_HANDLE                   Hii,
  IN EXTRAS_USB_DEVICE_PORT_PROTOCOL  *Port,
  IN EXTRAS_DISK_HANDOVER_PROTOCOL    *Handover OPTIONAL,
  IN CONST STORAGE                    *Storage,
  IN BOOLEAN                          ReadOnly,
  IN EXTRAS_USB_DISK_PLATFORM_PROTOCOL  *Platform OPTIONAL,
  IN CONST AUTO_REQUEST               *Request OPTIONAL
  )
{
  EFI_STATUS            Status;
  SESSION               *Session;
  EFI_PHYSICAL_ADDRESS  Buffers;
  UINTN                 BufferPages;
  CHAR8                 Product[40];

  if ((!ReadOnly && (Handover == NULL)) || ((Request != NULL) && (Platform == NULL))) {
    return EFI_UNSUPPORTED;
  }

  BufferPages = EFI_SIZE_TO_PAGES (2 * USB_DISK_CHUNK_SIZE + USB_DISK_SMALL_SIZE);
  Buffers     = MAX_UINT32;              // below 4 GiB, for any controller's DMA
  Session     = AllocateZeroPool (sizeof (*Session));
  if (Session == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  Status = gBS->AllocatePages (AllocateMaxAddress, EfiBootServicesData, BufferPages, &Buffers);
  if (EFI_ERROR (Status)) {
    FreePool (Session);
    return Status;
  }

  Status = DmaAllocateBuffer (EfiBootServicesData, DWC3_DMA_PAGES, &Session->Dma);
  if (!EFI_ERROR (Status)) {
    Status = gBS->CreateEvent (EVT_TIMER, 0, NULL, NULL, &Session->Tick);
    if (EFI_ERROR (Status)) {
      DmaFreeBuffer (DWC3_DMA_PAGES, Session->Dma);
    }
  }

  //
  // The power key is this session's from here, before anything is written.
  //
  if (!EFI_ERROR (Status) &&
      !EFI_ERROR (gBS->LocateProtocol (&gExtrasPowerKeyProtocolGuid, NULL, (VOID **)&Session->PowerKey)))
  {
    Session->PowerKey->Take (Session->PowerKey, TRUE);
  }

  if (!EFI_ERROR (Status) && (Handover != NULL)) {
    //
    // Read only too: a copy of the disk must not change under the PC.
    //
    Status = Handover->Release (Handover, Storage->Handle);
    if (EFI_ERROR (Status)) {
      gBS->CloseEvent (Session->Tick);
      DmaFreeBuffer (DWC3_DMA_PAGES, Session->Dma);
    }
  }

  if (EFI_ERROR (Status)) {
    if (Session->PowerKey != NULL) {
      Session->PowerKey->Take (Session->PowerKey, FALSE);
    }

    gBS->FreePages (Buffers, BufferPages);
    FreePool (Session);
    return Status;
  }

  //
  // No way back from here but SessionFinish.
  //
  gBS->SetWatchdogTimer (0, 0, 0, NULL);
  Session->Hii      = Hii;
  Session->Port     = Port;
  Session->Storage  = Storage;
  Session->ReadOnly = ReadOnly;
  Session->Platform = Platform;
  Session->Request  = Request;
  Session->Now      = Milliseconds ();
  gBS->SetTimer (Session->Tick, TimerPeriodic, EFI_TIMER_PERIOD_MILLISECONDS (TICK_MS));

  DEBUG ((
    DEBUG_INFO,
    "UsbDiskMode: %s, %lu blocks of %u bytes, %a\n",
    StorageName (Storage->Kind),
    Storage->BlockIo->Media->LastBlock + 1,
    Storage->BlockIo->Media->BlockSize,
    ReadOnly ? "read only" : "the PC can write"
    ));

  SessionIdentity (Session);
  if (Request != NULL) {
    AutoWatchStart (&Session->Auto, Session->Now, Request->Timeout);
    Session->AutoLeft = Session->Auto.TimeoutMs;
  }

  AsciiSPrint (Product, sizeof (Product), "USB Disk %s", StorageName (Storage->Kind));
  Session->Device.Function.VendorId     = FixedPcdGet16 (PcdUsbDiskVendorId);
  Session->Device.Function.ProductId    = FixedPcdGet16 (PcdUsbDiskProductId);
  Session->Device.Function.Manufacturer = "Rockchip";
  Session->Device.Function.Product      = Product;
  Session->Device.Function.Serial       = Session->Serial;
  Session->Device.Idle                  = SessionIdle;
  Session->Device.IdleContext           = Session;

  DrawAll (Session);

  Status = gBS->OpenProtocol (
                  Storage->Handle,
                  &gEfiBlockIoProtocolGuid,
                  (VOID **)&Session->BlockIo,
                  gImageHandle,
                  Storage->Handle,
                  EFI_OPEN_PROTOCOL_BY_DRIVER | EFI_OPEN_PROTOCOL_EXCLUSIVE
                  );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "UsbDiskMode: the disk is in use: %r\n", Status));
    Session->End = EndDiskBusy;
    SessionFinish (Session);
  }

  EmmcStatusInit (Session);
  EmmcWriteStatus (Session, 0);          // reading clears the errors of earlier commands
  Session->MediaId                = Session->BlockIo->Media->MediaId;
  Session->Disk.Chunk[0]          = (UINT8 *)(UINTN)Buffers;
  Session->Disk.Chunk[1]          = Session->Disk.Chunk[0] + USB_DISK_CHUNK_SIZE;
  Session->Disk.Small             = Session->Disk.Chunk[1] + USB_DISK_CHUNK_SIZE;
  Session->Disk.Backend.Context   = Session;
  Session->Disk.Backend.Read      = DiskRead;
  Session->Disk.Backend.Write     = DiskWrite;
  Session->Disk.Backend.Flush     = DiskFlush;
  Session->Disk.Backend.BlockSize = Session->BlockIo->Media->BlockSize;
  Session->Disk.Backend.LastLba   = Session->BlockIo->Media->LastBlock;
  Session->Disk.Backend.ReadOnly  = (BOOLEAN)(ReadOnly || Session->BlockIo->Media->ReadOnly);
  Session->Disk.Backend.Product   = Product;
  Session->Disk.Backend.Serial    = Session->Serial;
  SessionProtect (Session);

  Status = Port->Enter (Port);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "UsbDiskMode: the port is in use: %r\n", Status));
    Session->End = EndPortBusy;
    SessionFinish (Session);
  }

  SessionServe (Session);
  SessionFinish (Session);
  return EFI_ABORTED;                    // not reached
}
