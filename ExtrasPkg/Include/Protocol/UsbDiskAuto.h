/** @file
 *
 *  USB disk mode for an installer (docs/USB-DISK-AUTO.md): two protocols.
 *
 *  The platform installs EXTRAS_USB_DISK_PLATFORM_PROTOCOL, which says what
 *  the board is, what of its firmware's storage must not be overwritten, how
 *  to reach the request, and how to restart into the boot ROM.
 *
 *  UsbDiskModeDxe installs EXTRAS_USB_DISK_AUTO_PROTOCOL.  The platform's
 *  boot manager calls it once, after the consoles are connected and before
 *  the countdown:
 *
 *    if (!EFI_ERROR (Auto->Take (Auto))) {
 *      EfiBootManagerConnectAll ();
 *      Auto->Run (Auto);                  // does not return
 *    }
 *
 *  Copyright (c) 2026, Jiaxing Hu <gahing@gahingwoo.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#ifndef EXTRAS_USB_DISK_AUTO_H_
#define EXTRAS_USB_DISK_AUTO_H_

#define EXTRAS_USB_DISK_PLATFORM_PROTOCOL_GUID \
  { 0xd7065e3b, 0xea31, 0x403b, { 0x9f, 0x8c, 0xc7, 0x09, 0x24, 0x41, 0xfe, 0xc7 } }

#define EXTRAS_USB_DISK_AUTO_PROTOCOL_GUID \
  { 0xf7b69916, 0x52bc, 0x4f77, { 0x80, 0x6b, 0x54, 0x70, 0xd9, 0xf9, 0x7f, 0xec } }

#define EXTRAS_USB_DISK_PLATFORM_REVISION  1
#define EXTRAS_USB_DISK_AUTO_REVISION      1

//
// The place of the request on the storage the firmware starts from.
//
#define EXTRAS_USB_DISK_PLACE_OFFSET  0x7000
#define EXTRAS_USB_DISK_PLACE_SIZE    0x1000

#define EXTRAS_USB_DISK_REGIONS_MAX   4

typedef struct _EXTRAS_USB_DISK_PLATFORM_PROTOCOL EXTRAS_USB_DISK_PLATFORM_PROTOCOL;
typedef struct _EXTRAS_USB_DISK_AUTO_PROTOCOL     EXTRAS_USB_DISK_AUTO_PROTOCOL;

typedef struct {
  UINT64    First;                       // bytes, multiples of 512
  UINT64    End;                         // not included
} EXTRAS_USB_DISK_REGION;

/**
  Read or write the 4 KiB at EXTRAS_USB_DISK_PLACE_OFFSET of the storage the
  running firmware was started from, and no other.  A write is on the storage
  when this returns.  Not called any more once a session has begun.
**/
typedef
EFI_STATUS
(EFIAPI *EXTRAS_USB_DISK_PLACE_ACCESS)(
  IN     EXTRAS_USB_DISK_PLATFORM_PROTOCOL  *This,
  IN     BOOLEAN                            Write,
  IN OUT VOID                               *Buffer
  );

/**
  Restart into the boot ROM's USB download mode.  Returns only if it cannot.
**/
typedef
VOID
(EFIAPI *EXTRAS_USB_DISK_RESET_TO_MASKROM)(
  IN EXTRAS_USB_DISK_PLATFORM_PROTOCOL  *This
  );

struct _EXTRAS_USB_DISK_PLATFORM_PROTOCOL {
  UINT32                              Revision;
  UINT32                              BoardId;       // docs/USB-DISK-AUTO.md
  CONST CHAR8                         *BoardName;
  UINT32                              RegionCount;   // on the firmware's storage
  CONST EXTRAS_USB_DISK_REGION        *Regions;
  EXTRAS_USB_DISK_PLACE_ACCESS        PlaceAccess;
  EXTRAS_USB_DISK_RESET_TO_MASKROM    ResetToMaskrom;
};

/**
  Look for a request, and take it: after this it is no longer on the storage.

  @retval EFI_SUCCESS    There was a good one: call Run.
  @retval EFI_NOT_FOUND  There is none.  Nothing was written.
  @retval other          It could not be erased, and does not count.
**/
typedef
EFI_STATUS
(EFIAPI *EXTRAS_USB_DISK_AUTO_TAKE)(
  IN EXTRAS_USB_DISK_AUTO_PROTOCOL  *This
  );

/**
  Do what the request asks for, then restart the board.  Does not return
  after a successful Take.  Call at TPL_APPLICATION with all disks connected.
**/
typedef
VOID
(EFIAPI *EXTRAS_USB_DISK_AUTO_RUN)(
  IN EXTRAS_USB_DISK_AUTO_PROTOCOL  *This
  );

struct _EXTRAS_USB_DISK_AUTO_PROTOCOL {
  UINT32                       Revision;
  EXTRAS_USB_DISK_AUTO_TAKE    Take;
  EXTRAS_USB_DISK_AUTO_RUN     Run;
};

extern EFI_GUID  gExtrasUsbDiskPlatformProtocolGuid;
extern EFI_GUID  gExtrasUsbDiskAutoProtocolGuid;

#endif
