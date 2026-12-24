/** @file
 *
 *  See Include/Library/BootEntryLib.h.  The decisions are in BootEntryPlan.h.
 *
 *  Copyright (c) 2026, Jiaxing Hu <gahing@gahingwoo.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#include <Uefi.h>
#include <Guid/FileSystemInfo.h>
#include <Guid/GlobalVariable.h>
#include <IndustryStandard/Nvme.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/BootEntryLib.h>
#include <Library/DebugLib.h>
#include <Library/DevicePathLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PrintLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Protocol/BlockIo.h>
#include <Protocol/DiskInfo.h>
#include <Protocol/DiskIo.h>
#include <Protocol/NvmExpressPassthru.h>
#include <Protocol/PartitionInfo.h>
#include <Protocol/SimpleFileSystem.h>

#include "BootEntryPlan.h"

//
// BEP_PARTITION[], the disk of each entry's partition.
//
#define BOOT_ENTRY_DISKS_VAR  L"BootEntryDisks"

STATIC_ASSERT (sizeof (BEP_PARTITION) == 32, "BootEntryDisks is stored");
STATIC_ASSERT (sizeof (HARDDRIVE_DEVICE_PATH) == BEP_HD_SIZE, "BootEntryPlan.h: HD()");

//
// UefiBootManagerLib's cache of the full paths of partitions it started by
// their short form (BmBoot.c, mBmHardDriveBootVariableGuid).
//
STATIC EFI_GUID  mHddpGuid = {
  0xfab7e9e1, 0x39dd, 0x4f2b, { 0x84, 0x08, 0xe2, 0x0e, 0x90, 0x6c, 0xb6, 0xde }
};

/**
  The serial number of the eMMC chip (its CID) as a number, or 0.
**/
STATIC
UINT64
EmmcId (
  IN EFI_DEVICE_PATH_PROTOCOL  *DevicePath
  )
{
  EFI_HANDLE              Handle;
  EFI_DISK_INFO_PROTOCOL  *DiskInfo;
  UINT8                   Cid[16];
  UINT32                  Size;

  if (  EFI_ERROR (gBS->LocateDevicePath (&gEfiDiskInfoProtocolGuid, &DevicePath, &Handle))
     || EFI_ERROR (gBS->HandleProtocol (Handle, &gEfiDiskInfoProtocolGuid, (VOID **)&DiskInfo))
     || !CompareGuid (&DiskInfo->Interface, &gEfiDiskInfoSdMmcInterfaceGuid))
  {
    return 0;
  }

  Size = sizeof (Cid);
  if (EFI_ERROR (DiskInfo->Inquiry (DiskInfo, Cid, &Size)) || BepIsBlank (Cid, sizeof (Cid))) {
    return 0;
  }

  return BepDiskId (Cid, sizeof (Cid), MSG_EMMC_DP);
}

/**
  The model and serial number of the NVMe drive as a number, or 0.
**/
STATIC
UINT64
NvmeId (
  IN EFI_DEVICE_PATH_PROTOCOL  *DevicePath,
  IN UINT32                    NamespaceId
  )
{
  EFI_HANDLE                                Handle;
  EFI_NVM_EXPRESS_PASS_THRU_PROTOCOL        *Nvme;
  EFI_NVM_EXPRESS_PASS_THRU_COMMAND_PACKET  Packet;
  EFI_NVM_EXPRESS_COMMAND                   Command;
  EFI_NVM_EXPRESS_COMPLETION                Completion;
  NVME_ADMIN_CONTROLLER_DATA                *Data;
  UINT64                                    Id;

  if (  EFI_ERROR (gBS->LocateDevicePath (&gEfiNvmExpressPassThruProtocolGuid, &DevicePath, &Handle))
     || EFI_ERROR (gBS->HandleProtocol (Handle, &gEfiNvmExpressPassThruProtocolGuid, (VOID **)&Nvme)))
  {
    return 0;
  }

  Data = AllocateZeroPool (sizeof (*Data));
  if (Data == NULL) {
    return 0;
  }

  ZeroMem (&Packet, sizeof (Packet));
  ZeroMem (&Command, sizeof (Command));
  ZeroMem (&Completion, sizeof (Completion));
  Command.Cdw0.Opcode   = NVME_ADMIN_IDENTIFY_CMD;
  Command.Cdw10         = 1;                    // the controller
  Command.Flags         = CDW10_VALID;
  Packet.NvmeCmd        = &Command;
  Packet.NvmeCompletion = &Completion;
  Packet.TransferBuffer = Data;
  Packet.TransferLength = sizeof (*Data);
  Packet.CommandTimeout = EFI_TIMER_PERIOD_SECONDS (5);
  Packet.QueueType      = NVME_ADMIN_QUEUE;

  Id = 0;
  if (  !EFI_ERROR (Nvme->PassThru (Nvme, 0, &Packet, NULL))
     && !BepIsBlank (Data->Sn, sizeof (Data->Sn)))
  {
    Id = BepDiskId (Data->Sn, sizeof (Data->Sn), NamespaceId);
    Id = BepDiskId (Data->Mn, sizeof (Data->Mn), Id);
  }

  FreePool (Data);
  return Id;
}

