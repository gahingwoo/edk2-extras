/** @file
 *
 *  "Armbian (U-Boot)", the boot option for the application that starts
 *  Armbian's own U-Boot once, and the entries that belong last in BootOrder.
 *
 *  Copyright (c) 2015 - 2016, Red Hat, Inc.
 *  Copyright (c) 2026, Jiaxing Hu <gahing@gahingwoo.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#include <Uefi.h>
#include <Guid/BootDiscoveryPolicy.h>
#include <Guid/GlobalVariable.h>
#include <Library/PcdLib.h>
#include <Library/PrintLib.h>
#include <Protocol/BlockIo.h>
#include <Protocol/LoadedImage.h>

#include "SystemPicker.h"

//
// How long PlatformProbeArmbianOnce () waits for a slow disk: 3 s.
//
#define ARMBIAN_WAIT_STEP   (100 * 1000)
#define ARMBIAN_WAIT_TRIES  30

//
// "Armbian (U-Boot)" is the only system there is: PlatformDemoteBootOptions ()
// keeps it behind the other disks.
//
STATIC BOOLEAN  mArmbianLast;

/**
  TRUE if Option boots FileGuid from a firmware volume (Fv(...)/FvFile(GUID),
  whatever its description or attributes).
**/
STATIC
BOOLEAN
IsFvFileOption (
  IN CONST EFI_BOOT_MANAGER_LOAD_OPTION  *Option,
  IN CONST EFI_GUID                      *FileGuid
  )
{
  EFI_DEVICE_PATH_PROTOCOL  *Node;

  for (Node = Option->FilePath; !IsDevicePathEnd (Node); Node = NextDevicePathNode (Node)) {
    if (  (DevicePathType (Node) == MEDIA_DEVICE_PATH)
       && (DevicePathSubType (Node) == MEDIA_PIWG_FW_FILE_DP))
    {
      return CompareGuid (&((MEDIA_FW_VOL_FILEPATH_DEVICE_PATH *)Node)->FvFileName, FileGuid);
    }
  }

  return FALSE;
}

/**
  Move Boot#### OptionNumber from the front of BootOrder to its end, if it
  is at the front and not alone there.
**/
STATIC
VOID
PlatformKeepOptionOffFront (
  IN UINTN  OptionNumber
  )
{
  UINT16  *BootOrder;
  UINTN   Size;
  UINTN   Count;

  GetEfiGlobalVariable2 (EFI_BOOT_ORDER_VARIABLE_NAME, (VOID **)&BootOrder, &Size);
  if (BootOrder == NULL) {
    return;
  }

  Count = Size / sizeof (UINT16);
  if ((Count > 1) && (BootOrder[0] == OptionNumber)) {
    CopyMem (&BootOrder[0], &BootOrder[1], (Count - 1) * sizeof (UINT16));
    BootOrder[Count - 1] = (UINT16)OptionNumber;
    gRT->SetVariable (
           EFI_BOOT_ORDER_VARIABLE_NAME,
           &gEfiGlobalVariableGuid,
           EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS | EFI_VARIABLE_NON_VOLATILE,
           Size,
           BootOrder
           );
    DEBUG ((DEBUG_INFO, "%a: Boot%04x moved to the end of BootOrder\n", __func__, (UINT32)OptionNumber));
  }

  FreePool (BootOrder);
}

BOOLEAN
PlatformIsArmbianOnceOption (
  IN CONST EFI_BOOT_MANAGER_LOAD_OPTION  *Option
  )
{
  return (BOOLEAN)((gSystemPicker->ArmbianFile != NULL) && IsFvFileOption (Option, gSystemPicker->ArmbianFile));
}

/**
  How many disks and partitions there are.
**/
STATIC
UINTN
PlatformBlockIoCount (
  VOID
  )
{
  EFI_HANDLE  *Handles;
  UINTN       Count;

  if (EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &Count, &Handles))) {
    return 0;
  }

  FreePool (Handles);
  return Count;
}

