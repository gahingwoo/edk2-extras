/** @file
 *
 *  USB disk mode: the board shows its eMMC, NVMe drive or SD card to a PC as
 *  an ordinary USB disk, for writing or copying an OS image with any tool on
 *  any PC.
 *
 *  This file has the setup pages, under Device Manager:
 *
 *    1. what it is, which port, how fast;
 *    2. the storage to show, one at a time;
 *    3. what is on it, the warnings, and the two ways to start: read only,
 *       or with the PC able to write.  The second asks once more.
 *
 *  There is no setting for it, and nothing about it is saved.  Nothing starts
 *  by itself but for a request an installer has just left on the firmware's
 *  storage, which counts once (docs/USB-DISK-AUTO.md).
 *
 *  Copyright (c) 2026, Jiaxing Hu <gahing@gahingwoo.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#include "UsbDiskMode.h"
#include "UsbDiskModeFormSet.h"

#include <Guid/MdeModuleHii.h>
#include <Library/PcdLib.h>
#include <Protocol/DevicePath.h>
#include <Protocol/FormBrowser2.h>
#include <Protocol/HiiConfigAccess.h>
#include <Protocol/HiiPopup.h>

typedef struct {
  VENDOR_DEVICE_PATH          Vendor;
  EFI_DEVICE_PATH_PROTOCOL    End;
} USB_DISK_HII_PATH;

extern UINT8  UsbDiskModeBin[];

STATIC USB_DISK_HII_PATH  mHiiPath = {
  {
    { HARDWARE_DEVICE_PATH, HW_VENDOR_DP, { sizeof (VENDOR_DEVICE_PATH), 0 }
    },
    USB_DISK_MODE_HII_DEVICE_GUID
  },
  { END_DEVICE_PATH_TYPE, END_ENTIRE_DEVICE_PATH_SUBTYPE, { sizeof (EFI_DEVICE_PATH_PROTOCOL), 0 }
  }
};

STATIC EFI_GUID        mFormSetGuid = USB_DISK_MODE_FORMSET_GUID;
STATIC EFI_HANDLE      mHiiDriverHandle;
STATIC EFI_HII_HANDLE  mHiiHandle;
STATIC VOID            *mPortRegistration;

STATIC EXTRAS_USB_DEVICE_PORT_PROTOCOL  *mPort;
STATIC STORAGE                          mStorage[STORAGE_MAX];
STATIC UINTN                            mStorageCount;
STATIC UINTN                            mChosen;

STATIC CONST EFI_STRING_ID  mStorageStrings[STORAGE_MAX] = {
  STRING_TOKEN (STR_STORAGE_0), STRING_TOKEN (STR_STORAGE_1), STRING_TOKEN (STR_STORAGE_2), STRING_TOKEN (STR_STORAGE_3),
  STRING_TOKEN (STR_STORAGE_4), STRING_TOKEN (STR_STORAGE_5), STRING_TOKEN (STR_STORAGE_6), STRING_TOKEN (STR_STORAGE_7)
};

STATIC CONST EFI_STRING_ID  mPartitionStrings[STORAGE_LINES] = {
  STRING_TOKEN (STR_PARTITION_0), STRING_TOKEN (STR_PARTITION_1), STRING_TOKEN (STR_PARTITION_2),
  STRING_TOKEN (STR_PARTITION_3), STRING_TOKEN (STR_PARTITION_4), STRING_TOKEN (STR_PARTITION_5),
  STRING_TOKEN (STR_PARTITION_6), STRING_TOKEN (STR_PARTITION_7), STRING_TOKEN (STR_PARTITION_8)
};

CHAR16 *
PortName (
  IN EFI_HII_HANDLE                   Hii,
  IN EXTRAS_USB_DEVICE_PORT_PROTOCOL  *Port
  )
{
  EFI_STRING_ID  Id;
  CHAR16         *Format;
  CHAR16         *Name;

  switch (Port->Connector) {
    case ExtrasUsbConnectorTypeC:
      Id = (Port->Marking != NULL) ? STRING_TOKEN (STR_PORT_C_MARKED) : STRING_TOKEN (STR_PORT_C);
      break;
    case ExtrasUsbConnectorTypeAUpper:
      Id = STRING_TOKEN (STR_PORT_A_UPPER);
      break;
    default:
      Id = STRING_TOKEN (STR_PORT_A);
      break;
  }

  Format = HiiGetString (Hii, Id, NULL);
  if (Format == NULL) {
    return NULL;
  }

  Name = CatSPrint (NULL, Format, (Port->Marking != NULL) ? Port->Marking : L"");
  FreePool (Format);
  return Name;
}

/**
  Fill a %s string into another one, both in the language of the menus.
**/
STATIC
VOID
SetFormatted (
  IN EFI_STRING_ID  Target,
  IN EFI_STRING_ID  FormatId,
  IN CONST CHAR16   *First,
  IN CONST CHAR16   *Second OPTIONAL
  )
{
  CHAR16  *Format;
  CHAR16  *Text;

  Format = HiiGetString (mHiiHandle, FormatId, NULL);
  if (Format == NULL) {
    return;
  }

  Text = CatSPrint (NULL, Format, First, (Second != NULL) ? Second : L"");
  if (Text != NULL) {
    HiiSetString (mHiiHandle, Target, Text, NULL);
    FreePool (Text);
  }

  FreePool (Format);
}