/**
  The BepDiskId of the internal disk DevicePath is on, or 0: a USB drive, an
  SD card, another kind of disk, or one without a serial number.
**/
STATIC
UINT64
DiskIdOf (
  IN EFI_DEVICE_PATH_PROTOCOL  *DevicePath
  )
{
  EFI_DEVICE_PATH_PROTOCOL  *Node;

  for (Node = DevicePath; !IsDevicePathEnd (Node); Node = NextDevicePathNode (Node)) {
    if (DevicePathType (Node) != MESSAGING_DEVICE_PATH) {
      continue;
    }

    switch (DevicePathSubType (Node)) {
      case MSG_EMMC_DP:
        return EmmcId (DevicePath);
      case MSG_NVME_NAMESPACE_DP:
        return NvmeId (DevicePath, ReadUnaligned32 (&((NVME_NAMESPACE_DEVICE_PATH *)Node)->NamespaceId));
      case MSG_USB_DP:
      case MSG_USB_CLASS_DP:
      case MSG_USB_WWID_DP:
      case MSG_SD_DP:
        return 0;
      default:
        break;
    }
  }

  return 0;
}

/**
  The first partition a device path of Size bytes names.
**/
STATIC
BOOLEAN
PartitionOf (
  IN  CONST VOID     *DevicePath,
  IN  UINTN          Size,
  OUT BEP_PARTITION  *Partition
  )
{
  UINT32  Hd;

  if ((DevicePath == NULL) || (Size > MAX_UINT16)) {
    return FALSE;
  }

  Hd = BepFindHd (DevicePath, (UINT32)Size);
  if (Hd >= Size) {
    return FALSE;
  }

  BepFromHd ((CONST UINT8 *)DevicePath + Hd, Partition);
  return TRUE;
}

/**
  Every partition that is here, allocated, or NULL.  With WithDisk also the
  disk of each; that sends a command to each NVMe drive.
**/
STATIC
BEP_PARTITION *
PartitionsHere (
  IN  BOOLEAN  WithDisk,
  OUT UINT32   *Count
  )
{
  EFI_HANDLE                *Handles;
  UINTN                     HandleCount;
  UINTN                     Index;
  EFI_DEVICE_PATH_PROTOCOL  *DevicePath;
  EFI_DEVICE_PATH_PROTOCOL  *LastDisk;
  UINTN                     LastSize;
  UINT64                    LastId;
  UINTN                     Size;
  UINT32                    Hd;
  BEP_PARTITION             *List;

  *Count = 0;
  if (EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiPartitionInfoProtocolGuid, NULL, &HandleCount, &Handles))) {
    return NULL;
  }

  LastDisk = NULL;
  LastSize = 0;
  LastId   = 0;
  List     = AllocateZeroPool (HandleCount * sizeof (*List));
  for (Index = 0; (Index < HandleCount) && (List != NULL); Index++) {
    DevicePath = DevicePathFromHandle (Handles[Index]);
    Size       = GetDevicePathSize (DevicePath);
    if (!PartitionOf (DevicePath, Size, &List[*Count])) {
      continue;
    }

    if (WithDisk) {
      Hd = BepFindHd ((CONST UINT8 *)DevicePath, (UINT32)Size);
      if ((LastDisk == NULL) || (LastSize != Hd) || (CompareMem (LastDisk, DevicePath, Hd) != 0)) {
        LastDisk = DevicePath;
        LastSize = Hd;
        LastId   = DiskIdOf (DevicePath);
      }

      List[*Count].Disk = LastId;
    }

    (*Count)++;
  }

  FreePool (Handles);
  return List;
}