/**
  ProbeUBoot () and a system for that U-Boot, with a second look when there
  is none: when not all disks were connected, and, with Armbian as the
  default, for a USB disk that needs some time after power on.

  @retval EFI_NO_MEDIA  no system for it on any disk
  @return               else what ProbeUBoot () says
**/
STATIC
EFI_STATUS
PlatformProbeArmbianOnce (
  IN OUT CHAR16  *Description,
  IN     UINTN   Chars
  )
{
  EFI_STATUS  Status;
  UINTN       Tries;
  UINTN       Count;
  UINTN       Before;
  BOOLEAN     All;
  BOOLEAN     Here;

  if (gSystemPicker->NoLateUBoot) {
    Status = gSystemPicker->ProbeUBoot (Description, Chars);
    if (EFI_ERROR (Status)) {
      return Status;
    }
  }

  All  = (BOOLEAN)(PcdGet32 (PcdBootDiscoveryPolicy) == BDP_CONNECT_ALL);
  Here = BootEntryUBootSystemIsHere ();
  if (!Here && !All) {
    EfiBootManagerConnectAll ();
    All  = TRUE;
    Here = BootEntryUBootSystemIsHere ();
  }

  //
  // The U-Boot may be on the disk that is late, too: a system first, then
  // what is to start it.
  //
  if (!Here && PlatformStartsArmbian ()) {
    DEBUG ((DEBUG_INFO, "%a: no system for U-Boot, waiting for a slow disk\n", __func__));
    Before = PlatformBlockIoCount ();
    for (Tries = 0; !Here && (Tries < ARMBIAN_WAIT_TRIES); Tries++) {
      gBS->Stall (ARMBIAN_WAIT_STEP);
      Count = PlatformBlockIoCount ();
      if (Count != Before) {
        Here = BootEntryUBootSystemIsHere ();
      }

      Before = Count;
    }
  }

  if (!Here) {
    return EFI_NO_MEDIA;
  }

  if (gSystemPicker->NoLateUBoot) {
    return EFI_SUCCESS;
  }

  Status = gSystemPicker->ProbeUBoot (Description, Chars);
  if (EFI_ERROR (Status) && !All) {
    EfiBootManagerConnectAll ();
    Status = gSystemPicker->ProbeUBoot (Description, Chars);
  }

  return Status;
}

/**
  Add the option, not active and last in BootOrder.
**/
STATIC
VOID
PlatformAddArmbianOption (
  IN CHAR16  *Description
  )
{
  EFI_STATUS                         Status;
  EFI_LOADED_IMAGE_PROTOCOL          *LoadedImage;
  MEDIA_FW_VOL_FILEPATH_DEVICE_PATH  FileNode;
  EFI_DEVICE_PATH_PROTOCOL           *DevicePath;
  EFI_BOOT_MANAGER_LOAD_OPTION       Option;

  Status = gBS->HandleProtocol (gImageHandle, &gEfiLoadedImageProtocolGuid, (VOID **)&LoadedImage);
  if (EFI_ERROR (Status)) {
    return;
  }

  EfiInitializeFwVolDevicepathNode (&FileNode, gSystemPicker->ArmbianFile);
  DevicePath = AppendDevicePathNode (DevicePathFromHandle (LoadedImage->DeviceHandle), (EFI_DEVICE_PATH_PROTOCOL *)&FileNode);
  if (DevicePath == NULL) {
    return;
  }

  Status = EfiBootManagerInitializeLoadOption (&Option, LoadOptionNumberUnassigned, LoadOptionTypeBoot, 0, Description, DevicePath, NULL, 0);
  FreePool (DevicePath);
  if (EFI_ERROR (Status)) {
    return;
  }

  Status = EfiBootManagerAddLoadOptionVariable (&Option, MAX_UINTN);
  DEBUG ((DEBUG_INFO, "%a: Boot%04x \"%s\": %r\n", __func__, (UINT32)Option.OptionNumber, Description, Status));
  EfiBootManagerFreeLoadOption (&Option);
}

//
// The drives with a system for U-Boot, in its order, and the one it starts
// (mUBootSystemCount: cannot be told).
//
STATIC BOOT_ENTRY_UBOOT_SYSTEM  mUBootSystems[BootEntryDriveMax];
STATIC UINTN                    mUBootSystemCount;
STATIC UINTN                    mUBootStarts;
STATIC BOOLEAN                  mUBootTakesDrive;   // it can be sent to another

/**
  Look for the system "Armbian (U-Boot)" starts.  Reads only, of the disks
  that are connected.
**/
STATIC
VOID
PlatformFindUBootSystem (
  VOID
  )
{
  mUBootSystemCount = BootEntryUBootSystemsFirst (gSystemPicker->DriveOf, gSystemPicker->UBootFirst, mUBootSystems);
  mUBootStarts      = BootEntryUBootStarts (mUBootSystems, mUBootSystemCount);
  mUBootTakesDrive  = (BOOLEAN)(  (mUBootSystemCount > 1)
                               && (gSystemPicker->SendUBootTo != NULL)
                               && (gSystemPicker->UBootTakesDrive != NULL)
                               && gSystemPicker->UBootTakesDrive ());
}

