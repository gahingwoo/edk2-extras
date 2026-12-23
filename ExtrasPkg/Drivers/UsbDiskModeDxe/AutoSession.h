/** @file
 *
 *  UsbDiskModeDxe: the blocks of docs/USB-DISK-AUTO.md, and when a session
 *  that an installer asked for is over.
 *
 *  No UEFI services here, so that scripts/tests/usb-disk-host can run it.
 *
 *  Copyright (c) 2026, Jiaxing Hu <gahing@gahingwoo.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#ifndef AUTO_SESSION_H_
#define AUTO_SESSION_H_

#include "UsbDiskCore.h"

#define AUTO_REQUEST_MAGIC  "USBDAUTO"
#define AUTO_INFO_MAGIC     "USBDINFO"
#define AUTO_COMMAND_MAGIC  "USBDCMD"   // and its zero
#define AUTO_VERSION        1            // of the info block and the commands
#define AUTO_REQUEST_LAST   2            // the highest request version
#define AUTO_CARD_OFFSET    0x800        // of the place: sector 60
#define AUTO_TOKEN_SIZE     16

#define AUTO_STORAGE_EMMC  1
#define AUTO_STORAGE_SD    2
#define AUTO_STORAGE_NVME  3
#define AUTO_STORAGE_UFS   4
#define AUTO_STORAGE_SATA  5

#define AUTO_REQUEST_WRITE            BIT0
#define AUTO_REQUEST_WHOLE_DISK       BIT1
#define AUTO_REQUEST_TIMEOUT_MASKROM  BIT2
#define AUTO_REQUEST_FLAGS            (BIT0 | BIT1 | BIT2)
#define AUTO_REQUEST_PERSON           BIT3   // version 2: somebody uses the disk, no installer

#define AUTO_INFO_SESSION     BIT0
#define AUTO_INFO_WRITABLE    BIT1
#define AUTO_INFO_WHOLE_DISK  BIT2
#define AUTO_INFO_REQUESTED   BIT3

#define AUTO_COMMAND_RESTART  1
#define AUTO_COMMAND_MASKROM  2

#define AUTO_TIMEOUT_MIN  30             // seconds
#define AUTO_TIMEOUT_MAX  600
#define AUTO_IDLE         600

#pragma pack (1)
typedef struct {
  CHAR8     Magic[8];
  UINT32    Version;
  UINT32    Storage;
  UINT32    Flags;
  UINT32    Timeout;
  UINT8     Token[AUTO_TOKEN_SIZE];
  UINT8     Zero[468];
  UINT32    Crc32;
} AUTO_REQUEST;

typedef struct {
  CHAR8     Magic[8];
  UINT32    Version;
  UINT32    Command;
  UINT8     Token[AUTO_TOKEN_SIZE];
  UINT8     Zero[476];
  UINT32    Crc32;
} AUTO_COMMAND;

typedef struct {
  UINT64    First;                       // bytes
  UINT64    End;                         // not included
} AUTO_REGION;

typedef struct {
  CHAR8          Magic[8];
  UINT32         Version;
  UINT32         BoardId;
  UINT32         RequestVersion;
  UINT32         Flags;
  UINT32         Storage;
  UINT32         LinkMbps;
  UINT64         DiskBytes;
  UINT32         BlockSize;
  UINT32         RegionCount;
  AUTO_REGION    Region[USB_DISK_REGIONS];
  UINT8          Token[AUTO_TOKEN_SIZE];
  CHAR8          Unit[16];
  CHAR8          Code[8];
  UINT32         Timeout;
  UINT32         Idle;
  CHAR8          BoardName[32];
  CHAR8          Firmware[64];
  UINT64         FitFirst;               // only on the card in a firmware image
  UINT32         FitBytes;
  UINT32         FitCrc32;
  UINT8          Zero[236];
  UINT32         Crc32;
} AUTO_INFO;
#pragma pack ()

STATIC_ASSERT (sizeof (AUTO_REQUEST) == 512, "docs/USB-DISK-AUTO.md");
STATIC_ASSERT (sizeof (AUTO_COMMAND) == 512, "docs/USB-DISK-AUTO.md");
STATIC_ASSERT (sizeof (AUTO_INFO) == 512, "docs/USB-DISK-AUTO.md");

/**
  Check a request.  Block is USB_DISK_PLACE_SIZE bytes.

  @retval TRUE   It is good in every respect, and copied to Request.
**/
BOOLEAN
AutoRequestParse (
  IN  CONST VOID    *Block,
  OUT AUTO_REQUEST  *Request
  );

/**
  Why a block that AutoRequestParse refuses is no request, for the log.
  Block is USB_DISK_PLACE_SIZE bytes.
**/
CONST CHAR8 *
AutoRequestNote (
  IN CONST VOID  *Block
  );

/**
  @return  AUTO_COMMAND_*, or 0 when Block is not a command for this session.
**/
UINT32
AutoCommandParse (
  IN CONST VOID   *Block,
  IN CONST UINT8  *Token
  );

/**
  Finish an info block: magic, versions, CRC.  The caller filled in the rest
  and has cleared what it does not know.
**/
VOID
AutoInfoSeal (
  IN OUT AUTO_INFO  *Info
  );

/**
  The digits on the screen, from the token: 6 digits and a zero.
**/
VOID
AutoCode (
  IN  CONST UINT8  *Token,
  OUT CHAR8        *Code
  );

//
// When a session is over that nobody ends
//

typedef enum {
  AutoGoOn,
  AutoTimeout,                           // nobody came, or the PC is gone
  AutoIdle                               // the PC is there and does nothing
} AUTO_ANSWER;

typedef struct {
  UINT64     TimeoutMs;
  UINT64     WaitAt;                     // waiting for a PC since, ms
  UINT64     ActiveAt;
  UINT32     Transfers;
  BOOLEAN    Working;                    // the installer is there
} AUTO_WATCH;

VOID
AutoWatchStart (
  OUT AUTO_WATCH  *Watch,
  IN  UINT64      Now,
  IN  UINT32      TimeoutSeconds
  );

/**
  @param  Now        Milliseconds.
  @param  Present    The PC uses the disk: plugged in, configured, awake.
  @param  Claimed    The info block has been read in this session.
  @param  Transfers  Reads and writes so far.
  @param  Left       Milliseconds until the session ends if nothing changes.
**/
AUTO_ANSWER
AutoWatchCheck (
  IN OUT AUTO_WATCH  *Watch,
  IN     UINT64      Now,
  IN     BOOLEAN     Present,
  IN     BOOLEAN     Claimed,
  IN     UINT32      Transfers,
  OUT    UINT64      *Left
  );

/**
  Is a session over?  A person may read a file for an hour, so there only a
  PC that is gone ends it.
**/
BOOLEAN
AutoIsOver (
  IN AUTO_ANSWER  Answer,
  IN UINT32       RequestFlags
  );

#endif