/**
  The disk of Partition from UefiBootManagerLib's HDDP: Id when a path in it
  names the partition on the eMMC at DiskPath, else 0.
**/
STATIC
UINT64
DiskFromCache (
  IN CONST UINT8               *Cache,
  IN UINTN                     CacheSize,
  IN CONST BEP_PARTITION       *Partition,
  IN EFI_DEVICE_PATH_PROTOCOL  *DiskPath,
  IN UINT64                    Id
  )
{
  UINTN          DiskSize;
  UINTN          At;
  UINTN          Node;
  UINTN          Length;
  UINT32         Hd;
  BEP_PARTITION  Cached;

  DiskSize = GetDevicePathSize (DiskPath) - END_DEVICE_PATH_LENGTH;

  //
  // Several paths, each ended by an end node of its own.
  //
  for (At = 0; At < CacheSize; At = Node) {
    Hd = BepFindHd (Cache + At, (UINT32)(CacheSize - At));
    if (  (Hd < CacheSize - At)
       && (Hd == DiskSize)
       && (CompareMem (Cache + At, DiskPath, DiskSize) == 0))
    {
      BepFromHd (Cache + At + Hd, &Cached);
      if (BepSame (&Cached, Partition)) {
        return Id;
      }
    }

    for (Node = At; CacheSize - Node >= END_DEVICE_PATH_LENGTH; ) {
      Length = Cache[Node + 2] | ((UINTN)Cache[Node + 3] << 8);
      if ((Length < END_DEVICE_PATH_LENGTH) || (Length > CacheSize - Node)) {
        return 0;
      }

      Node += Length;
      if (Cache[Node - Length] == END_DEVICE_PATH_TYPE) {
        break;
      }
    }

    if (CacheSize - Node < END_DEVICE_PATH_LENGTH) {
      break;
    }
  }

  return 0;
}

/**
  The partition Boot#### Number starts from, and its name for the log.
  FALSE when there is no such entry or it names no partition.
**/
STATIC
BOOLEAN
EntryPartition (
  IN  UINT16         Number,
  OUT BEP_PARTITION  *Partition,
  OUT CHAR16         *Name,
  IN  UINTN          NameCount
  )
{
  CHAR16   Variable[sizeof ("Boot0000")];
  UINT8    *Data;
  UINTN    Size;
  UINTN    At;
  UINTN    PathSize;
  UINTN    Out;
  CHAR16   Char;
  BOOLEAN  Found;

  UnicodeSPrint (Variable, sizeof (Variable), L"Boot%04x", (UINT32)Number);
  if (EFI_ERROR (GetEfiGlobalVariable2 (Variable, (VOID **)&Data, &Size)) || (Data == NULL)) {
    return FALSE;
  }

  //
  // EFI_LOAD_OPTION: Attributes, FilePathListLength, Description, FilePathList
  //
  Found = FALSE;
  At    = sizeof (UINT32) + sizeof (UINT16);
  Out   = 0;
  Char  = L'\0';
  if (Size > At) {
    PathSize = ReadUnaligned16 ((UINT16 *)(Data + sizeof (UINT32)));
    while (Size - At >= sizeof (CHAR16)) {
      Char = ReadUnaligned16 ((UINT16 *)(Data + At));
      At  += sizeof (CHAR16);
      if (Char == L'\0') {
        Found = TRUE;
        break;
      }

      if (Out + 1 < NameCount) {
        Name[Out++] = Char;
      }
    }

    Found = (BOOLEAN)(Found && (PathSize <= Size - At) && PartitionOf (Data + At, PathSize, Partition));
  }

  Name[Out] = L'\0';
  FreePool (Data);
  return Found;
}