/**
  PlatformArmbianName () for mUBootSystems[Which].
**/
STATIC
CONST CHAR16 *
PlatformUBootSystemName (
  IN  UINTN         Which,
  IN  CONST CHAR8   *Language  OPTIONAL,
  OUT CONST CHAR16  **Detail
  )
{
  STATIC CHAR16  Names[BootEntryDriveMax][48];
  STATIC CHAR16  Via[32];
  CONST CHAR16   *Drive;
  CHAR16         *SdCard;
  CHAR16         *Text;
  EFI_HII_HANDLE Strings;

  *Detail = NULL;
  Strings = PlatformPickerStrings ();
  if (Which >= mUBootSystemCount) {
    return NULL;
  }

  SdCard = NULL;
  switch (mUBootSystems[Which].Drive) {
    case BootEntryDriveSd:
      SdCard = (Strings != NULL) ? HiiGetString (Strings, STRING_TOKEN (STR_PICKER_SD_CARD), Language) : NULL;
      Drive  = (SdCard != NULL) ? SdCard : L"SD card";
      break;
    case BootEntryDriveEmmc:
      Drive = L"eMMC";
      break;
    case BootEntryDriveNvme:
      Drive = L"NVMe";
      break;
    case BootEntryDriveSata:
      Drive = L"SATA";
      break;
    case BootEntryDriveUsb:
      Drive = L"USB";
      break;
    default:
      return NULL;
  }

  UnicodeSPrint (Names[Which], sizeof (Names[Which]), L"%s (%s)", mUBootSystems[Which].Armbian ? L"Armbian" : L"Linux", Drive);
  if (SdCard != NULL) {
    FreePool (SdCard);
  }

  Text = (Strings != NULL) ? HiiGetString (Strings, STRING_TOKEN (STR_PICKER_VIA_UBOOT), Language) : NULL;
  StrCpyS (Via, ARRAY_SIZE (Via), L"via U-Boot");
  if (Text != NULL) {
    if (StrLen (Text) < ARRAY_SIZE (Via)) {
      StrCpyS (Via, ARRAY_SIZE (Via), Text);
    }

    FreePool (Text);
  }

  *Detail = Via;
  return Names[Which];
}

CONST CHAR16 *
PlatformArmbianName (
  IN  CONST CHAR8   *Language  OPTIONAL,
  OUT CONST CHAR16  **Detail
  )
{
  return PlatformUBootSystemName (mUBootStarts, Language, Detail);
}

CONST CHAR16 *
PlatformArmbianOther (
  IN OUT UINTN             *Next,
  IN     CONST CHAR8       *Language  OPTIONAL,
  OUT    CONST CHAR16      **Detail,
  OUT    BOOT_ENTRY_DRIVE  *Drive
  )
{
  CONST CHAR16  *Name;

  while (mUBootTakesDrive && (*Next < mUBootSystemCount)) {
    *Drive = mUBootSystems[*Next].Drive;
    Name   = (*Next != mUBootStarts) ? PlatformUBootSystemName (*Next, Language, Detail) : NULL;
    (*Next)++;
    if (Name != NULL) {
      return Name;
    }
  }

  return NULL;
}