//
// The parts of a form that depend on what is there, between two labels.
//
typedef struct {
  VOID    *Start;
  VOID    *End;
} FORM_UPDATE;

STATIC
BOOLEAN
UpdateBegin (
  OUT FORM_UPDATE  *Update,
  IN  UINT16       Label
  )
{
  EFI_IFR_GUID_LABEL  *StartLabel;
  EFI_IFR_GUID_LABEL  *EndLabel;

  Update->Start = HiiAllocateOpCodeHandle ();
  Update->End   = HiiAllocateOpCodeHandle ();
  if ((Update->Start == NULL) || (Update->End == NULL)) {
    return FALSE;
  }

  StartLabel = (EFI_IFR_GUID_LABEL *)HiiCreateGuidOpCode (Update->Start, &gEfiIfrTianoGuid, NULL, sizeof (EFI_IFR_GUID_LABEL));
  EndLabel   = (EFI_IFR_GUID_LABEL *)HiiCreateGuidOpCode (Update->End, &gEfiIfrTianoGuid, NULL, sizeof (EFI_IFR_GUID_LABEL));
  if ((StartLabel == NULL) || (EndLabel == NULL)) {
    return FALSE;
  }

  StartLabel->ExtendOpCode = EFI_IFR_EXTEND_OP_LABEL;
  StartLabel->Number       = Label;
  EndLabel->ExtendOpCode   = EFI_IFR_EXTEND_OP_LABEL;
  EndLabel->Number         = USB_DISK_LABEL_END;
  return TRUE;
}

STATIC
VOID
UpdateLine (
  IN OUT FORM_UPDATE    *Update,
  IN     EFI_STRING_ID  Text
  )
{
  HiiCreateSubTitleOpCode (Update->Start, Text, 0, 0, 0);
}

STATIC
VOID
UpdateEnd (
  IN OUT FORM_UPDATE  *Update,
  IN     EFI_FORM_ID  Form
  )
{
  if ((Update->Start != NULL) && (Update->End != NULL)) {
    HiiUpdateForm (mHiiHandle, &mFormSetGuid, Form, Update->Start, Update->End);
  }

  if (Update->Start != NULL) {
    HiiFreeOpCodeHandle (Update->Start);
  }

  if (Update->End != NULL) {
    HiiFreeOpCodeHandle (Update->End);
  }
}

STATIC
EXTRAS_DISK_HANDOVER_PROTOCOL *
Handover (
  VOID
  )
{
  EXTRAS_DISK_HANDOVER_PROTOCOL  *Protocol;

  if (EFI_ERROR (gBS->LocateProtocol (&gExtrasDiskHandoverProtocolGuid, NULL, (VOID **)&Protocol))) {
    return NULL;
  }

  return Protocol;
}

STATIC
EXTRAS_USB_DISK_PLATFORM_PROTOCOL *
Platform (
  VOID
  )
{
  EXTRAS_USB_DISK_PLATFORM_PROTOCOL  *Protocol;

  if (EFI_ERROR (gBS->LocateProtocol (&gExtrasUsbDiskPlatformProtocolGuid, NULL, (VOID **)&Protocol)) ||
      (Protocol->RegionCount > USB_DISK_REGIONS))
  {
    return NULL;
  }

  return Protocol;
}