VOID
EFIAPI
BootEntryDeleteGone (
  IN EFI_HANDLE  VariableDisk  OPTIONAL
  )
{
  EFI_STATUS                Status;
  UINT16                    *Order;
  UINTN                     OrderSize;
  UINTN                     Count;
  UINTN                     Left;
  UINTN                     Index;
  BEP_PARTITION             *Here;
  UINT32                    HereCount;
  BEP_PARTITION             Old[BEP_MAX_REMEMBERED];
  UINT32                    OldCount;
  BEP_PARTITION             New[BEP_MAX_REMEMBERED];
  UINT32                    NewCount;
  VOID                      *Stored;
  UINTN                     StoredSize;
  UINT8                     *Cache;
  UINTN                     CacheSize;
  EFI_DEVICE_PATH_PROTOCOL  *DiskPath;
  UINT64                    CacheDisk;
  BEP_PARTITION             Partition;
  UINT32                    At;
  CHAR16                    Name[48];
  UINT16                    *Gone;
  UINTN                     GoneCount;
  CHAR16                    Variable[sizeof ("Boot0000")];

  GetEfiGlobalVariable2 (EFI_BOOT_ORDER_VARIABLE_NAME, (VOID **)&Order, &OrderSize);
  if (Order == NULL) {
    return;
  }

  Count = OrderSize / sizeof (UINT16);
  Gone  = AllocatePool ((Count + 1) * sizeof (UINT16));
  Here  = PartitionsHere (TRUE, &HereCount);
  if ((Here == NULL) || (Gone == NULL)) {
    goto Done;                                    // no disk is here: nothing can be said
  }

  ZeroMem (Old, sizeof (Old));
  OldCount = 0;
  if (!EFI_ERROR (GetVariable2 (BOOT_ENTRY_DISKS_VAR, &gExtrasPkgTokenSpaceGuid, &Stored, &StoredSize)) && (Stored != NULL)) {
    if (((StoredSize % sizeof (Old[0])) == 0) && (StoredSize <= sizeof (Old))) {
      OldCount = (UINT32)(StoredSize / sizeof (Old[0]));
      CopyMem (Old, Stored, StoredSize);
    }

    FreePool (Stored);
  }

  //
  // HDDP says something only while it is on the eMMC it tells about.
  //
  Cache     = NULL;
  CacheSize = 0;
  CacheDisk = 0;
  DiskPath  = (VariableDisk != NULL) ? DevicePathFromHandle (VariableDisk) : NULL;
  if (DiskPath != NULL) {
    CacheDisk = DiskIdOf (DiskPath);
    if (CacheDisk != 0) {
      GetVariable2 (L"HDDP", &mHddpGuid, (VOID **)&Cache, &CacheSize);
    }
  }

  //
  // What is remembered is made again from the entries there are, so that a
  // partition no entry names any more is forgotten.
  //
  ZeroMem (New, sizeof (New));
  NewCount  = 0;
  GoneCount = 0;
  Left      = 0;
  for (Index = 0; Index < Count; Index++) {
    if (!EntryPartition (Order[Index], &Partition, Name, ARRAY_SIZE (Name))) {
      Order[Left++] = Order[Index];
      continue;
    }

    At = BepFind (Here, HereCount, &Partition);
    if (At < HereCount) {
      Partition.Disk = Here[At].Disk;
    } else {
      At = BepFind (Old, OldCount, &Partition);
      if (At < OldCount) {
        Partition.Disk = Old[At].Disk;
      } else if (Cache != NULL) {
        Partition.Disk = DiskFromCache (Cache, CacheSize, &Partition, DiskPath, CacheDisk);
      }

      if (BepIsGone (&Partition, Here, HereCount)) {
        Gone[GoneCount++] = Order[Index];
        DEBUG ((
          DEBUG_INFO,
          "%a: Boot%04x \"%s\" is deleted: its partition %u (%g) is gone from a disk that is here\n",
          __func__,
          (UINT32)Order[Index],
          Name,
          Partition.Number,
          (EFI_GUID *)Partition.Signature
          ));
        continue;
      }

      DEBUG ((
        DEBUG_INFO,
        "%a: Boot%04x \"%s\" stays: its partition %u (%g) is not here, %a\n",
        __func__,
        (UINT32)Order[Index],
        Name,
        Partition.Number,
        (EFI_GUID *)Partition.Signature,
        (Partition.Disk == 0) ? "and its disk is not known" : "nor is its disk"
        ));
    }

    Order[Left++] = Order[Index];
    BepRemember (New, &NewCount, &Partition);
  }

  if (Cache != NULL) {
    FreePool (Cache);
  }

  if (GoneCount != 0) {
    //
    // The order first: power lost in between leaves an entry that nothing
    // lists, not a place in the order for an entry that is not there.
    //
    Status = gRT->SetVariable (
                    EFI_BOOT_ORDER_VARIABLE_NAME,
                    &gEfiGlobalVariableGuid,
                    EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS | EFI_VARIABLE_NON_VOLATILE,
                    Left * sizeof (UINT16),
                    Order
                    );
    for (Index = 0; (Index < GoneCount) && !EFI_ERROR (Status); Index++) {
      UnicodeSPrint (Variable, sizeof (Variable), L"Boot%04x", (UINT32)Gone[Index]);
      gRT->SetVariable (Variable, &gEfiGlobalVariableGuid, 0, 0, NULL);
    }
  }

  if ((NewCount != OldCount) || (CompareMem (New, Old, NewCount * sizeof (New[0])) != 0)) {
    Status = gRT->SetVariable (
                    BOOT_ENTRY_DISKS_VAR,
                    &gExtrasPkgTokenSpaceGuid,
                    EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_NON_VOLATILE,
                    NewCount * sizeof (New[0]),
                    New
                    );
    DEBUG ((DEBUG_INFO, "%a: the disk of %u partition(s) remembered: %r\n", __func__, NewCount, Status));
  }

Done:
  if (Here != NULL) {
    FreePool (Here);
  }

  if (Gone != NULL) {
    FreePool (Gone);
  }

  FreePool (Order);
}

BOOLEAN
EFIAPI
BootEntryPartitionIsHere (
  IN CONST EFI_DEVICE_PATH_PROTOCOL  *FilePath
  )
{
  BEP_PARTITION  Partition;
  BEP_PARTITION  *Here;
  UINT32         HereCount;
  BOOLEAN        Found;

  if (!PartitionOf (FilePath, GetDevicePathSize (FilePath), &Partition)) {
    return TRUE;
  }

  Here  = PartitionsHere (FALSE, &HereCount);
  Found = (BOOLEAN)((Here != NULL) && (BepFind (Here, HereCount, &Partition) < HereCount));
  if (Here != NULL) {
    FreePool (Here);
  }

  return Found;
}

