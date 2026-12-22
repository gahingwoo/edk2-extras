/** @file
 *
 *  UsbDiskModeDxe: which disks there are and what is on them.
 *
 *  Copyright (c) 2026, Jiaxing Hu <gahing@gahingwoo.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#include "UsbDiskMode.h"

#include <Library/DevicePathLib.h>
#include <Protocol/DevicePath.h>
#include <Protocol/PartitionInfo.h>

#define NAME_MAX  24

CONST CHAR16 *
StorageName (
  IN STORAGE_KIND  Kind
  )
{
  switch (Kind) {
    case StorageEmmc:
      return L"eMMC";
    case StorageSdCard:
      return L"SD";
    case StorageNvme:
      return L"NVMe";
    case StorageUfs:
      return L"UFS";
    default:
      return L"SATA";
  }
}

VOID
SizeText (
  OUT CHAR16  *Text,
  IN  UINTN   TextSize,
  IN  UINT64  Bytes
  )
{
  STATIC CONST CHAR16  *CONST  Units[] = { L"KiB", L"MiB", L"GiB", L"TiB" };
  UINTN                        Unit;
  UINT64                       Tenths;

  Tenths = RShiftU64 (MultU64x32 (RShiftU64 (Bytes, 9), 10), 1);   // of a KiB
  for (Unit = 0; (Unit < ARRAY_SIZE (Units) - 1) && (Tenths >= 10240); Unit++) {
    Tenths = RShiftU64 (Tenths, 10);
  }

  UnicodeSPrint (Text, TextSize, L"%lu.%lu %s", DivU64x32 (Tenths, 10), (UINT64)ModU64x32 (Tenths, 10), Units[Unit]);
}

/**
  What kind of disk a device path leads to.

  @retval FALSE  Not one to offer.
**/
STATIC
BOOLEAN
StorageKind (
  IN  EFI_DEVICE_PATH_PROTOCOL  *Path,
  IN  BOOLEAN                   Removable,
  OUT STORAGE_KIND              *Kind
  )
{
  BOOLEAN  Found;

  //
  // EmbeddedPkg's MmcDxe names a card by its controller's registers alone.
  //
  Found = FALSE;
  if (Removable && (DevicePathType (Path) == HARDWARE_DEVICE_PATH) && (DevicePathSubType (Path) == HW_MEMMAP_DP)) {
    *Kind = StorageSdCard;
    Found = TRUE;
  }

  for ( ; !IsDevicePathEnd (Path); Path = NextDevicePathNode (Path)) {
    if (DevicePathType (Path) == MESSAGING_DEVICE_PATH) {
      switch (DevicePathSubType (Path)) {
        case MSG_EMMC_DP:
          *Kind = StorageEmmc;
          Found = TRUE;
          break;
        case MSG_SD_DP:
          *Kind = StorageSdCard;
          Found = TRUE;
          break;
        case MSG_NVME_NAMESPACE_DP:
          *Kind = StorageNvme;
          Found = TRUE;
          break;
        case MSG_UFS_DP:
          *Kind = StorageUfs;
          Found = TRUE;
          break;
        case MSG_SATA_DP:
          *Kind = StorageSata;
          Found = TRUE;
          break;
        case MSG_USB_DP:
        case MSG_USB_CLASS_DP:
        case MSG_USB_WWID_DP:
          return FALSE;
        default:
          break;
      }
    } else if ((DevicePathType (Path) == HARDWARE_DEVICE_PATH) && (DevicePathSubType (Path) == HW_CONTROLLER_DP)) {
      //
      // EmmcDxe: controller 0 is the user area, the others are the boot and
      // replay protected partitions.
      //
      if (Found && (*Kind == StorageEmmc) && (((CONTROLLER_DEVICE_PATH *)Path)->ControllerNumber != 0)) {
        return FALSE;
      }
    } else if (DevicePathType (Path) == MEDIA_DEVICE_PATH) {
      return FALSE;
    }
  }

  return Found;
}

UINTN
StorageFind (
  IN  EXTRAS_DISK_HANDOVER_PROTOCOL  *Handover OPTIONAL,
  OUT STORAGE                        *List,
  IN  UINTN                          Max
  )
{
  EFI_HANDLE                *Handles;
  UINTN                     HandleCount;
  UINTN                     Index;
  UINTN                     Count;
  EFI_BLOCK_IO_PROTOCOL     *BlockIo;
  EFI_BLOCK_IO_MEDIA        *Media;
  EFI_DEVICE_PATH_PROTOCOL  *Path;
  STORAGE_KIND              Kind;

  if (EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &HandleCount, &Handles))) {
    return 0;
  }

  Count = 0;
  for (Index = 0; (Index < HandleCount) && (Count < Max); Index++) {
    Path = DevicePathFromHandle (Handles[Index]);
    if ((Path == NULL) || EFI_ERROR (gBS->HandleProtocol (Handles[Index], &gEfiBlockIoProtocolGuid, (VOID **)&BlockIo))) {
      continue;
    }

    Media = BlockIo->Media;
    if (Media->LogicalPartition || !Media->MediaPresent || (Media->LastBlock == 0) ||
        (Media->BlockSize < 512) || (Media->BlockSize > SIZE_4KB) ||
        ((Media->BlockSize & (Media->BlockSize - 1)) != 0) || !StorageKind (Path, Media->RemovableMedia, &Kind))
    {
      continue;
    }

    List[Count].Handle  = Handles[Index];
    List[Count].BlockIo = BlockIo;
    List[Count].Kind    = Kind;
    List[Count].Flags   = 0;
    if ((Handover != NULL) && EFI_ERROR (Handover->Query (Handover, Handles[Index], &List[Count].Flags))) {
      List[Count].Flags = 0;
    }

    Count++;
  }

  FreePool (Handles);
  return Count;
}