VOID
FirmwareVersion (
  OUT CHAR8  *Text,
  IN  UINTN  Size
  )
{
  CONST CHAR16  *Version;
  UINTN         Index;

  Version = PcdGetPtr (PcdFirmwareVersionString);
  for (Index = 0; (Index + 1 < Size) && (Version[Index] != L'\0'); Index++) {
    Text[Index] = ((Version[Index] >= L' ') && (Version[Index] < 0x7F)) ? (CHAR8)Version[Index] : '?';
  }

  Text[Index] = '\0';
}

STATIC
VOID
BuildIntro (
  VOID
  )
{
  CHAR16  *Name;

  Name = PortName (mHiiHandle, mPort);
  if (Name != NULL) {
    SetFormatted (STRING_TOKEN (STR_INTRO_PORT), STRING_TOKEN (STR_INTRO_PORT_FMT), Name, NULL);
    FreePool (Name);
  }

  SetFormatted (
    STRING_TOKEN (STR_INTRO_SPEED),
    mPort->SuperSpeedLanes ? STRING_TOKEN (STR_INTRO_SPEED_USB3) : STRING_TOKEN (STR_INTRO_SPEED_USB2),
    L"",
    NULL
    );
}

STATIC
VOID
BuildStorageForm (
  VOID
  )
{
  FORM_UPDATE  Update;
  UINTN        Index;
  CHAR16       Size[24];

  mStorageCount = StorageFind (Handover (), mStorage, STORAGE_MAX);

  if (UpdateBegin (&Update, USB_DISK_LABEL_STORAGE)) {
    if (mStorageCount == 0) {
      UpdateLine (&Update, STRING_TOKEN (STR_NO_STORAGE));
    }

    for (Index = 0; Index < mStorageCount; Index++) {
      SizeText (
        Size,
        sizeof (Size),
        MultU64x32 (mStorage[Index].BlockIo->Media->LastBlock + 1, mStorage[Index].BlockIo->Media->BlockSize)
        );
      SetFormatted (
        mStorageStrings[Index],
        ((mStorage[Index].Flags & EXTRAS_DISK_RUNNING_FIRMWARE) != 0) ? STRING_TOKEN (STR_STORAGE_FIRMWARE_FMT)
                                                                      : STRING_TOKEN (STR_STORAGE_FMT),
        StorageName (mStorage[Index].Kind),
        Size
        );
      HiiCreateGotoOpCode (
        Update.Start,
        USB_DISK_FORM_CONFIRM,
        mStorageStrings[Index],
        STRING_TOKEN (STR_STORAGE_HELP),
        EFI_IFR_FLAG_CALLBACK,
        (EFI_QUESTION_ID)(USB_DISK_QUESTION_STORAGE + Index)
        );
    }
  }

  UpdateEnd (&Update, USB_DISK_FORM_STORAGE);
}