/**
  Does Volume have a file U-Boot's script and extlinux boot methods look for?
  *Script: it is boot.scr.
**/
STATIC
BOOLEAN
VolumeStartsWithUBoot (
  IN  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Volume,
  OUT BOOLEAN                          *Script  OPTIONAL
  )
{
  STATIC CONST CHAR16  *Files[] = {
    L"\\boot\\boot.scr",             // these two are *Script
    L"\\boot.scr",
    L"\\boot\\extlinux\\extlinux.conf",
    L"\\extlinux\\extlinux.conf",
    L"\\boot\\boot.scr.uimg",
    L"\\boot.scr.uimg"
  };

  EFI_FILE_PROTOCOL  *Root;
  EFI_FILE_PROTOCOL  *File;
  UINTN              Index;
  BOOLEAN            Found;

  if (EFI_ERROR (Volume->OpenVolume (Volume, &Root))) {
    return FALSE;
  }

  Found = FALSE;
  for (Index = 0; (Index < ARRAY_SIZE (Files)) && !Found; Index++) {
    if (!EFI_ERROR (Root->Open (Root, &File, (CHAR16 *)Files[Index], EFI_FILE_MODE_READ, 0))) {
      File->Close (File);
      Found = TRUE;
      if (Script != NULL) {
        *Script = (BOOLEAN)(Index < 2);
      }
    }
  }

  Root->Close (Root);
  return Found;
}

/**
  Is there a Linux file system on Handle that no driver opened?
**/
STATIC
BOOLEAN
IsUnreadLinuxFs (
  IN EFI_HANDLE             Handle,
  IN EFI_BLOCK_IO_PROTOCOL  *BlockIo
  )
{
  EFI_DISK_IO_PROTOCOL  *DiskIo;
  UINT8                 At1K[64];
  UINT8                 AtBtrfs[8];

  if (EFI_ERROR (gBS->HandleProtocol (Handle, &gEfiDiskIoProtocolGuid, (VOID **)&DiskIo))) {
    return FALSE;
  }

  if (EFI_ERROR (DiskIo->ReadDisk (DiskIo, BlockIo->Media->MediaId, SIZE_1KB, sizeof (At1K), At1K))) {
    return FALSE;
  }

  if (EFI_ERROR (DiskIo->ReadDisk (DiskIo, BlockIo->Media->MediaId, SIZE_64KB + 64, sizeof (AtBtrfs), AtBtrfs))) {
    ZeroMem (AtBtrfs, sizeof (AtBtrfs));          // smaller than that
  }

  return (BOOLEAN)(BepIsLinuxFs (At1K, AtBtrfs) != 0);
}

BOOLEAN
EFIAPI
BootEntryUBootSystemIsHere (
  VOID
  )
{
  EFI_HANDLE                       *Handles;
  UINTN                            Count;
  UINTN                            Index;
  EFI_BLOCK_IO_PROTOCOL            *BlockIo;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Volume;
  CHAR16                           *Text;
  BOOLEAN                          Opened;
  BOOLEAN                          Found;

  if (EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &Count, &Handles))) {
    return FALSE;
  }

  Found = FALSE;
  for (Index = 0; (Index < Count) && !Found; Index++) {
    if (  EFI_ERROR (gBS->HandleProtocol (Handles[Index], &gEfiBlockIoProtocolGuid, (VOID **)&BlockIo))
       || !BlockIo->Media->MediaPresent)
    {
      continue;
    }

    Opened = (BOOLEAN)!EFI_ERROR (gBS->HandleProtocol (Handles[Index], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Volume));
    Found  = Opened ? VolumeStartsWithUBoot (Volume, NULL) : IsUnreadLinuxFs (Handles[Index], BlockIo);
    if (Found) {
      Text = ConvertDevicePathToText (DevicePathFromHandle (Handles[Index]), FALSE, FALSE);
      DEBUG ((
        DEBUG_INFO,
        "%a: %a on %s\n",
        __func__,
        Opened ? "a system for U-Boot" : "a Linux file system that cannot be read here",
        (Text != NULL) ? Text : L"?"
        ));
      if (Text != NULL) {
        FreePool (Text);
      }
    }
  }

  FreePool (Handles);
  return Found;
}