/**
  The file system on a partition, from its first blocks.
**/
STATIC
CONST CHAR16 *
FileSystemName (
  IN EFI_BLOCK_IO_PROTOCOL  *BlockIo
  )
{
  UINT8         *Data;
  UINTN         Size;
  CONST CHAR16  *Name;

  Size = SIZE_8KB;
  if (MultU64x32 (BlockIo->Media->LastBlock + 1, BlockIo->Media->BlockSize) < Size) {
    return L"-";
  }

  Data = AllocatePages (EFI_SIZE_TO_PAGES (Size));
  if (Data == NULL) {
    return L"-";
  }

  Name = L"-";
  if (!EFI_ERROR (BlockIo->ReadBlocks (BlockIo, BlockIo->Media->MediaId, 0, Size, Data))) {
    if (CompareMem (Data + 3, "NTFS    ", 8) == 0) {
      Name = L"NTFS";
    } else if (CompareMem (Data + 3, "EXFAT   ", 8) == 0) {
      Name = L"exFAT";
    } else if (CompareMem (Data + 3, "-FVE-FS-", 8) == 0) {
      Name = L"BitLocker";
    } else if ((CompareMem (Data + 54, "FAT", 3) == 0) || (CompareMem (Data + 82, "FAT32", 5) == 0)) {
      Name = L"FAT";
    } else if ((Data[1080] == 0x53) && (Data[1081] == 0xEF)) {
      Name = L"ext4";
    } else if (CompareMem (Data, "XFSB", 4) == 0) {
      Name = L"XFS";
    } else if (CompareMem (Data, "LUKS", 4) == 0) {
      Name = L"LUKS";
    } else if (CompareMem (Data + 1024, "\x10\x20\xF5\xF2", 4) == 0) {
      Name = L"F2FS";
    }
  }

  FreePages (Data, EFI_SIZE_TO_PAGES (Size));
  return Name;
}

/**
  The GPT partition name.  Only what the console's own font has.
**/
STATIC
VOID
PartitionName (
  IN  EFI_HANDLE  Handle,
  OUT CHAR16      *Name
  )
{
  EFI_PARTITION_INFO_PROTOCOL  *Info;
  EFI_PARTITION_ENTRY          Entry;
  UINTN                        Index;
  CHAR16                       Char;

  Name[0] = L'\0';
  if (EFI_ERROR (gBS->HandleProtocol (Handle, &gEfiPartitionInfoProtocolGuid, (VOID **)&Info)) ||
      (Info->Type != PARTITION_TYPE_GPT))
  {
    return;
  }

  CopyMem (&Entry, &Info->Info.Gpt, sizeof (Entry));
  for (Index = 0; (Index < NAME_MAX) && (Index < ARRAY_SIZE (Entry.PartitionName)); Index++) {
    Char = Entry.PartitionName[Index];
    if (Char == L'\0') {
      break;
    }

    Name[Index] = ((Char >= L' ') && (Char < 0x7F)) ? Char : L'?';
  }

  Name[Index] = L'\0';
}

UINTN
StorageContents (
  IN  CONST STORAGE  *Storage,
  OUT CHAR16         (*Lines)[STORAGE_LINE_SIZE]
  )
{
  EFI_HANDLE                *Handles;
  UINTN                     HandleCount;
  UINTN                     Index;
  UINTN                     Count;
  UINTN                     DiskSize;
  EFI_DEVICE_PATH_PROTOCOL  *DiskPath;
  EFI_DEVICE_PATH_PROTOCOL  *Path;
  EFI_DEVICE_PATH_PROTOCOL  *Node;
  EFI_BLOCK_IO_PROTOCOL     *BlockIo;
  CHAR16                    Size[24];
  CHAR16                    Name[NAME_MAX + 1];

  DiskPath = DevicePathFromHandle (Storage->Handle);
  if ((DiskPath == NULL) ||
      EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &HandleCount, &Handles)))
  {
    return 0;
  }

  DiskSize = GetDevicePathSize (DiskPath) - END_DEVICE_PATH_LENGTH;
  Count    = 0;
  for (Index = 0; Index < HandleCount; Index++) {
    Path = DevicePathFromHandle (Handles[Index]);
    if ((Path == NULL) || (GetDevicePathSize (Path) <= DiskSize + END_DEVICE_PATH_LENGTH) ||
        (CompareMem (Path, DiskPath, DiskSize) != 0))
    {
      continue;
    }

    Node = (EFI_DEVICE_PATH_PROTOCOL *)((UINT8 *)Path + DiskSize);
    if ((DevicePathType (Node) != MEDIA_DEVICE_PATH) || (DevicePathSubType (Node) != MEDIA_HARDDRIVE_DP) ||
        !IsDevicePathEnd (NextDevicePathNode (Node)) ||
        EFI_ERROR (gBS->HandleProtocol (Handles[Index], &gEfiBlockIoProtocolGuid, (VOID **)&BlockIo)))
    {
      continue;
    }

    if (Count < STORAGE_LINES) {
      SizeText (Size, sizeof (Size), MultU64x32 (BlockIo->Media->LastBlock + 1, BlockIo->Media->BlockSize));
      PartitionName (Handles[Index], Name);
      UnicodeSPrint (
        Lines[Count],
        STORAGE_LINE_SIZE * sizeof (CHAR16),
        L"%3u  %-10s  %-9s  %s",
        ((HARDDRIVE_DEVICE_PATH *)Node)->PartitionNumber,
        Size,
        FileSystemName (BlockIo),
        Name
        );
    }

    Count++;
  }

  FreePool (Handles);
  return Count;
}