/**
  "Armbian (U-Boot)" is listed only while it has something to boot: a U-Boot
  the platform's application can start (ProbeUBoot) and a system for it on a
  connected disk.  Checked once per boot, after the disks are connected and
  before the boot manager reads the options; a card put in later shows the
  option on the next boot.

  Normally the option is not active, so the boot order never picks it, and
  it is added at the end of BootOrder and kept off its front.  When "Default
  System" is Armbian (U-Boot) (DefaultBoot.c), it is made active and put
  first instead, so the boot order starts it after the countdown, while
  BootNext and the boot menu still go first.  Not while an OS installation
  may run (PlatformOsSetupPending), whose restarts must reach that OS.  With
  no Windows on any disk it is active too, but behind the other disks
  (PlatformDemoteBootOptions): when nothing else starts, the only system there
  is does.  Not while the remembered default is a Windows whose drive did not
  come up this time: that is not a board with only Armbian.  The variables are
  only written when something changes.
**/
VOID
PlatformSyncArmbianOnceOption (
  VOID
  )
{
  EFI_STATUS                    Status;
  EFI_BOOT_MANAGER_LOAD_OPTION  *BootOptions;
  UINTN                         BootOptionCount;
  UINTN                         Index;
  BOOLEAN                       Listed;
  BOOLEAN                       Default;
  BOOLEAN                       OnlyOne;
  BOOLEAN                       Active;
  UINT8                         Kind;
  UINT32                        Seen;
  EFI_STATUS                    WriteStatus;
  CHAR16                        Description[96];

  if (gSystemPicker->ArmbianFile == NULL) {
    return;
  }

  StrCpyS (Description, ARRAY_SIZE (Description), L"Armbian (U-Boot)");
  Status = PlatformProbeArmbianOnce (Description, ARRAY_SIZE (Description));
  if (!EFI_ERROR (Status)) {
    PlatformFindUBootSystem ();
  }

  Default = PlatformStartsArmbian () && !PlatformOsSetupPending ();
  OnlyOne = !Default && (PlatformWindowsFound (&Kind, &Seen, 1) == 0) && !PlatformDefaultWindowsIsAway () && !PlatformOsSetupPending ();

  mArmbianLast = (BOOLEAN)(OnlyOne && !EFI_ERROR (Status));

  Listed      = FALSE;
  BootOptions = EfiBootManagerGetLoadOptions (&BootOptionCount, LoadOptionTypeBoot);
  for (Index = 0; Index < BootOptionCount; Index++) {
    if (IsFvFileOption (&BootOptions[Index], gSystemPicker->ArmbianFile)) {
      Listed = TRUE;
      break;
    }
  }

  EfiBootManagerFreeLoadOptions (BootOptions, BootOptionCount);

  if (!EFI_ERROR (Status) && !Listed) {
    PlatformAddArmbianOption (Description);
  }

  BootOptions = EfiBootManagerGetLoadOptions (&BootOptionCount, LoadOptionTypeBoot);
  for (Index = 0; Index < BootOptionCount; Index++) {
    if (!IsFvFileOption (&BootOptions[Index], gSystemPicker->ArmbianFile)) {
      continue;
    }

    if (EFI_ERROR (Status)) {
      //
      // Also takes it out of BootOrder.
      //
      EfiBootManagerDeleteLoadOptionVariable (BootOptions[Index].OptionNumber, LoadOptionTypeBoot);
      DEBUG ((DEBUG_INFO, "%a: Boot%04x removed: %r\n", __func__, (UINT32)BootOptions[Index].OptionNumber, Status));
      continue;
    }

    if (StrCmp (BootOptions[Index].Description, Description) != 0) {
      FreePool (BootOptions[Index].Description);
      BootOptions[Index].Description = AllocateCopyPool (StrSize (Description), Description);
      if (BootOptions[Index].Description != NULL) {
        WriteStatus = EfiBootManagerLoadOptionToVariable (&BootOptions[Index]);
        DEBUG ((DEBUG_INFO, "%a: Boot%04x renamed \"%s\": %r\n", __func__, (UINT32)BootOptions[Index].OptionNumber, Description, WriteStatus));
      }
    }

    Active = (BOOLEAN)((BootOptions[Index].Attributes & LOAD_OPTION_ACTIVE) != 0);
    if (Active != (Default || OnlyOne)) {
      BootOptions[Index].Attributes ^= LOAD_OPTION_ACTIVE;
      WriteStatus                    = EfiBootManagerLoadOptionToVariable (&BootOptions[Index]);
      DEBUG ((
        DEBUG_INFO,
        "%a: Boot%04x made %a: %r\n",
        __func__,
        (UINT32)BootOptions[Index].OptionNumber,
        Default ? "active (the default)" : OnlyOne ? "active (the only system)" : "inactive",
        WriteStatus
        ));
    }

    if (Default) {
      PlatformMoveBootOptionToFront (BootOptions[Index].OptionNumber);
    } else {
      PlatformKeepOptionOffFront (BootOptions[Index].OptionNumber);
    }
  }

  EfiBootManagerFreeLoadOptions (BootOptions, BootOptionCount);

  DEBUG ((
    DEBUG_INFO,
    "%a: %a (%r)%a%a\n",
    __func__,
    EFI_ERROR (Status) ? "not listed" : "listed",
    Status,
    (Status == EFI_NO_MEDIA) ? ", and no system for it on any disk" : "",
    (!EFI_ERROR (Status) && Default) ? ", the default" : ""
    ));
}