/**
  Does the file system, or the partition it is in, say that it is Armbian's?
**/
STATIC
BOOLEAN
VolumeIsArmbian (
  IN EFI_HANDLE                       Handle,
  IN EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Volume  OPTIONAL,
  IN EFI_PARTITION_INFO_PROTOCOL      *Partition  OPTIONAL
  )
{
  STATIC CONST CHAR16  *Files[] = {
    L"\\boot\\armbianEnv.txt",
    L"\\armbianEnv.txt",
    L"\\etc\\armbian-release"
  };

  EFI_FILE_PROTOCOL      *Root;
  EFI_FILE_PROTOCOL      *File;
  EFI_BLOCK_IO_PROTOCOL  *BlockIo;
  EFI_DISK_IO_PROTOCOL   *DiskIo;
  UINT8                  Label[16];
  UINT8                  Info[SIZE_OF_EFI_FILE_SYSTEM_INFO + 64 * sizeof (CHAR16)];
  UINTN                  Size;
  UINTN                  Index;
  BOOLEAN                Found;

  if (  (Partition != NULL) && (Partition->Type == PARTITION_TYPE_GPT)
     && BepIsArmbianLabel ((CONST UINT8 *)Partition->Info.Gpt.PartitionName, sizeof (Partition->Info.Gpt.PartitionName), 2))
  {
    return TRUE;
  }

  if (Volume == NULL) {
    //
    // The label in the superblock: ext2 to ext4 at 1 KiB + 120, btrfs at
    // 64 KiB + 299.
    //
    if (  EFI_ERROR (gBS->HandleProtocol (Handle, &gEfiBlockIoProtocolGuid, (VOID **)&BlockIo))
       || EFI_ERROR (gBS->HandleProtocol (Handle, &gEfiDiskIoProtocolGuid, (VOID **)&DiskIo)))
    {
      return FALSE;
    }

    if (  !EFI_ERROR (DiskIo->ReadDisk (DiskIo, BlockIo->Media->MediaId, SIZE_1KB + 120, sizeof (Label), Label))
       && BepIsArmbianLabel (Label, sizeof (Label), 1))
    {
      return TRUE;
    }

    return (BOOLEAN)(  !EFI_ERROR (DiskIo->ReadDisk (DiskIo, BlockIo->Media->MediaId, SIZE_64KB + 299, sizeof (Label), Label))
                    && BepIsArmbianLabel (Label, sizeof (Label), 1));
  }

  if (EFI_ERROR (Volume->OpenVolume (Volume, &Root))) {
    return FALSE;
  }

  Found = FALSE;
  for (Index = 0; (Index < ARRAY_SIZE (Files)) && !Found; Index++) {
    if (!EFI_ERROR (Root->Open (Root, &File, (CHAR16 *)Files[Index], EFI_FILE_MODE_READ, 0))) {
      File->Close (File);
      Found = TRUE;
    }
  }

  Size = sizeof (Info);
  if (  !Found
     && !EFI_ERROR (Root->GetInfo (Root, &gEfiFileSystemInfoGuid, &Size, Info))
     && (Size > SIZE_OF_EFI_FILE_SYSTEM_INFO))
  {
    Found = (BOOLEAN)(BepIsArmbianLabel (Info + SIZE_OF_EFI_FILE_SYSTEM_INFO, (UINT32)(Size - SIZE_OF_EFI_FILE_SYSTEM_INFO), 2) != 0);
  }

  Root->Close (Root);
  return Found;
}

/**
  The kind of drive DevicePath is on.
**/
STATIC
BOOT_ENTRY_DRIVE
DriveOf (
  IN CONST EFI_DEVICE_PATH_PROTOCOL  *DevicePath,
  IN CONST EFI_DEVICE_PATH_PROTOCOL  *EmmcPath        OPTIONAL,
  IN BOOT_ENTRY_DRIVE_OF             PlatformDriveOf  OPTIONAL
  )
{
  CONST EFI_DEVICE_PATH_PROTOCOL  *Node;
  UINTN                           Size;

  if (EmmcPath != NULL) {
    Size = GetDevicePathSize (EmmcPath) - END_DEVICE_PATH_LENGTH;
    if ((GetDevicePathSize (DevicePath) > Size) && (CompareMem (DevicePath, EmmcPath, Size) == 0)) {
      return BootEntryDriveEmmc;
    }
  }

  for (Node = DevicePath; !IsDevicePathEnd (Node); Node = NextDevicePathNode (Node)) {
    if (DevicePathType (Node) != MESSAGING_DEVICE_PATH) {
      continue;
    }

    switch (DevicePathSubType (Node)) {
      case MSG_SD_DP:
        return BootEntryDriveSd;
      case MSG_EMMC_DP:
        return BootEntryDriveEmmc;
      case MSG_NVME_NAMESPACE_DP:
        return BootEntryDriveNvme;
      case MSG_SATA_DP:
        return BootEntryDriveSata;
      case MSG_USB_DP:
      case MSG_USB_CLASS_DP:
      case MSG_USB_WWID_DP:
        return BootEntryDriveUsb;
      default:
        break;
    }
  }

  return (PlatformDriveOf != NULL) ? PlatformDriveOf (DevicePath) : BootEntryDriveUnknown;
}

