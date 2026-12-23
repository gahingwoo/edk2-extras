/** @file
 *
 *  UsbDiskModeDxe: what its UEFI side shares.
 *
 *    UsbDiskModeDxe.c  the setup pages
 *    Storage.c         which disks there are and what is on them
 *    Session.c         the mode itself and its page on the screen
 *
 *  Copyright (c) 2026, Jiaxing Hu <gahing@gahingwoo.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#ifndef USB_DISK_MODE_H_
#define USB_DISK_MODE_H_

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/HiiLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PrintLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Protocol/BlockIo.h>
#include <Protocol/DiskHandover.h>
#include <Protocol/UsbDevicePort.h>

#define STORAGE_MAX        8
#define STORAGE_LINES      9            // partitions listed; the last may say "and more"
#define STORAGE_LINE_SIZE  128          // CHAR16s

typedef enum {
  StorageEmmc,
  StorageSdCard,
  StorageNvme,
  StorageUfs,
  StorageSata
} STORAGE_KIND;

typedef struct {
  EFI_HANDLE               Handle;
  EFI_BLOCK_IO_PROTOCOL    *BlockIo;
  STORAGE_KIND             Kind;
  UINT32                   Flags;        // EXTRAS_DISK_*
} STORAGE;

/**
  The disks that can be shown to a PC: whole disks inside or on the board,
  not USB ones, not partitions, not the eMMC's boot partitions.
**/
UINTN
StorageFind (
  IN  EXTRAS_DISK_HANDOVER_PROTOCOL  *Handover OPTIONAL,
  OUT STORAGE                        *List,
  IN  UINTN                          Max
  );

/**
  "eMMC", "NVMe", ...  The same in every language.
**/
CONST CHAR16 *
StorageName (
  IN STORAGE_KIND  Kind
  );

/**
  A size for people: "57.8 GiB".
**/
VOID
SizeText (
  OUT CHAR16  *Text,
  IN  UINTN   TextSize,
  IN  UINT64  Bytes
  );

/**
  A line for each partition: number, size, file system, name.

  @param  Lines  STORAGE_LINES strings of STORAGE_LINE_SIZE characters.

  @return  How many partitions there are, which can be more than fit.
**/
UINTN
StorageContents (
  IN  CONST STORAGE  *Storage,
  OUT CHAR16         (*Lines)[STORAGE_LINE_SIZE]
  );

/**
  Show Storage to the PC until the PC ejects it or the user ends it, then
  restart the board.

  @return  Only when it could not begin and nothing was changed.
**/
EFI_STATUS
SessionRun (
  IN EFI_HII_HANDLE                   Hii,
  IN EXTRAS_USB_DEVICE_PORT_PROTOCOL  *Port,
  IN EXTRAS_DISK_HANDOVER_PROTOCOL    *Handover OPTIONAL,
  IN CONST STORAGE                    *Storage,
  IN BOOLEAN                          ReadOnly
  );

/**
  The name of the port in the language of the menus.  The caller frees it.
**/
CHAR16 *
PortName (
  IN EFI_HII_HANDLE                   Hii,
  IN EXTRAS_USB_DEVICE_PORT_PROTOCOL  *Port
  );

#endif
