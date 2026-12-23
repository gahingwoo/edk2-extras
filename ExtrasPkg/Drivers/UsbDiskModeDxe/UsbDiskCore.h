/** @file
 *
 *  UsbDiskModeDxe: a disk behind USB Mass Storage Bulk-Only Transport.
 *
 *  This part knows neither the USB controller nor UEFI's block devices; it
 *  reaches both through the function tables below.  That is what lets
 *  scripts/tests/usb-disk-host run it on a PC.
 *
 *    ScsiDisk.c      the SCSI commands (SPC, SBC): checks, small answers
 *    BulkOnly.c      CBW, data and CSW, the thirteen cases, the data loops
 *    UsbRequests.c   the USB descriptors and control requests
 *
 *  Written from the public specifications: USB Mass Storage Class
 *  Bulk-Only Transport 1.0, SPC-4, SBC-3, USB 2.0 and USB 3.2 chapter 9.
 *
 *  Copyright (c) 2026, Jiaxing Hu <gahing@gahingwoo.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#ifndef USB_DISK_CORE_H_
#define USB_DISK_CORE_H_

#ifdef USB_DISK_HOST_TEST
#include "HostShim.h"
#else
#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#endif

//
// Data moves in chunks of this size, through two buffers: the next chunk is
// on the USB wire while the last one is on its way to or from the disk.
// UEFI's block I/O takes one request at a time and waits for it, so a chunk
// has to be big enough to hide that wait, and small enough that what a host
// asks for at once still is more than one chunk: 64 KiB to 120 KiB at high
// speed, up to 1 MiB and more at SuperSpeed.  Hence two sizes.
//
#define USB_DISK_CHUNK_SIZE        SIZE_128KB   // the buffers; commands over 256 KiB
#define USB_DISK_CHUNK_SIZE_SHORT  SIZE_64KB    // shorter commands

//
// The page for everything small.  Each part has cache lines of its own.
//
#define USB_DISK_SMALL_SIZE       SIZE_4KB
#define USB_DISK_CBW_OFFSET       0      // one packet, up to 1024 bytes
#define USB_DISK_CBW_SIZE         0x400
#define USB_DISK_RESPONSE_OFFSET  0x400
#define USB_DISK_RESPONSE_MAX     0x200
#define USB_DISK_CSW_OFFSET       0x800

//
// The place of docs/USB-DISK-AUTO.md: a read of exactly this is answered by
// the driver, a write of exactly this may be a command.
//
#define USB_DISK_PLACE_OFFSET  0x7000
#define USB_DISK_PLACE_SIZE    SIZE_4KB
#define USB_DISK_REGIONS       4

typedef struct {
  UINT64    First;
  UINT64    End;                         // not included
} USB_DISK_REGION;

#define CBW_SIGNATURE  0x43425355        // "USBC"
#define CSW_SIGNATURE  0x53425355        // "USBS"
#define CBW_LENGTH     31
#define CSW_LENGTH     13

#define CSW_STATUS_PASSED       0
#define CSW_STATUS_FAILED       1
#define CSW_STATUS_PHASE_ERROR  2

//
// The disk.  Lba and Blocks have been checked against LastLba before any of
// these is called, Blocks is never 0, and a chunk at most.
//
typedef struct {
  VOID          *Context;
  EFI_STATUS    (*Read)(VOID *Context, UINT64 Lba, UINT32 Blocks, VOID *Buffer);
  EFI_STATUS    (*Write)(VOID *Context, UINT64 Lba, UINT32 Blocks, CONST VOID *Buffer);
  EFI_STATUS    (*Flush)(VOID *Context);
  UINT32        BlockSize;               // 512 to 4096, a power of two
  UINT64        LastLba;
  BOOLEAN       ReadOnly;
  CONST CHAR8   *Product;                // INQUIRY product, 16 characters shown
  CONST CHAR8   *Serial;

  //
  // Blocks the host cannot write.
  //
  UINT32             RegionCount;
  USB_DISK_REGION    Region[USB_DISK_REGIONS];

  //
  // The place, USB_DISK_PLACE_SIZE bytes: fill in the answer; act on a
  // command, EFI_NOT_FOUND when it is none.  Both NULL: an ordinary disk.
  // After a command the disk is ejected.
  //
  EFI_STATUS    (*Info)(VOID *Context, VOID *Buffer);
  EFI_STATUS    (*Command)(VOID *Context, CONST VOID *Buffer);

  //
  // Refuse every write but a command.  Info clears it: the installer is
  // there, and not only a PC that mounts what it finds.
  //
  BOOLEAN       Locked;
} USB_DISK_BACKEND;

//
// The two bulk pipes.  One transfer at a time in each direction.  Start*
// queues a transfer, Wait* waits for it and keeps the control pipe and the
// screen going meanwhile.
//
// EFI_ABORTED from any of them: the bus was reset, the host sent a bulk-only
// reset or a new configuration, the cable was pulled or the user ends the
// mode.  The transfers are gone, and so is the command; start over with
// UsbDiskServeOne.  Begin marks the start of a command: what happened before
// it does not count.
//
// WaitOut may say more than StartOut asked for: a transfer always has room
// for whole packets.  The rest is not wanted.
//
typedef struct {
  VOID          *Context;
  UINT32        MaxPacket;               // 1024 SuperSpeed, 512 high speed, 64 full speed
  VOID          (*Begin)(VOID *Context);
  EFI_STATUS    (*StartOut)(VOID *Context, VOID *Buffer, UINT32 Length);
  EFI_STATUS    (*WaitOut)(VOID *Context, UINT32 *Received);
  EFI_STATUS    (*StartIn)(VOID *Context, VOID *Buffer, UINT32 Length);
  EFI_STATUS    (*WaitIn)(VOID *Context);
  EFI_STATUS    (*Halt)(VOID *Context, BOOLEAN In);
  EFI_STATUS    (*WaitClear)(VOID *Context, BOOLEAN In);  // until the host cleared the halt
  EFI_STATUS    (*Wedge)(VOID *Context);                  // halt both until a reset; EFI_ABORTED
  EFI_STATUS    (*Poll)(VOID *Context);
} USB_DISK_PIPE;

typedef struct {
  USB_DISK_BACKEND    Backend;
  USB_DISK_PIPE       Pipe;
  UINT8               *Chunk[2];         // USB_DISK_CHUNK_SIZE each
  UINT8               *Small;            // USB_DISK_SMALL_SIZE

  //
  // Sense data of the last failed command, until the next command.
  //
  UINT8               SenseKey;
  UINT8               Asc;
  UINT8               Ascq;
  BOOLEAN             SenseLbaValid;
  UINT64              SenseLba;

  BOOLEAN             RemovalPrevented;
  BOOLEAN             Ejected;           // the host ejected the disk
  BOOLEAN             Dirty;             // written since the last good flush
  UINT64              ReadEnd;           // the block after the last read
  UINT32              Transfers;         // reads and writes

  //
  // For the page on the screen.
  //
  UINT64              BytesRead;
  UINT64              BytesWritten;
  UINT32              Commands;
  UINT32              DiskErrors;        // the disk failed a read, write or flush
  UINT32              Refused;           // commands past the end, writes to a read-only disk
} USB_DISK;

//
// What a command wants moved, decided before any data moves.
//
typedef enum {
  ScsiPhaseNone,
  ScsiPhaseResponse,                     // Length bytes at Small + USB_DISK_RESPONSE_OFFSET
  ScsiPhaseRead,
  ScsiPhaseWrite,
  ScsiPhaseVerify                        // read from the disk, nothing on the wire
} SCSI_PHASE;

typedef struct {
  SCSI_PHASE    Phase;
  UINT32        Length;
  UINT64        Lba;
  UINT32        Blocks;
  BOOLEAN       Fua;
  BOOLEAN       Flush;                   // SYNCHRONIZE CACHE, stop, eject
  BOOLEAN       Eject;
  BOOLEAN       Place;                   // exactly the place
  BOOLEAN       Protected;               // write it only if it is a command
} SCSI_PLAN;

#define SENSE_NO_SENSE         0x0
#define SENSE_NOT_READY        0x2
#define SENSE_MEDIUM_ERROR     0x3
#define SENSE_ILLEGAL_REQUEST  0x5
#define SENSE_DATA_PROTECT     0x7
#define SENSE_ABORTED_COMMAND  0xB

VOID
ScsiSetSense (
  IN OUT USB_DISK  *Disk,
  IN     UINT8     Key,
  IN     UINT8     Asc,
  IN     UINT8     Ascq
  );

/**
  Check a command and say what it wants moved.  Nothing is read from or
  written to the disk here.

  @retval TRUE   Plan is filled in.
  @retval FALSE  The command is refused; the sense data says why and Plan
                 moves nothing.
**/
BOOLEAN
ScsiPlanCommand (
  IN OUT USB_DISK     *Disk,
  IN     CONST UINT8  *Cdb,
  IN     UINT8        CdbLength,
  OUT    SCSI_PLAN    *Plan
  );

