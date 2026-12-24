/** @file
 *
 *  What the boot entries point at, for a platform's boot manager: which of
 *  them are left over from a system that was replaced, whether an entry's
 *  partition is here, and whether there is a system U-Boot can start.
 *
 *  Copyright (c) 2026, Jiaxing Hu <gahing@gahingwoo.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#ifndef BOOT_ENTRY_LIB_H_
#define BOOT_ENTRY_LIB_H_

#include <Uefi.h>
#include <Protocol/DevicePath.h>

/**
  Delete the Boot#### entries whose partition is gone from an internal disk
  that is here.  Once per boot, after the disks are connected.

  An entry names its partition only (HD(2,GPT,<GUID>)), not the disk, so a
  missing partition alone says nothing: its drive may be unplugged.  An entry
  is deleted only when all of this is true:

    - its partition was seen on an eMMC chip or an NVMe drive before, and
      that disk was remembered by its serial number (the variable
      BootEntryDisks); a USB drive or an SD card never is;
    - a disk with that serial number is here now, and its partition table
      could be read (it shows at least one partition);
    - no disk that is here has the partition.

  Entries older than BootEntryDisks: the boot manager keeps the full path of
  the partitions it started in its own variable, HDDP.  When the variables
  are stored on the eMMC itself, an eMMC path in there is this very chip.

  @param[in] VariableDisk  the disk the variable store is on, or NULL when
                           that is not known or not a disk
**/
VOID
EFIAPI
BootEntryDeleteGone (
  IN EFI_HANDLE  VariableDisk  OPTIONAL
  );

/**
  Is the partition FilePath names on a disk that is here now?

  @retval TRUE   it is, or FilePath names no partition
  @retval FALSE  it is not
**/
BOOLEAN
EFIAPI
BootEntryPartitionIsHere (
  IN CONST EFI_DEVICE_PATH_PROTOCOL  *FilePath
  );

/**
  Is there a system on any connected disk that U-Boot can start: boot.scr,
  boot.scr.uimg or extlinux/extlinux.conf, in / or /boot of a file system?
  A Linux file system (ext2 to ext4, btrfs) that this firmware cannot open
  counts as one: it may hold them.
**/
BOOLEAN
EFIAPI
BootEntryUBootSystemIsHere (
  VOID
  );

//
// The drives in the order U-Boot looks at them: boot_targets of its Rockchip
// boards, "mmc1 mmc0 nvme scsi usb ...", with mmc1 the SD card and mmc0 the
// eMMC.
//
typedef enum {
  BootEntryDriveUnknown,
  BootEntryDriveSd,
  BootEntryDriveEmmc,
  BootEntryDriveNvme,
  BootEntryDriveSata,
  BootEntryDriveUsb,
  BootEntryDriveMax
} BOOT_ENTRY_DRIVE;

typedef struct {
  BOOT_ENTRY_DRIVE    Drive;
  BOOLEAN             Sure;       // U-Boot starts it when it gets there; else it may
  BOOLEAN             Armbian;    // else a Linux that does not say so
} BOOT_ENTRY_UBOOT_SYSTEM;

/**
  The drives with something BootEntryUBootSystemIsHere () counts, one entry a
  kind of drive, in U-Boot's order.

  Sure is FALSE for a Linux file system that cannot be opened and has no
  Armbian label, and for a partition U-Boot's bootflow passes over: on a disk
  with partitions marked bootable it looks at those, else at the first.
  Armbian is told by armbian-release, armbianEnv.txt, or a label of the file
  system or partition that starts with "armbi".

  @param[in]  EmmcPath  the eMMC, for a platform whose device path does not
                        say eMMC, or NULL
  @param[out] Systems   room for BootEntryDriveMax

  @return  how many
**/
UINTN
EFIAPI
BootEntryUBootSystems (
  IN  CONST EFI_DEVICE_PATH_PROTOCOL  *EmmcPath  OPTIONAL,
  OUT BOOT_ENTRY_UBOOT_SYSTEM         *Systems
  );

//
// A U-Boot that is told to look for boot.scr, in / and /boot, on partitions 1
// to Partitions of one drive before it goes by its own order (the TaishanPi
// 1M: CONFIG_SPL_ROCKCHIP_ARMBIAN_ONCE_BOOTCMD).
//
typedef struct {
  BOOT_ENTRY_DRIVE    Drive;
  UINT32              Partitions;
} BOOT_ENTRY_UBOOT_FIRST;

/**
  The kind of drive of a device path that has no node of a kind known here, or
  BootEntryDriveUnknown: for a platform whose controllers' paths do not say SD
  or eMMC.
**/
typedef
BOOT_ENTRY_DRIVE
(EFIAPI *BOOT_ENTRY_DRIVE_OF)(
  IN CONST EFI_DEVICE_PATH_PROTOCOL  *DevicePath
  );

/**
  BootEntryUBootSystems () for such a U-Boot: a system it finds that way comes
  first in Systems, and is Sure.  First NULL: U-Boot's own order.
**/
UINTN
EFIAPI
BootEntryUBootSystemsFirst (
  IN  BOOT_ENTRY_DRIVE_OF           PlatformDriveOf  OPTIONAL,
  IN  CONST BOOT_ENTRY_UBOOT_FIRST  *First           OPTIONAL,
  OUT BOOT_ENTRY_UBOOT_SYSTEM       *Systems
  );

/**
  Which of Systems does U-Boot start?

  @return  its index, or Count when that cannot be told: there is none, its
           drive is not known, or one that it may start comes before
**/
UINTN
EFIAPI
BootEntryUBootStarts (
  IN CONST BOOT_ENTRY_UBOOT_SYSTEM  *Systems,
  IN UINTN                          Count
  );

#endif // BOOT_ENTRY_LIB_H_
