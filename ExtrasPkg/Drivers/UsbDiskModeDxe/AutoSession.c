/** @file
 *
 *  UsbDiskModeDxe: the blocks of docs/USB-DISK-AUTO.md, and when a session
 *  that an installer asked for is over.
 *
 *  Copyright (c) 2026, Jiaxing Hu <gahing@gahingwoo.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#include "AutoSession.h"

#define CRC_BYTES  508

STATIC
BOOLEAN
AllZero (
  IN CONST UINT8  *Data,
  IN UINTN        Size
  )
{
  while (Size-- != 0) {
    if (*Data++ != 0) {
      return FALSE;
    }
  }

  return TRUE;
}

BOOLEAN
AutoRequestParse (
  IN  CONST VOID    *Block,
  OUT AUTO_REQUEST  *Request
  )
{
  UINT32  Known;

  CopyMem (Request, Block, sizeof (*Request));
  if ((CompareMem (Request->Magic, AUTO_REQUEST_MAGIC, sizeof (Request->Magic)) != 0) ||
      (CalculateCrc32 (Request, CRC_BYTES) != Request->Crc32) ||
      (Request->Version == 0) || (Request->Version > AUTO_REQUEST_LAST))
  {
    return FALSE;
  }

  Known = AUTO_REQUEST_FLAGS;
  if (Request->Version >= 2) {
    Known |= AUTO_REQUEST_PERSON;
  }

  if ((Request->Storage < AUTO_STORAGE_EMMC) || (Request->Storage > AUTO_STORAGE_NVME) ||
      ((Request->Flags & ~Known) != 0) ||
      (Request->Timeout < AUTO_TIMEOUT_MIN) || (Request->Timeout > AUTO_TIMEOUT_MAX))
  {
    return FALSE;
  }

  if (((Request->Flags & AUTO_REQUEST_WHOLE_DISK) != 0) &&
      ((Request->Flags & (AUTO_REQUEST_WRITE | AUTO_REQUEST_PERSON)) != AUTO_REQUEST_WRITE))
  {
    return FALSE;                        // the firmware is only opened to an installer
  }

  return (BOOLEAN)(!AllZero (Request->Token, sizeof (Request->Token)) &&
                   AllZero (Request->Zero, sizeof (Request->Zero)));
}

CONST CHAR8 *
AutoRequestNote (
  IN CONST VOID  *Block
  )
{
  CONST UINT8  *Bytes;

  Bytes = Block;
  if (CompareMem (Bytes, AUTO_REQUEST_MAGIC, 8) == 0) {
    return "the request at sector 56 is damaged, or not one this firmware knows";
  }

  if (!AllZero (Bytes, sizeof (AUTO_REQUEST))) {
    return "sector 56 holds something else than a request";
  }

  if (CompareMem (Bytes + AUTO_CARD_OFFSET, AUTO_INFO_MAGIC, 8) == 0) {
    return "no request at sector 56 (the card at sector 60 only says that this firmware takes one)";
  }

  return "no request at sector 56";
}

UINT32
AutoCommandParse (
  IN CONST VOID   *Block,
  IN CONST UINT8  *Token
  )
{
  AUTO_COMMAND  Command;

  CopyMem (&Command, Block, sizeof (Command));
  if ((CompareMem (Command.Magic, AUTO_COMMAND_MAGIC, sizeof (Command.Magic)) != 0) ||
      (CalculateCrc32 (&Command, CRC_BYTES) != Command.Crc32) ||
      (Command.Version != AUTO_VERSION) ||
      (CompareMem (Command.Token, Token, sizeof (Command.Token)) != 0) ||
      ((Command.Command != AUTO_COMMAND_RESTART) && (Command.Command != AUTO_COMMAND_MASKROM)))
  {
    return 0;
  }

  return Command.Command;
}

VOID
AutoInfoSeal (
  IN OUT AUTO_INFO  *Info
  )
{
  CopyMem (Info->Magic, AUTO_INFO_MAGIC, sizeof (Info->Magic));
  Info->Version        = AUTO_VERSION;
  Info->RequestVersion = AUTO_REQUEST_LAST;
  Info->Idle           = AUTO_IDLE;
  Info->Crc32          = CalculateCrc32 (Info, CRC_BYTES);
}

VOID
AutoCode (
  IN  CONST UINT8  *Token,
  OUT CHAR8        *Code
  )
{
  UINT32  Number;
  UINTN   Index;

  Number = CalculateCrc32 ((VOID *)Token, AUTO_TOKEN_SIZE);
  for (Index = 6; Index != 0; Index--) {
    Code[Index - 1] = (CHAR8)('0' + Number % 10);
    Number         /= 10;
  }

  Code[6] = '\0';
}

VOID
AutoWatchStart (
  OUT AUTO_WATCH  *Watch,
  IN  UINT64      Now,
  IN  UINT32      TimeoutSeconds
  )
{
  ZeroMem (Watch, sizeof (*Watch));
  Watch->TimeoutMs = MultU64x32 (TimeoutSeconds, 1000);
  Watch->WaitAt    = Now;
}

AUTO_ANSWER
AutoWatchCheck (
  IN OUT AUTO_WATCH  *Watch,
  IN     UINT64      Now,
  IN     BOOLEAN     Present,
  IN     BOOLEAN     Claimed,
  IN     UINT32      Transfers,
  OUT    UINT64      *Left
  )
{
  UINT64   Since;
  UINT64   Limit;
  BOOLEAN  Working;

  Working = (BOOLEAN)(Present && Claimed);
  if (Working && (!Watch->Working || (Transfers != Watch->Transfers))) {
    Watch->ActiveAt = Now;
  } else if (!Working && Watch->Working) {
    Watch->WaitAt = Now;                 // it was there, and left
  }

  Watch->Working   = Working;
  Watch->Transfers = Transfers;

  Since = Now - (Working ? Watch->ActiveAt : Watch->WaitAt);
  Limit = Working ? MultU64x32 (AUTO_IDLE, 1000) : Watch->TimeoutMs;
  if (Since >= Limit) {
    *Left = 0;
    return Working ? AutoIdle : AutoTimeout;
  }

  *Left = Limit - Since;
  return AutoGoOn;
}

BOOLEAN
AutoIsOver (
  IN AUTO_ANSWER  Answer,
  IN UINT32       RequestFlags
  )
{
  return (BOOLEAN)((Answer == AutoTimeout) ||
                   ((Answer == AutoIdle) && ((RequestFlags & AUTO_REQUEST_PERSON) == 0)));
}