STATIC
VOID
BuildConfirmForm (
  IN UINTN  Chosen
  )
{
  FORM_UPDATE    Update;
  CONST STORAGE  *Storage;
  CHAR16         (*Lines)[STORAGE_LINE_SIZE];
  CHAR16         Size[24];
  CHAR16         Number[24];
  UINTN          Count;
  UINTN          Index;

  mChosen = Chosen;
  Storage = &mStorage[Chosen];
  Lines   = AllocateZeroPool (STORAGE_LINES * sizeof (*Lines));

  if ((Lines != NULL) && UpdateBegin (&Update, USB_DISK_LABEL_CONTENTS)) {
    SizeText (Size, sizeof (Size), MultU64x32 (Storage->BlockIo->Media->LastBlock + 1, Storage->BlockIo->Media->BlockSize));
    SetFormatted (STRING_TOKEN (STR_CHOSEN), STRING_TOKEN (STR_CHOSEN_FMT), StorageName (Storage->Kind), Size);
    UpdateLine (&Update, STRING_TOKEN (STR_CHOSEN));

    if (Storage->BlockIo->Media->BlockSize != 512) {
      UnicodeSPrint (Number, sizeof (Number), L"%u", Storage->BlockIo->Media->BlockSize);
      SetFormatted (STRING_TOKEN (STR_SECTORS), STRING_TOKEN (STR_SECTORS_FMT), Number, NULL);
      UpdateLine (&Update, STRING_TOKEN (STR_SECTORS));
    }

    Count = StorageContents (Storage, Lines);
    UpdateLine (&Update, (Count == 0) ? STRING_TOKEN (STR_NO_PARTITIONS) : STRING_TOKEN (STR_PARTITIONS));
    for (Index = 0; (Index < Count) && (Index < STORAGE_LINES); Index++) {
      if ((Index == STORAGE_LINES - 1) && (Count > STORAGE_LINES)) {
        UnicodeSPrint (Number, sizeof (Number), L"%u", (UINT32)(Count - Index));
        SetFormatted (mPartitionStrings[Index], STRING_TOKEN (STR_MORE_FMT), Number, NULL);
      } else {
        HiiSetString (mHiiHandle, mPartitionStrings[Index], Lines[Index], NULL);
      }

      UpdateLine (&Update, mPartitionStrings[Index]);
    }

    UpdateLine (&Update, STRING_TOKEN (STR_NULL));
    if ((Storage->Flags & EXTRAS_DISK_RUNNING_FIRMWARE) != 0) {
      UpdateLine (&Update, STRING_TOKEN (STR_WARN_FIRMWARE_1));
      UpdateLine (&Update, STRING_TOKEN (STR_WARN_FIRMWARE_2));
      UpdateLine (&Update, STRING_TOKEN (STR_WARN_FIRMWARE_3));
    } else if ((Storage->Flags & EXTRAS_DISK_BOOT_LOADER) != 0) {
      UpdateLine (&Update, STRING_TOKEN (STR_WARN_LOADER_1));
      UpdateLine (&Update, STRING_TOKEN (STR_WARN_LOADER_2));
    }

    if ((Storage->Flags & EXTRAS_DISK_SETTINGS) != 0) {
      UpdateLine (&Update, STRING_TOKEN (STR_WARN_SETTINGS));
    }

    UpdateLine (&Update, STRING_TOKEN (STR_WARN_ALL_1));
    UpdateLine (&Update, STRING_TOKEN (STR_WARN_ALL_2));
    UpdateLine (&Update, STRING_TOKEN (STR_NULL));
    UpdateEnd (&Update, USB_DISK_FORM_CONFIRM);
  }

  if (Lines != NULL) {
    FreePool (Lines);
  }
}

STATIC
VOID
Message (
  IN EFI_STRING_ID  Text
  )
{
  EFI_HII_POPUP_PROTOCOL  *Popup;

  if (!EFI_ERROR (gBS->LocateProtocol (&gEfiHiiPopupProtocolGuid, NULL, (VOID **)&Popup))) {
    Popup->CreatePopup (Popup, EfiHiiPopupStyleError, EfiHiiPopupTypeOk, mHiiHandle, Text, NULL);
  }
}

STATIC
VOID
Start (
  IN BOOLEAN  ReadOnly
  )
{
  EFI_HII_POPUP_PROTOCOL   *Popup;
  EFI_HII_POPUP_SELECTION  Answer;
  CONST STORAGE            *Storage;
  EFI_STATUS               Status;

  if (mChosen >= mStorageCount) {
    return;
  }

  Storage = &mStorage[mChosen];
  if (!ReadOnly) {
    if (Handover () == NULL) {
      Message (STRING_TOKEN (STR_NO_HANDOVER));
      return;
    }

    if (Storage->BlockIo->Media->ReadOnly) {
      Message (STRING_TOKEN (STR_IS_READ_ONLY));
      return;
    }

    Answer = EfiHiiPopupSelectionNo;
    Status = gBS->LocateProtocol (&gEfiHiiPopupProtocolGuid, NULL, (VOID **)&Popup);
    if (!EFI_ERROR (Status)) {
      Status = Popup->CreatePopup (
                        Popup,
                        EfiHiiPopupStyleWarning,
                        EfiHiiPopupTypeYesNo,
                        mHiiHandle,
                        ((Storage->Flags & EXTRAS_DISK_RUNNING_FIRMWARE) != 0) ? STRING_TOKEN (STR_ASK_FIRMWARE)
                                                                               : STRING_TOKEN (STR_ASK_WRITE),
                        &Answer
                        );
    }

    if (EFI_ERROR (Status) || (Answer != EfiHiiPopupSelectionYes)) {
      return;
    }
  }

  Status = SessionRun (mHiiHandle, mPort, Handover (), Storage, ReadOnly, Platform (), NULL);
  DEBUG ((DEBUG_ERROR, "UsbDiskMode: did not start: %r\n", Status));
  Message (STRING_TOKEN (STR_DID_NOT_START));
}