/**
  Wait for one command block, carry it out and send its status.

  @retval EFI_SUCCESS  The status was sent.
  @retval EFI_ABORTED  See USB_DISK_PIPE.
  @retval other        The USB controller failed.
**/
EFI_STATUS
UsbDiskServeOne (
  IN OUT USB_DISK  *Disk
  );

/**
  Flush the disk if anything was written since the last flush.
**/
EFI_STATUS
UsbDiskFlush (
  IN OUT USB_DISK  *Disk
  );

/**
  After a bus reset or a bulk-only reset.
**/
VOID
UsbDiskReset (
  IN OUT USB_DISK  *Disk
  );

//
// UsbRequests.c
//
#pragma pack (1)
typedef struct {
  UINT8     RequestType;
  UINT8     Request;
  UINT16    Value;
  UINT16    Index;
  UINT16    Length;
} USB_SETUP_PACKET;
#pragma pack ()

typedef enum {
  UsbSpeedFull,
  UsbSpeedHigh,
  UsbSpeedSuper
} USB_SPEED;

#define USB_DISK_MAX_BURST  16           // packets, bulk at SuperSpeed

typedef struct {
  UINT16          VendorId;
  UINT16          ProductId;
  CONST CHAR8     *Manufacturer;
  CONST CHAR8     *Product;
  CONST CHAR8     *Serial;               // at least 12 characters, 0-9 and A-F

  USB_SPEED       Speed;
  BOOLEAN         SuperSpeedCapable;     // the port can do SuperSpeed, whatever Speed is now
  UINT8           Configuration;
  BOOLEAN         Halted[2];             // 0 OUT, 1 IN
  BOOLEAN         Wedged;                // a bad CBW: halted until a bulk-only reset
} USB_FUNCTION;