/**
  Is Partition marked as bootable (GPT: the legacy BIOS attribute)?
**/
STATIC
BOOLEAN
PartitionIsBootable (
  IN CONST EFI_PARTITION_INFO_PROTOCOL  *Partition
  )
{
  if (Partition->Type == PARTITION_TYPE_GPT) {
    return (BOOLEAN)((Partition->Info.Gpt.Attributes & BIT2) != 0);
  }

  return (BOOLEAN)((Partition->Type == PARTITION_TYPE_MBR) && (Partition->Info.Mbr.BootIndicator == 0x80));
}

/**
  Does "bootflow scan" of U-Boot look at the partition DevicePath names?
**/
STATIC
BOOLEAN
UBootLooksAt (
  IN EFI_DEVICE_PATH_PROTOCOL           *DevicePath,
  IN CONST EFI_PARTITION_INFO_PROTOCOL  *Partition,
  IN CONST EFI_HANDLE                   *Partitions,
  IN UINTN                              PartitionCount
  )
{
  EFI_DEVICE_PATH_PROTOCOL     *Other;
  EFI_PARTITION_INFO_PROTOCOL  *Info;
  BEP_PARTITION                This;
  UINT32                       Hd;
  UINTN                        Size;
  UINTN                        Index;

  Size = GetDevicePathSize (DevicePath);
  if ((Partition == NULL) || !PartitionOf (DevicePath, Size, &This)) {
    return (BOOLEAN)(BepUBootLooksAt (0, 0, 0) != 0);
  }

  Hd = BepFindHd ((CONST UINT8 *)DevicePath, (UINT32)Size);
  for (Index = 0; Index < PartitionCount; Index++) {
    Other = DevicePathFromHandle (Partitions[Index]);
    if (  (Other != NULL)
       && (GetDevicePathSize (Other) > Hd)
       && (CompareMem (Other, DevicePath, Hd) == 0)
       && !EFI_ERROR (gBS->HandleProtocol (Partitions[Index], &gEfiPartitionInfoProtocolGuid, (VOID **)&Info))
       && PartitionIsBootable (Info))
    {
      break;
    }
  }

  return (BOOLEAN)(BepUBootLooksAt (Index < PartitionCount, PartitionIsBootable (Partition), This.Number) != 0);
}