STATIC
EFI_STATUS
EFIAPI
UsbDiskExtractConfig (
  IN  CONST EFI_HII_CONFIG_ACCESS_PROTOCOL  *This,
  IN  CONST EFI_STRING                      Request,
  OUT EFI_STRING                            *Progress,
  OUT EFI_STRING                            *Results
  )
{
  if ((Progress == NULL) || (Results == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  *Progress = Request;
  return EFI_NOT_FOUND;
}

STATIC
EFI_STATUS
EFIAPI
UsbDiskRouteConfig (
  IN  CONST EFI_HII_CONFIG_ACCESS_PROTOCOL  *This,
  IN  CONST EFI_STRING                      Configuration,
  OUT EFI_STRING                            *Progress
  )
{
  if ((Configuration == NULL) || (Progress == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  *Progress = Configuration;
  return EFI_NOT_FOUND;
}

STATIC
EFI_STATUS
EFIAPI
UsbDiskCallback (
  IN     CONST EFI_HII_CONFIG_ACCESS_PROTOCOL  *This,
  IN     EFI_BROWSER_ACTION                    Action,
  IN     EFI_QUESTION_ID                       QuestionId,
  IN     UINT8                                 Type,
  IN OUT EFI_IFR_TYPE_VALUE                    *Value,
  OUT    EFI_BROWSER_ACTION_REQUEST            *ActionRequest
  )
{
  //
  // CHANGING comes before the browser opens the next form: the time to fill
  // that form in.  The two start entries run on CHANGED, which follows.
  //
  if (Action == EFI_BROWSER_ACTION_FORM_OPEN) {
    if (QuestionId == USB_DISK_QUESTION_CHOOSE) {
      BuildIntro ();                     // the language may have changed since
    }

    return EFI_SUCCESS;
  }

  if (Action == EFI_BROWSER_ACTION_CHANGING) {
    if (QuestionId == USB_DISK_QUESTION_CHOOSE) {
      BuildStorageForm ();
    } else if ((QuestionId >= USB_DISK_QUESTION_STORAGE) && (QuestionId < USB_DISK_QUESTION_STORAGE + mStorageCount)) {
      BuildConfirmForm (QuestionId - USB_DISK_QUESTION_STORAGE);
    }

    return EFI_SUCCESS;
  }

  if (Action != EFI_BROWSER_ACTION_CHANGED) {
    return EFI_UNSUPPORTED;
  }

  if ((QuestionId == USB_DISK_QUESTION_READ_ONLY) || (QuestionId == USB_DISK_QUESTION_WRITE)) {
    Start ((BOOLEAN)(QuestionId == USB_DISK_QUESTION_READ_ONLY));
  }

  if (ActionRequest != NULL) {
    *ActionRequest = EFI_BROWSER_ACTION_REQUEST_NONE;
  }

  return EFI_SUCCESS;
}

STATIC EFI_HII_CONFIG_ACCESS_PROTOCOL  mConfigAccess = {
  UsbDiskExtractConfig,
  UsbDiskRouteConfig,
  UsbDiskCallback
};

//
// A request of an installer
//

STATIC AUTO_REQUEST  mRequest;
STATIC BOOLEAN       mRequestTaken;
STATIC CONST CHAR8   *mSaid;             // why there was no request

/**
  Read or write the place on the storage this firmware was started from.
**/
STATIC
EFI_STATUS
PlaceAccess (
  IN     EXTRAS_USB_DISK_PLATFORM_PROTOCOL  *Board,
  IN     BOOLEAN                            Write,
  IN OUT VOID                               *Buffer
  )
{
  EFI_BLOCK_IO_PROTOCOL  *BlockIo;
  EFI_STATUS             Status;
  EFI_LBA                Lba;
  UINTN                  Index;

  if (Board->PlaceAccess != NULL) {
    return Board->PlaceAccess (Board, Write, Buffer);
  }

  mStorageCount = StorageFind (Handover (), mStorage, STORAGE_MAX);
  for (Index = 0; Index < mStorageCount; Index++) {
    if ((mStorage[Index].Flags & EXTRAS_DISK_RUNNING_FIRMWARE) != 0) {
      break;
    }
  }

  if (Index == mStorageCount) {
    return EFI_NOT_FOUND;
  }

  BlockIo = mStorage[Index].BlockIo;
  Lba     = USB_DISK_PLACE_OFFSET / BlockIo->Media->BlockSize;
  if (!Write) {
    return BlockIo->ReadBlocks (BlockIo, BlockIo->Media->MediaId, Lba, USB_DISK_PLACE_SIZE, Buffer);
  }

  Status = BlockIo->WriteBlocks (BlockIo, BlockIo->Media->MediaId, Lba, USB_DISK_PLACE_SIZE, Buffer);
  if (!EFI_ERROR (Status)) {
    Status = BlockIo->FlushBlocks (BlockIo);
  }

  return Status;
}

STATIC
EFI_STATUS
EFIAPI
AutoTake (
  IN EXTRAS_USB_DISK_AUTO_PROTOCOL  *This
  )
{
  EXTRAS_USB_DISK_PLATFORM_PROTOCOL  *Board;
  EFI_STATUS                         Status;
  CONST CHAR8                        *Note;
  UINT8                              *Place;
  UINT8                              *Back;

  Board = Platform ();
  if ((mPort == NULL) || (mHiiHandle == NULL) || (Board == NULL) || (Handover () == NULL)) {
    return EFI_NOT_FOUND;
  }

  //
  // A page each: some disk drivers want aligned buffers.
  //
  Place = AllocatePages (2);
  if (Place == NULL) {
    return EFI_NOT_FOUND;
  }

  Back   = Place + EFI_PAGE_SIZE;
  Status = PlaceAccess (Board, FALSE, Place);
  if (EFI_ERROR (Status) || !AutoRequestParse (Place, &mRequest)) {
    //
    // Said once: the platform asks again when more disks are connected.
    //
    Note = EFI_ERROR (Status) ? "the firmware's storage cannot be read (yet)" : AutoRequestNote (Place);
    if (Note != mSaid) {
      mSaid = Note;
      DEBUG ((DEBUG_INFO, "UsbDiskMode: not asked for: %a: %r\n", Note, Status));
    }

    FreePages (Place, 2);
    return EFI_NOT_FOUND;
  }

  //
  // Gone before anything else happens, and only believed when read back:
  // whatever goes wrong from here on, the next start is a normal one.
  // The other half of the place is the card of this firmware, which stays.
  //
  ZeroMem (Place, USB_DISK_PLACE_SIZE / 2);
  Status = PlaceAccess (Board, TRUE, Place);
  if (!EFI_ERROR (Status)) {
    Status = PlaceAccess (Board, FALSE, Back);
  }

  if (!EFI_ERROR (Status) && (CompareMem (Place, Back, USB_DISK_PLACE_SIZE) != 0)) {
    Status = EFI_DEVICE_ERROR;
  }

  FreePages (Place, 2);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "UsbDiskMode: the request could not be erased, it does not count: %r\n", Status));
    return EFI_DEVICE_ERROR;
  }

  DEBUG ((DEBUG_INFO, "UsbDiskMode: request, storage %u, flags 0x%x, %u s\n", mRequest.Storage, mRequest.Flags, mRequest.Timeout));
  mRequestTaken = TRUE;
  return EFI_SUCCESS;
}

STATIC
VOID
EFIAPI
AutoRun (
  IN EXTRAS_USB_DISK_AUTO_PROTOCOL  *This
  )
{
  EXTRAS_USB_DISK_PLATFORM_PROTOCOL  *Board;
  STORAGE_KIND                       Kind;
  EFI_STRING_ID                      Reason;
  UINTN                              Index;
  UINTN                              Found;
  BOOLEAN                            ReadOnly;

  Board = Platform ();
  if (!mRequestTaken || (Board == NULL)) {
    return;
  }

  mRequestTaken = FALSE;
  switch (mRequest.Storage) {
    case AUTO_STORAGE_EMMC:
      Kind = StorageEmmc;
      break;
    case AUTO_STORAGE_SD:
      Kind = StorageSdCard;
      break;
    default:
      Kind = StorageNvme;
      break;
  }

  mStorageCount = StorageFind (Handover (), mStorage, STORAGE_MAX);
  Found         = 0;
  mChosen       = 0;
  for (Index = 0; Index < mStorageCount; Index++) {
    if (mStorage[Index].Kind == Kind) {
      mChosen = Index;
      Found++;
    }
  }

  ReadOnly = (BOOLEAN)((mRequest.Flags & AUTO_REQUEST_WRITE) == 0);
  Reason   = STRING_TOKEN (STR_AUTO_NOT_STARTED);
  if (Found == 0) {
    Reason = STRING_TOKEN (STR_AUTO_NO_STORAGE);
  } else if (Found > 1) {
    Reason = STRING_TOKEN (STR_AUTO_TWO);
  } else if (!ReadOnly && mStorage[mChosen].BlockIo->Media->ReadOnly) {
    Reason = STRING_TOKEN (STR_IS_READ_ONLY);
  } else {
    SessionRun (mHiiHandle, mPort, Handover (), &mStorage[mChosen], ReadOnly, Board, &mRequest);
  }

  SessionRefuse (mHiiHandle, Board, &mRequest, Reason);
}

STATIC
EFI_STATUS
EFIAPI
AutoOpen (
  IN EXTRAS_USB_DISK_AUTO_PROTOCOL  *This
  )
{
  EFI_FORM_BROWSER2_PROTOCOL  *Browser;
  EFI_STATUS                  Status;

  if (mHiiHandle == NULL) {
    return EFI_NOT_READY;
  }

  Status = gBS->LocateProtocol (&gEfiFormBrowser2ProtocolGuid, NULL, (VOID **)&Browser);
  if (!EFI_ERROR (Status)) {
    DEBUG ((DEBUG_INFO, "UsbDiskMode: pages opened\n"));
    Status = Browser->SendForm (Browser, &mHiiHandle, 1, &mFormSetGuid, 0, NULL, NULL);
    DEBUG ((DEBUG_INFO, "UsbDiskMode: pages left: %r\n", Status));
  }

  return Status;
}

STATIC EXTRAS_USB_DISK_AUTO_PROTOCOL  mAuto = {
  EXTRAS_USB_DISK_AUTO_REVISION,
  AutoTake,
  AutoRun,
  AutoOpen
};

/**
  The platform has said which port can be a device: show the pages.  On a
  board without one they never appear.
**/
STATIC
VOID
EFIAPI
PortNotify (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  EFI_STATUS  Status;

  if ((mPort != NULL) ||
      EFI_ERROR (gBS->LocateProtocol (&gExtrasUsbDevicePortProtocolGuid, NULL, (VOID **)&mPort)))
  {
    return;
  }

  Status = gBS->InstallMultipleProtocolInterfaces (
                  &mHiiDriverHandle,
                  &gEfiDevicePathProtocolGuid,
                  &mHiiPath,
                  &gEfiHiiConfigAccessProtocolGuid,
                  &mConfigAccess,
                  &gExtrasUsbDiskAutoProtocolGuid,
                  &mAuto,
                  NULL
                  );
  if (EFI_ERROR (Status)) {
    return;
  }

  mHiiHandle = HiiAddPackages (&mFormSetGuid, mHiiDriverHandle, UsbDiskModeDxeStrings, UsbDiskModeBin, NULL);
  if (mHiiHandle == NULL) {
    DEBUG ((DEBUG_ERROR, "UsbDiskMode: could not add the setup pages\n"));
    return;
  }

  DEBUG ((DEBUG_INFO, "UsbDiskMode: ready, controller 0x%lx\n", (UINT64)mPort->Dwc3Base));
  gBS->CloseEvent (Event);
}

EFI_STATUS
EFIAPI
UsbDiskModeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  if (EfiCreateProtocolNotifyEvent (
        &gExtrasUsbDevicePortProtocolGuid,
        TPL_CALLBACK,
        PortNotify,
        NULL,
        &mPortRegistration
        ) == NULL)
  {
    return EFI_OUT_OF_RESOURCES;
  }

  return EFI_SUCCESS;
}
