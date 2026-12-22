/** @file
 *
 *  A disk in memory for the tests.  It checks what the driver promises about
 *  Lba and Blocks, and can fail on request.
 *
 *  Copyright (c) 2026, Jiaxing Hu <gahing@gahingwoo.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#ifndef TEST_DISK_H_
#define TEST_DISK_H_

#include "UsbDiskCore.h"

#define CHECK(e)  do { if (!(e)) { printf ("%s:%d: %s\n", __FILE__, __LINE__, #e); exit (1); } } while (0)

typedef struct {
  UINT8     *Data;
  UINT64    First;           // the block Data starts at (a window into a big disk)
  UINT64    Window;          // blocks in Data
  UINT64    FailLba;         // a request that touches this block fails
  UINT32    BlockSize;
  UINT64    LastLba;
  UINT32    Reads, Writes, Flushes;
  BOOLEAN   FailFlush;
} TEST_DISK;

static EFI_STATUS
TestRead (VOID *Context, UINT64 Lba, UINT32 Blocks, VOID *Buffer)
{
  TEST_DISK  *D = Context;

  CHECK (Blocks != 0 && Blocks * (UINT64)D->BlockSize <= USB_DISK_CHUNK_SIZE);
  CHECK (Lba <= D->LastLba && Blocks - 1 <= D->LastLba - Lba);
  CHECK (Lba >= D->First && Lba + Blocks <= D->First + D->Window);
  D->Reads++;
  if (D->FailLba >= Lba && D->FailLba < Lba + Blocks) {
    return EFI_DEVICE_ERROR;
  }

  memcpy (Buffer, D->Data + (Lba - D->First) * D->BlockSize, (size_t)Blocks * D->BlockSize);
  return EFI_SUCCESS;
}

static EFI_STATUS
TestWrite (VOID *Context, UINT64 Lba, UINT32 Blocks, CONST VOID *Buffer)
{
  TEST_DISK  *D = Context;

  CHECK (Blocks != 0 && Blocks * (UINT64)D->BlockSize <= USB_DISK_CHUNK_SIZE);
  CHECK (Lba <= D->LastLba && Blocks - 1 <= D->LastLba - Lba);
  CHECK (Lba >= D->First && Lba + Blocks <= D->First + D->Window);
  D->Writes++;
  if (D->FailLba >= Lba && D->FailLba < Lba + Blocks) {
    return EFI_DEVICE_ERROR;
  }

  memcpy (D->Data + (Lba - D->First) * D->BlockSize, Buffer, (size_t)Blocks * D->BlockSize);
  return EFI_SUCCESS;
}

static EFI_STATUS
TestFlush (VOID *Context)
{
  TEST_DISK  *D = Context;

  D->Flushes++;
  return D->FailFlush ? EFI_DEVICE_ERROR : EFI_SUCCESS;
}

/* A disk of Blocks blocks, of which Window from First on have memory. */
static void
TestDiskInit (TEST_DISK *D, USB_DISK *U, UINT32 BlockSize, UINT64 Blocks, UINT64 First, UINT64 Window)
{
  size_t  i;

  memset (D, 0, sizeof (*D));
  memset (U, 0, sizeof (*U));
  D->BlockSize = BlockSize;
  D->LastLba   = Blocks - 1;
  D->First     = First;
  D->Window    = Window;
  D->FailLba   = ~0ull;
  D->Data      = malloc (Window * BlockSize);
  for (i = 0; i < Window * BlockSize; i++) {
    D->Data[i] = (UINT8)(i * 7 + (i >> 9) * 13 + (i >> 17));
  }

  U->Backend.Context   = D;
  U->Backend.Read      = TestRead;
  U->Backend.Write     = TestWrite;
  U->Backend.Flush     = TestFlush;
  U->Backend.BlockSize = BlockSize;
  U->Backend.LastLba   = D->LastLba;
  U->Backend.Product   = "USB Disk eMMC";
  U->Backend.Serial    = "0123456789ABCDEF";
  U->Chunk[0]          = aligned_alloc (64, USB_DISK_CHUNK_SIZE);
  U->Chunk[1]          = aligned_alloc (64, USB_DISK_CHUNK_SIZE);
  U->Small             = aligned_alloc (64, USB_DISK_SMALL_SIZE);
}

static void
TestDiskFree (TEST_DISK *D, USB_DISK *U)
{
  free (D->Data);
  free (U->Chunk[0]);
  free (U->Chunk[1]);
  free (U->Small);
}

static inline void
Put32 (UINT8 *P, UINT32 V)
{
  P[0] = V >> 24;
  P[1] = V >> 16;
  P[2] = V >> 8;
  P[3] = V;
}

static inline UINT32
Get32 (CONST UINT8 *P)
{
  return (UINT32)P[0] << 24 | P[1] << 16 | P[2] << 8 | P[3];
}

static inline void
Rw10 (UINT8 *Cdb, UINT8 Op, UINT32 Lba, UINT16 Blocks)
{
  memset (Cdb, 0, 16);
  Cdb[0] = Op;
  Put32 (Cdb + 2, Lba);
  Cdb[7] = Blocks >> 8;
  Cdb[8] = Blocks;
}

static inline void
Rw16 (UINT8 *Cdb, UINT8 Op, UINT64 Lba, UINT32 Blocks)
{
  memset (Cdb, 0, 16);
  Cdb[0] = Op;
  Put32 (Cdb + 2, Lba >> 32);
  Put32 (Cdb + 6, (UINT32)Lba);
  Put32 (Cdb + 10, Blocks);
}

static inline void
MakeCbw (UINT8 *Cbw, UINT32 Tag, UINT32 Length, BOOLEAN In, CONST UINT8 *Cdb, UINT8 CdbLength)
{
  UINT32  Signature = CBW_SIGNATURE;

  memset (Cbw, 0, CBW_LENGTH);
  memcpy (Cbw, &Signature, 4);
  memcpy (Cbw + 4, &Tag, 4);
  memcpy (Cbw + 8, &Length, 4);
  Cbw[12] = In ? 0x80 : 0;
  Cbw[14] = CdbLength;
  memcpy (Cbw + 15, Cdb, 16);
}

#endif