/**
  Tell whether a boot option boots from the network.

  @param[in] DevicePath  The boot option's device path.

  @retval TRUE   The path has a MAC address node (PXE, HTTP boot).
  @retval FALSE  Anything else.
**/
STATIC
BOOLEAN
PlatformIsNetworkBootOption (
  IN EFI_DEVICE_PATH_PROTOCOL  *DevicePath
  )
{
  EFI_DEVICE_PATH_PROTOCOL  *Node;

  for (Node = DevicePath; (Node != NULL) && !IsDevicePathEnd (Node); Node = NextDevicePathNode (Node)) {
    if (  (DevicePathType (Node) == MESSAGING_DEVICE_PATH)
       && (DevicePathSubType (Node) == MSG_MAC_ADDR_DP))
    {
      return TRUE;
    }
  }

  return FALSE;
}

/**
  How far back in BootOrder an option belongs: 0 where it is, 1 behind those
  ("Armbian (U-Boot)" as the only system), 2 last (the network).
**/
STATIC
UINTN
PlatformBootOptionRank (
  IN CONST EFI_BOOT_MANAGER_LOAD_OPTION  *Option
  )
{
  if (PlatformIsNetworkBootOption (Option->FilePath)) {
    return 2;
  }

  return (mArmbianLast && PlatformIsArmbianOnceOption (Option)) ? 1 : 0;
}

/**
  Move network boot options behind every other boot option in BootOrder, and
  "Armbian (U-Boot)" as the only system behind the other disks, keeping the
  relative order inside each group.

  EfiBootManagerRefreshAllBootOption() appends whatever it finds new to the end
  of BootOrder.  The PXE option exists from the first boot, so a disk that shows
  up later lands behind it: a USB stick plugged in afterwards, or the firmware's
  own disk, whose description gains " [Fw]" on some boards once it is known and
  which is therefore deleted and added again as a "new" option.  On a network
  with a boot server that is not a delay, it is a board that boots the network
  image instead of the installed system.  Seen on the TaishanPi 3M on
  2026-11-13: BootOrder was eMMC Boot 1, eMMC Boot 2, PXEv4, eMMC User Data
  [Fw], and the board ended up in iPXE instead of Windows.

  Variables written by an operating system at runtime are not kept on boards
  whose store is on SD or eMMC, so the OS cannot put its own entry first
  either.  Hence a fixed rule here: network boot is tried last.  It can still
  be picked by hand from the Boot Manager.
**/
VOID
PlatformDemoteBootOptions (
  VOID
  )
{
  EFI_STATUS                    Status;
  EFI_BOOT_MANAGER_LOAD_OPTION  *BootOptions;
  UINTN                         BootOptionCount;
  UINT16                        *NewOrder;
  UINTN                         Index;
  UINTN                         Next;
  UINTN                         Rank;
  BOOLEAN                       Changed;

  BootOptions = EfiBootManagerGetLoadOptions (&BootOptionCount, LoadOptionTypeBoot);
  if ((BootOptions == NULL) || (BootOptionCount < 2)) {
    EfiBootManagerFreeLoadOptions (BootOptions, BootOptionCount);
    return;
  }

  NewOrder = AllocatePool (BootOptionCount * sizeof (UINT16));
  if (NewOrder == NULL) {
    EfiBootManagerFreeLoadOptions (BootOptions, BootOptionCount);
    return;
  }

  Next = 0;
  for (Rank = 0; Rank <= 2; Rank++) {
    for (Index = 0; Index < BootOptionCount; Index++) {
      if (PlatformBootOptionRank (&BootOptions[Index]) == Rank) {
        NewOrder[Next++] = (UINT16)BootOptions[Index].OptionNumber;
      }
    }
  }

  Changed = FALSE;
  for (Index = 0; Index < BootOptionCount; Index++) {
    if (NewOrder[Index] != (UINT16)BootOptions[Index].OptionNumber) {
      Changed = TRUE;
      break;
    }
  }

  if (Changed) {
    Status = gRT->SetVariable (
                    EFI_BOOT_ORDER_VARIABLE_NAME,
                    &gEfiGlobalVariableGuid,
                    EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS,
                    BootOptionCount * sizeof (UINT16),
                    NewOrder
                    );
    DEBUG ((
      DEBUG_INFO,
      "%a: moved the options for last behind the others in BootOrder: %r\n",
      __FUNCTION__,
      Status
      ));
  }

  FreePool (NewOrder);
  EfiBootManagerFreeLoadOptions (BootOptions, BootOptionCount);
}