typedef enum {
  UsbActionStall,                        // refuse the request
  UsbActionStatus,                       // nothing more to do than the status stage
  UsbActionData,                         // send Length bytes of Buffer
  UsbActionReceive,                      // take Length bytes and forget them (SET_SEL)
  UsbActionSetAddress,                   // Value
  UsbActionSetConfiguration,             // Value, 0 or 1; already in Function
  UsbActionResetEndpoints,               // SET_INTERFACE: fresh pipes
  UsbActionClearHalt,                    // Value 0 OUT, 1 IN
  UsbActionSetHalt,                      // Value 0 OUT, 1 IN
  UsbActionBulkOnlyReset
} USB_ACTION;

#define USB_REPLY_MAX  256

typedef struct {
  USB_ACTION    Action;
  UINT8         Value;
  UINT16        Length;
  UINT8         Buffer[USB_REPLY_MAX];
} USB_REPLY;

/**
  Decide the answer to a control request.
**/
VOID
UsbFunctionSetup (
  IN OUT USB_FUNCTION            *Function,
  IN     CONST USB_SETUP_PACKET  *Setup,
  OUT    USB_REPLY               *Reply
  );

/**
  After a bus reset or a disconnect.
**/
VOID
UsbFunctionReset (
  IN OUT USB_FUNCTION  *Function
  );

#endif