/**
  BootEntryUBootSystems and BootEntryUBootSystemsFirst.
**/
STATIC
UINTN
UBootSystems (
  IN  CONST EFI_DEVICE_PATH_PROTOCOL  *EmmcPath        OPTIONAL,
  IN  BOOT_ENTRY_DRIVE_OF             PlatformDriveOf  OPTIONAL,
  IN  CONST BOOT_ENTRY_UBOOT_FIRST    *First           OPTIONAL,
  OUT BOOT_ENTRY_UBOOT_SYSTEM         *Systems
  )
{
  STATIC CONST CHAR8  *Names[BootEntryDriveMax] = { "unknown drive", "SD card", "eMMC", "NVMe", "SATA", "USB" };

  EFI_HANDLE                       *Handles;
  UINTN                            Count;
  EFI_HANDLE                       *Partitions;
  UINTN                            PartitionCount;
  UINTN                            Index;
  UINTN                            Found;
  EFI_BLOCK_IO_PROTOCOL            *BlockIo;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Volume;
  EFI_PARTITION_INFO_PROTOCOL      *Partition;
  EFI_DEVICE_PATH_PROTOCOL         *DevicePath;
  BOOT_ENTRY_UBOOT_SYSTEM          *System;
  BOOLEAN                          Here[BootEntryDriveMax];
  BOOLEAN                          Opened;
  BOOLEAN                          Armbian;
  BOOLEAN                          Sure;
  BOOT_ENTRY_UBOOT_SYSTEM          Each[BootEntryDriveMax];
  BOOT_ENTRY_DRIVE                 Drive;
  BEP_PARTITION                    This;
  BOOLEAN                          Script;
  int                              Now;
  int                              Best;          // BEP_FIRST_*, of First->Drive
  UINTN                            Place;

  if (EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &Count, &Handles))) {
    return 0;
  }

  if (EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiPartitionInfoProtocolGuid, NULL, &PartitionCount, &Partitions))) {
    Partitions     = NULL;
    PartitionCount = 0;
  }

  ZeroMem (Here, sizeof (Here));
  ZeroMem (Each, sizeof (Each));
  Best = BEP_FIRST_NO;
  for (Index = 0; Index < Count; Index++) {
    DevicePath = DevicePathFromHandle (Handles[Index]);
    if (  (DevicePath == NULL)
       || EFI_ERROR (gBS->HandleProtocol (Handles[Index], &gEfiBlockIoProtocolGuid, (VOID **)&BlockIo))
       || !BlockIo->Media->MediaPresent)
    {
      continue;
    }

    Volume = NULL;
    Opened = (BOOLEAN)!EFI_ERROR (gBS->HandleProtocol (Handles[Index], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Volume));
    Script = FALSE;
    if (!(Opened ? VolumeStartsWithUBoot (Volume, &Script) : IsUnreadLinuxFs (Handles[Index], BlockIo))) {
      continue;
    }

    if (EFI_ERROR (gBS->HandleProtocol (Handles[Index], &gEfiPartitionInfoProtocolGuid, (VOID **)&Partition))) {
      Partition = NULL;
    }

    Armbian = VolumeIsArmbian (Handles[Index], Opened ? Volume : NULL, Partition);
    Sure    = (BOOLEAN)((Opened || Armbian) && UBootLooksAt (DevicePath, Partition, Partitions, PartitionCount));
    Drive   = DriveOf (DevicePath, EmmcPath, PlatformDriveOf);
    System  = &Each[Drive];
    if (  (First != NULL) && (Drive == First->Drive)
       && PartitionOf (DevicePath, GetDevicePathSize (DevicePath), &This))
    {
      Now = BepUBootFirst (This.Number, First->Partitions, Script, !Opened, Armbian);
      if (Now > Best) {
        Best                = Now;
        Here[Drive]         = TRUE;
        System->Sure        = (BOOLEAN)(Now == BEP_FIRST_YES);
        System->Armbian     = Armbian;
        continue;
      }
    }

    if ((Best != BEP_FIRST_NO) && (Drive == First->Drive)) {
      continue;                           // that one is started before this
    }

    if (!Here[System - Each] || (Sure && !System->Sure)) {
      Here[System - Each] = TRUE;
      System->Sure        = Sure;
      System->Armbian     = Armbian;
    } else if (Sure == System->Sure) {
      System->Armbian = (BOOLEAN)(System->Armbian || Armbian);
    }
  }

  if (Partitions != NULL) {
    FreePool (Partitions);
  }

  FreePool (Handles);

  Found = 0;
  for (Place = 0; Place <= BootEntryDriveMax; Place++) {
    //
    // First->Drive before the others when something on it is found that way.
    //
    if (Place == 0) {
      if (Best == BEP_FIRST_NO) {
        continue;
      }

      Index = First->Drive;
    } else {
      Index = Place - 1;
      if ((Best != BEP_FIRST_NO) && (Index == (UINTN)First->Drive)) {
        continue;
      }
    }

    if (Here[Index]) {
      Systems[Found]       = Each[Index];
      Systems[Found].Drive = (BOOT_ENTRY_DRIVE)Index;
      DEBUG ((
        DEBUG_INFO,
        "%a: %u. %a on the %a%a\n",
        __func__,
        (UINT32)Found + 1,
        Each[Index].Armbian ? "Armbian" : "Linux",
        Names[Index],
        Each[Index].Sure ? "" : ", U-Boot may pass it over"
        ));
      Found++;
    }
  }

  return Found;
}

UINTN
EFIAPI
BootEntryUBootSystems (
  IN  CONST EFI_DEVICE_PATH_PROTOCOL  *EmmcPath  OPTIONAL,
  OUT BOOT_ENTRY_UBOOT_SYSTEM         *Systems
  )
{
  return UBootSystems (EmmcPath, NULL, NULL, Systems);
}

UINTN
EFIAPI
BootEntryUBootSystemsFirst (
  IN  BOOT_ENTRY_DRIVE_OF           PlatformDriveOf  OPTIONAL,
  IN  CONST BOOT_ENTRY_UBOOT_FIRST  *First           OPTIONAL,
  OUT BOOT_ENTRY_UBOOT_SYSTEM       *Systems
  )
{
  return UBootSystems (NULL, PlatformDriveOf, First, Systems);
}

UINTN
EFIAPI
BootEntryUBootStarts (
  IN CONST BOOT_ENTRY_UBOOT_SYSTEM  *Systems,
  IN UINTN                          Count
  )
{
  UINT8  Drive[BootEntryDriveMax];
  UINT8  Sure[BootEntryDriveMax];
  UINTN  Index;

  if (Count > BootEntryDriveMax) {
    return Count;
  }

  for (Index = 0; Index < Count; Index++) {
    Drive[Index] = (UINT8)Systems[Index].Drive;
    Sure[Index]  = Systems[Index].Sure ? 1 : 0;
  }

  return BepUBootStarts (Drive, Sure, (UINT32)Count);
}
