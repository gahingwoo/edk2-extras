/** @file
 *
 *  Before somebody else writes to a disk the firmware uses.
 *
 *  A platform that keeps the UEFI variables on an SD card, eMMC or the like
 *  writes them back now and then, at a reset for example.  While a PC owns
 *  that disk (UsbDiskModeDxe) such a write would land in the middle of what
 *  the PC has just written.  The driver that does those writes installs this
 *  protocol, and is told to stop.  A platform whose variables are elsewhere
 *  installs it too, to say so: without it UsbDiskModeDxe offers a disk for
 *  reading only.
 *
 *  Copyright (c) 2026, Jiaxing Hu <gahing@gahingwoo.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#ifndef EXTRAS_DISK_HANDOVER_H_
#define EXTRAS_DISK_HANDOVER_H_

#define EXTRAS_DISK_HANDOVER_PROTOCOL_GUID \
  { 0x5d5aee42, 0x9f2f, 0x4ecc, { 0x89, 0xa8, 0x1b, 0x6c, 0x2e, 0x39, 0xe3, 0x3f } }

#define EXTRAS_DISK_HANDOVER_REVISION  1

#define EXTRAS_DISK_RUNNING_FIRMWARE  BIT0   // the firmware running now was loaded from it
#define EXTRAS_DISK_SETTINGS          BIT1   // the UEFI variables are saved on it
#define EXTRAS_DISK_BOOT_LOADER       BIT2   // it has a boot loader of this SoC

typedef struct _EXTRAS_DISK_HANDOVER_PROTOCOL EXTRAS_DISK_HANDOVER_PROTOCOL;

/**
  What the firmware has on a disk.

  @param  Disk   The handle with the whole disk's Block I/O protocol.
  @param  Flags  EXTRAS_DISK_*.
**/
typedef
EFI_STATUS
(EFIAPI *EXTRAS_DISK_HANDOVER_QUERY)(
  IN  EXTRAS_DISK_HANDOVER_PROTOCOL  *This,
  IN  EFI_HANDLE                     Disk,
  OUT UINT32                         *Flags
  );

/**
  Save what is not saved yet, then write nothing to the disk until the next
  reset, the reset itself included.

  @retval EFI_SUCCESS  Done, or this disk is not one the driver writes to.
  @retval other        What was pending could not be saved.  Nothing changed:
                       the driver goes on as before.
**/
typedef
EFI_STATUS
(EFIAPI *EXTRAS_DISK_HANDOVER_RELEASE)(
  IN EXTRAS_DISK_HANDOVER_PROTOCOL  *This,
  IN EFI_HANDLE                     Disk
  );

struct _EXTRAS_DISK_HANDOVER_PROTOCOL {
  UINT32                          Revision;
  EXTRAS_DISK_HANDOVER_QUERY      Query;
  EXTRAS_DISK_HANDOVER_RELEASE    Release;
};

extern EFI_GUID  gExtrasDiskHandoverProtocolGuid;

#endif
