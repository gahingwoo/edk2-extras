/** @file
 *
 *  The SCSI and bulk-only layer against a scripted host: every combination
 *  of what the host expects and what the command wants, requests past the
 *  end, broken command blocks, short data, disk errors, resets in the
 *  middle, residues.
 *
 *  Copyright (c) 2026, Jiaxing Hu <gahing@gahingwoo.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#include "TestDisk.h"
#include "LinkWatch.h"

static TEST_DISK  D;
static USB_DISK   U;

//
// The host's side of the pipes
//
static struct {
  UINT8     Cbw[1024];
  UINT32    CbwLength;
  BOOLEAN   CbwPending;
  UINT8     *Out;                 // data the host sends
  UINT32    OutLength, OutSent;
  UINT8     *In;                  // data the host got
  UINT32    InLength, InSize;
  UINT8     Csw[13];
  BOOLEAN   GotCsw;
  UINT32    Expect;               // dCBWDataTransferLength, IN
  BOOLEAN   DataDone;             // short packet or halt seen
  VOID      *OutBuffer, *InBuffer;
  UINT32    OutWant, InWant;
  BOOLEAN   OutActive, InActive;
  BOOLEAN   HaltedIn, HaltedOut;
  UINT32    HaltsIn, HaltsOut;
  BOOLEAN   Wedged;
  UINT32    ResetAfter;           // EFI_ABORTED from the n-th wait on
  UINT32    Waits;
} H;

static void P_Begin (VOID *C) { (void)C; }
static EFI_STATUS P_Poll (VOID *C) { (void)C; return EFI_SUCCESS; }

static BOOLEAN
Gone (void)
{
  return H.ResetAfter != 0 && ++H.Waits >= H.ResetAfter;
}

static EFI_STATUS
P_StartOut (VOID *C, VOID *B, UINT32 L)
{
  (void)C;
  CHECK (!H.OutActive && !H.HaltedOut);
  H.OutActive = TRUE;
  H.OutBuffer = B;
  H.OutWant   = ALIGN_VALUE (L, U.Pipe.MaxPacket);
  return EFI_SUCCESS;
}

static EFI_STATUS
P_WaitOut (VOID *C, UINT32 *Got)
{
  UINT32  N;

  (void)C;
  CHECK (H.OutActive);
  if (Gone ()) {
    H.OutActive = FALSE;
    return EFI_ABORTED;
  }

  H.OutActive = FALSE;
  if (H.CbwPending) {
    H.CbwPending = FALSE;
    CHECK (H.OutWant >= H.CbwLength);
    memcpy (H.OutBuffer, H.Cbw, H.CbwLength);
    *Got = H.CbwLength;
    return EFI_SUCCESS;
  }

  N = MIN (H.OutLength - H.OutSent, H.OutWant);
  CHECK (H.OutSent < H.OutLength);        // else a real device would wait for ever
  memcpy (H.OutBuffer, H.Out + H.OutSent, N);
  H.OutSent += N;
  *Got       = N;
  return EFI_SUCCESS;
}

static EFI_STATUS
P_StartIn (VOID *C, VOID *B, UINT32 L)
{
  (void)C;
  CHECK (!H.InActive && !H.HaltedIn);
  H.InActive = TRUE;
  H.InBuffer = B;
  H.InWant   = L;
  return EFI_SUCCESS;
}

static EFI_STATUS
P_WaitIn (VOID *C)
{
  (void)C;
  CHECK (H.InActive);
  H.InActive = FALSE;
  if (Gone ()) {
    return EFI_ABORTED;
  }

  if (!H.DataDone && H.InLength < H.Expect) {
    CHECK (H.InLength + H.InWant <= H.Expect);   // never more than the host asked for
    memcpy (H.In + H.InLength, H.InBuffer, H.InWant);
    H.InLength += H.InWant;
    if (H.InWant % U.Pipe.MaxPacket != 0) {
      H.DataDone = TRUE;
    }

    return EFI_SUCCESS;
  }

  CHECK (!H.GotCsw && H.InWant == CSW_LENGTH);
  memcpy (H.Csw, H.InBuffer, CSW_LENGTH);
  H.GotCsw = TRUE;
  return EFI_SUCCESS;
}

static EFI_STATUS
P_Halt (VOID *C, BOOLEAN In)
{
  (void)C;
  CHECK (In ? !H.InActive : !H.OutActive);
  if (In) {
    H.HaltedIn = TRUE;
    H.HaltsIn++;
    H.DataDone = TRUE;
  } else {
    H.HaltedOut = TRUE;
    H.HaltsOut++;
  }

  return EFI_SUCCESS;
}

static EFI_STATUS
P_WaitClear (VOID *C, BOOLEAN In)
{
  (void)C;
  if (Gone ()) {
    return EFI_ABORTED;
  }

  if (In) {
    H.HaltedIn = FALSE;
  } else {
    H.HaltedOut = FALSE;
  }

  return EFI_SUCCESS;
}

static EFI_STATUS
P_Wedge (VOID *C)
{
  (void)C;
  H.Wedged = TRUE;
  return EFI_ABORTED;
}

static void
Setup (UINT32 BlockSize, UINT64 Blocks, UINT64 First, UINT64 Window, UINT32 MaxPacket)
{
  TestDiskInit (&D, &U, BlockSize, Blocks, First, Window);
  U.Pipe = (USB_DISK_PIPE) {
    NULL, MaxPacket, P_Begin, P_StartOut, P_WaitOut, P_StartIn, P_WaitIn, P_Halt, P_WaitClear, P_Wedge, P_Poll
  };
}

/* One command.  Data: what the host sends, or room for what it gets. */
static EFI_STATUS
Run (CONST UINT8 *Cdb, UINT8 CdbLength, BOOLEAN In, UINT32 Length, UINT8 *Data, UINT32 Sent)
{
  static UINT32  Tag = 0x1000;
  EFI_STATUS     Status;
  UINT32         ResetAfter = H.ResetAfter;

  memset (&H, 0, sizeof (H));
  H.ResetAfter = ResetAfter;
  MakeCbw (H.Cbw, ++Tag, Length, In, Cdb, CdbLength);
  H.CbwLength  = CBW_LENGTH;
  H.CbwPending = TRUE;
  if (In) {
    H.Expect = Length;
    H.In     = Data;
  } else {
    H.Out       = Data;
    H.OutLength = Sent;
  }

  Status = UsbDiskServeOne (&U);
  if (!EFI_ERROR (Status)) {
    CHECK (H.GotCsw);
    CHECK (memcmp (H.Csw, "USBS", 4) == 0);
    CHECK (memcmp (H.Csw + 4, &Tag, 4) == 0);
    CHECK (!H.HaltedIn);
  }

  return Status;
}

static UINT32
Residue (void)
{
  UINT32  R;

  memcpy (&R, H.Csw + 8, 4);
  return R;
}

static void
Sense (UINT8 Key, UINT8 Asc, UINT8 Ascq)
{
  UINT8  Cdb[16] = { 0x03, 0, 0, 0, 18 };
  UINT8  S[18];

  CHECK (Run (Cdb, 6, TRUE, 18, S, 0) == EFI_SUCCESS);
  CHECK (H.Csw[12] == 0 && Residue () == 0);
  if (S[2] != Key || S[12] != Asc || S[13] != Ascq) {
    printf ("sense %x/%02x/%02x, wanted %x/%02x/%02x\n", S[2], S[12], S[13], Key, Asc, Ascq);
    exit (1);
  }
}

#define PASSED(r)  CHECK (H.Csw[12] == 0 && Residue () == (r))
#define FAILED(r)  CHECK (H.Csw[12] == 1 && Residue () == (r))
#define PHASE(r)   CHECK (H.Csw[12] == 2 && Residue () == (r))

static UINT8  Buf[4 * 1024 * 1024];
static UINT8  Copy[4 * 1024 * 1024];

/* The name in the systems' disk lists, docs/USB-DISK-AUTO.md. */
static void
Name (void)
{
  static CONST CHAR8  *Products[] = { "USB Disk eMMC", "USB Disk SD", "USB Disk NVMe" };
  UINT8               Cdb[16] = { 0x12, 0, 0, 0, 36 };
  CHAR8               Text[25];
  UINT32              i;

  Setup (512, 2048, 0, 2048, 512);
  for (i = 0; i < 3; i++) {
    CHECK (strlen (Products[i]) <= 16);
    U.Backend.Product = Products[i];
    CHECK (Run (Cdb, 6, TRUE, 36, Buf, 0) == EFI_SUCCESS);
    PASSED (0);
    snprintf (Text, sizeof (Text), "Rockchip%-16s", Products[i]);
    CHECK (memcmp (Buf + 8, Text, 24) == 0);
  }

  TestDiskFree (&D, &U);
}

static void
SmallCommands (void)
{
  UINT8  Cdb[16];

  Setup (512, 2048, 0, 2048, 512);

  memset (Cdb, 0, 16);
  CHECK (Run (Cdb, 6, FALSE, 0, NULL, 0) == EFI_SUCCESS);          // TEST UNIT READY
  PASSED (0);

  Cdb[0] = 0x12;
  Cdb[4] = 36;
  CHECK (Run (Cdb, 6, TRUE, 36, Buf, 0) == EFI_SUCCESS);
  PASSED (0);
  CHECK (Buf[0] == 0 && Buf[1] == 0x80 && Buf[4] == 31);
  CHECK (memcmp (Buf + 8, "RockchipUSB Disk eMMC   1.0 ", 28) == 0);

  Cdb[4] = 5;                                                      // allocation length
  CHECK (Run (Cdb, 6, TRUE, 5, Buf, 0) == EFI_SUCCESS);
  PASSED (0);

  Cdb[4] = 255;                                                    // a short packet ends the data
  CHECK (Run (Cdb, 6, TRUE, 255, Buf, 0) == EFI_SUCCESS);
  PASSED (255 - 36);
  CHECK (H.HaltsIn == 0 && H.InLength == 36);

  Cdb[1] = 1;
  Cdb[2] = 0x80;
  CHECK (Run (Cdb, 6, TRUE, 255, Buf, 0) == EFI_SUCCESS);
  CHECK (Buf[1] == 0x80 && Buf[3] == 16 && memcmp (Buf + 4, U.Backend.Serial, 16) == 0);
  Cdb[2] = 0x83;
  CHECK (Run (Cdb, 6, TRUE, 255, Buf, 0) == EFI_SUCCESS);
  CHECK (H.InLength == (UINT32)Buf[3] + 4 && Buf[7] == 24);
  Cdb[2] = 0xB0;
  CHECK (Run (Cdb, 6, TRUE, 255, Buf, 0) == EFI_SUCCESS);
  CHECK (H.InLength == 64 && Buf[7] == 8);
  Cdb[2] = 0x99;
  CHECK (Run (Cdb, 6, TRUE, 255, Buf, 0) == EFI_SUCCESS);
  FAILED (255);
  CHECK (H.HaltsIn == 1);
  Sense (5, 0x24, 0);

  memset (Cdb, 0, 16);
  Cdb[0] = 0x25;
  CHECK (Run (Cdb, 10, TRUE, 8, Buf, 0) == EFI_SUCCESS);
  PASSED (0);
  CHECK (Get32 (Buf) == 2047 && Get32 (Buf + 4) == 512);

  memset (Cdb, 0, 16);
  Cdb[0] = 0x23;
  Cdb[8] = 252;
  CHECK (Run (Cdb, 10, TRUE, 252, Buf, 0) == EFI_SUCCESS);
  CHECK (Get32 (Buf + 4) == 2048 && Get32 (Buf + 8) == 0x02000200);

  memset (Cdb, 0, 16);
  Cdb[0] = 0x1A;
  Cdb[2] = 0x3F;
  Cdb[4] = 192;
  CHECK (Run (Cdb, 6, TRUE, 192, Buf, 0) == EFI_SUCCESS);
  CHECK (H.InLength == 24 && Buf[0] == 23 && Buf[2] == 0x10 && Buf[4] == 8 && Buf[6] == 4);
  U.Backend.ReadOnly = TRUE;
  CHECK (Run (Cdb, 6, TRUE, 192, Buf, 0) == EFI_SUCCESS);
  CHECK (Buf[2] == 0x90);
  U.Backend.ReadOnly = FALSE;

  memset (Cdb, 0, 16);
  Cdb[0] = 0xA0;
  Cdb[9] = 16;
  CHECK (Run (Cdb, 12, TRUE, 16, Buf, 0) == EFI_SUCCESS);
  CHECK (Get32 (Buf) == 8);

  memset (Cdb, 0, 16);
  Cdb[0] = 0x55;                                                   // MODE SELECT, with data
  CHECK (Run (Cdb, 10, FALSE, 24, Buf, 24) == EFI_SUCCESS);
  FAILED (24);
  CHECK (H.HaltsOut == 1 && H.OutSent == 0);
  Sense (5, 0x20, 0);

  Cdb[0] = 0x28;                                                   // READ (10) in 6 bytes
  CHECK (Run (Cdb, 6, TRUE, 0, Buf, 0) == EFI_SUCCESS);
  CHECK (H.Csw[12] == 1);
  TestDiskFree (&D, &U);
}

static void
ReadsAndWrites (UINT32 BlockSize, UINT32 MaxPacket)
{
  static CONST UINT32  Sizes[] = { 1, 2, 3, 7, 8, 15, 16, 17, 32, 33, 64, 127, 128, 129, 240, 256, 500, 512, 513, 1000, 1024 };
  UINT8                Cdb[16];
  UINT32               i, n, k, Bytes;

  Setup (BlockSize, 4096, 0, 4096, MaxPacket);
  for (i = 0; i < sizeof (Sizes) / sizeof (Sizes[0]); i++) {
    n     = Sizes[i];
    Bytes = n * BlockSize;
    if (Bytes > sizeof (Buf)) {
      break;
    }

    Rw10 (Cdb, 0x28, 5 + i, n);
    memset (Buf, 0xEE, Bytes);
    CHECK (Run (Cdb, 10, TRUE, Bytes, Buf, 0) == EFI_SUCCESS);
    PASSED (0);
    CHECK (memcmp (Buf, D.Data + (5 + i) * BlockSize, Bytes) == 0);

    for (k = 0; k < Bytes; k++) {
      Buf[k] = (UINT8)(k * 31 + i + (k >> 10));
    }

    memcpy (Copy, D.Data + (3000 + n) * BlockSize, BlockSize);
    Rw10 (Cdb, 0x2A, 3000, n);
    CHECK (Run (Cdb, 10, FALSE, Bytes, Buf, Bytes) == EFI_SUCCESS);
    PASSED (0);
    CHECK (H.OutSent == Bytes && H.HaltsOut == 0);
    CHECK (memcmp (Buf, D.Data + 3000 * BlockSize, Bytes) == 0);
    CHECK (memcmp (Copy, D.Data + (3000 + n) * BlockSize, BlockSize) == 0);   // and nothing after
  }

  CHECK (D.Flushes == 0 && U.Dirty);

  memset (Cdb, 0, 16);
  Cdb[0] = 0x35;                                                   // SYNCHRONIZE CACHE
  CHECK (Run (Cdb, 10, FALSE, 0, NULL, 0) == EFI_SUCCESS);
  PASSED (0);
  CHECK (D.Flushes == 1 && !U.Dirty);

  Rw10 (Cdb, 0x2A, 0, 1);
  Cdb[1] = 8;                                                      // FUA
  CHECK (Run (Cdb, 10, FALSE, BlockSize, Buf, BlockSize) == EFI_SUCCESS);
  PASSED (0);
  CHECK (D.Flushes == 2);

  D.FailFlush = TRUE;
  Cdb[1]      = 0;
  CHECK (Run (Cdb, 10, FALSE, BlockSize, Buf, BlockSize) == EFI_SUCCESS);
  PASSED (0);
  memset (Cdb, 0, 16);
  Cdb[0] = 0x35;
  CHECK (Run (Cdb, 10, FALSE, 0, NULL, 0) == EFI_SUCCESS);
  FAILED (0);                                                      // a failed flush is said
  Sense (3, 0x0C, 0);
  D.FailFlush = FALSE;

  Rw10 (Cdb, 0x2F, 0, 300);                                        // VERIFY
  CHECK (Run (Cdb, 10, FALSE, 0, NULL, 0) == EFI_SUCCESS);
  PASSED (0);
  D.FailLba = 299;
  CHECK (Run (Cdb, 10, FALSE, 0, NULL, 0) == EFI_SUCCESS);
  FAILED (0);
  Sense (3, 0x11, 0);
  TestDiskFree (&D, &U);
}

static void
OutOfRange (void)
{
  UINT8   Cdb[16];
  UINT8   Ops[] = { 0x28, 0x2A };
  UINT32  i;

  Setup (512, 2048, 0, 2048, 512);
  for (i = 0; i < 2; i++) {
    BOOLEAN  In = i == 0;

    Rw10 (Cdb, Ops[i], 2047, 1);                                   // the last block
    CHECK (Run (Cdb, 10, In, 512, Buf, 512) == EFI_SUCCESS);
    PASSED (0);
    Rw10 (Cdb, Ops[i], 2047, 2);                                   // one past it
    CHECK (Run (Cdb, 10, In, 1024, Buf, 1024) == EFI_SUCCESS);
    FAILED (1024);
    Sense (5, 0x21, 0);
    Rw10 (Cdb, Ops[i], 2048, 1);
    CHECK (Run (Cdb, 10, In, 512, Buf, 512) == EFI_SUCCESS);
    FAILED (512);
    Rw10 (Cdb, Ops[i], 0xFFFFFFFF, 0xFFFF);
    CHECK (Run (Cdb, 10, In, 0xFFFF * 512, Buf, 0xFFFF * 512) == EFI_SUCCESS);
    FAILED (0xFFFF * 512);
    Rw16 (Cdb, In ? 0x88 : 0x8A, ~0ull, 0xFFFFFFFF);               // would wrap around
    CHECK (Run (Cdb, 16, In, 512, Buf, 512) == EFI_SUCCESS);
    FAILED (512);
    Sense (5, 0x21, 0);
    Rw16 (Cdb, In ? 0x88 : 0x8A, 1, 0xFFFFFFFF);
    CHECK (Run (Cdb, 16, In, 512, Buf, 512) == EFI_SUCCESS);
    FAILED (512);
  }

  CHECK (D.Reads == 1 && D.Writes == 1);

  U.Backend.ReadOnly = TRUE;
  memcpy (Copy, D.Data, 2048 * 512);
  Rw10 (Cdb, 0x2A, 0, 8);
  CHECK (Run (Cdb, 10, FALSE, 4096, Buf, 4096) == EFI_SUCCESS);
  FAILED (4096);
  CHECK (H.HaltsOut == 1 && D.Writes == 1);
  Sense (7, 0x27, 0);
  CHECK (memcmp (Copy, D.Data, 2048 * 512) == 0);
  TestDiskFree (&D, &U);
}

/* The thirteen cases of the specification, 6.7 */
static void
ThirteenCases (UINT32 Mps)
{
  UINT8  Cdb[16], Tur[16] = { 0 };

  Setup (512, 2048, 0, 2048, Mps);
  memcpy (Copy, D.Data, 2048 * 512);
  memset (Buf, 0x55, sizeof (Buf));

  CHECK (Run (Tur, 6, FALSE, 0, NULL, 0) == EFI_SUCCESS);          // 1 Hn = Dn
  PASSED (0);
  Rw10 (Cdb, 0x28, 0, 4);
  CHECK (Run (Cdb, 10, TRUE, 0, Buf, 0) == EFI_SUCCESS);           // 2 Hn < Di
  PHASE (0);
  Rw10 (Cdb, 0x2A, 0, 4);
  CHECK (Run (Cdb, 10, FALSE, 0, NULL, 0) == EFI_SUCCESS);         // 3 Hn < Do
  PHASE (0);
  CHECK (Run (Tur, 6, TRUE, 512, Buf, 0) == EFI_SUCCESS);          // 4 Hi > Dn
  PASSED (512);
  CHECK (H.HaltsIn == 1);
  Rw10 (Cdb, 0x28, 0, 4);
  CHECK (Run (Cdb, 10, TRUE, 8192, Buf, 0) == EFI_SUCCESS);        // 5 Hi > Di
  PASSED (8192 - 2048);
  CHECK (H.HaltsIn == 1 && memcmp (Buf, D.Data, 2048) == 0);
  CHECK (Run (Cdb, 10, TRUE, 2048, Buf, 0) == EFI_SUCCESS);        // 6 Hi = Di
  PASSED (0);
  CHECK (Run (Cdb, 10, TRUE, 1024, Buf, 0) == EFI_SUCCESS);        // 7 Hi < Di
  PHASE (1024);
  Rw10 (Cdb, 0x2A, 0, 4);
  CHECK (Run (Cdb, 10, TRUE, 2048, Buf, 0) == EFI_SUCCESS);        // 8 Hi <> Do
  PHASE (2048);
  CHECK (Run (Tur, 6, FALSE, 512, Buf, 512) == EFI_SUCCESS);       // 9 Ho > Dn
  PASSED (512);
  CHECK (H.HaltsOut == 1);
  Rw10 (Cdb, 0x28, 0, 4);
  CHECK (Run (Cdb, 10, FALSE, 2048, Buf, 2048) == EFI_SUCCESS);    // 10 Ho <> Di
  PHASE (2048);
  Rw10 (Cdb, 0x2A, 0, 4);
  CHECK (Run (Cdb, 10, FALSE, 1024, Buf, 1024) == EFI_SUCCESS);    // 13 Ho < Do
  PHASE (1024);
  CHECK (memcmp (Copy, D.Data, 2048 * 512) == 0);                  // nothing written so far
  memset (Buf, 0xA5, 8192);
  CHECK (Run (Cdb, 10, FALSE, 8192, Buf, 8192) == EFI_SUCCESS);    // 11 Ho > Do
  PASSED (8192 - 2048);
  CHECK (H.HaltsOut == 1);
  CHECK (memcmp (Buf, D.Data, 2048) == 0 && memcmp (Copy + 2048, D.Data + 2048, 2044 * 512) == 0);
  CHECK (Run (Cdb, 10, FALSE, 2048, Buf, 2048) == EFI_SUCCESS);    // 12 Ho = Do
  PASSED (0);

  Rw10 (Cdb, 0x2A, 10, 1);                                         // 11, all of it in one packet
  memcpy (Copy, D.Data + 11 * 512, 512);
  CHECK (Run (Cdb, 10, FALSE, 1024, Buf, 1024) == EFI_SUCCESS);
  PASSED (512);
  CHECK (H.HaltsOut == ((Mps == 1024) ? 0 : 1));
  CHECK (memcmp (Copy, D.Data + 11 * 512, 512) == 0);
  TestDiskFree (&D, &U);
}

static void
BadCommandBlocks (void)
{
  UINT32  i;
  UINT8   Tur[16] = { 0 };

  Setup (512, 2048, 0, 2048, 512);
  for (i = 0; i < 7; i++) {
    memset (&H, 0, sizeof (H));
    MakeCbw (H.Cbw, 1, 0, FALSE, Tur, 6);
    H.CbwLength  = CBW_LENGTH;
    H.CbwPending = TRUE;
    switch (i) {
      case 0: H.Cbw[0]    = 'X'; break;
      case 1: H.CbwLength = 30; break;
      case 2: H.CbwLength = 32; break;
      case 3: H.CbwLength = 0; break;
      case 4: H.Cbw[13]   = 1; break;                              // no such LUN
      case 5: H.Cbw[14]   = 0; break;
      case 6: H.Cbw[14]   = 17; break;
    }

    CHECK (UsbDiskServeOne (&U) == EFI_ABORTED && H.Wedged && !H.GotCsw);
  }

  CHECK (U.Commands == 0);
  CHECK (Run (Tur, 6, FALSE, 0, NULL, 0) == EFI_SUCCESS);
  PASSED (0);
  TestDiskFree (&D, &U);
}

static void
ShortData (void)
{
  UINT8  Cdb[16];

  Setup (512, 2048, 0, 2048, 512);
  memset (Buf, 0x77, sizeof (Buf));
  memcpy (Copy, D.Data, 2048 * 512);

  Rw10 (Cdb, 0x2A, 100, 512);                                      // 256 KiB, the host ends after 200 KiB + 300
  CHECK (Run (Cdb, 10, FALSE, 512 * 512, Buf, 200 * 1024 + 300) == EFI_SUCCESS);
  FAILED (512 * 512 - 200 * 1024);
  CHECK (H.HaltsOut == 0);
  Sense (0xB, 0x4B, 0);
  CHECK (memcmp (Buf, D.Data + 100 * 512, 200 * 1024) == 0);
  CHECK (memcmp (Copy + 500 * 512, D.Data + 500 * 512, 1548 * 512) == 0);

  CHECK (Run (Cdb, 10, FALSE, 512 * 512, Buf, 100) == EFI_SUCCESS);
  FAILED (512 * 512);
  TestDiskFree (&D, &U);
}

static void
DiskErrors (void)
{
  UINT8  Cdb[16] = { 0x03, 0, 0, 0, 18 };
  UINT8  S[18];

  Setup (512, 8192, 0, 8192, 512);
  D.FailLba = 1300;
  Rw10 (Cdb, 0x28, 1000, 1000);
  CHECK (Run (Cdb, 10, TRUE, 1000 * 512, Buf, 0) == EFI_SUCCESS);
  FAILED (1000 * 512 - 256 * 512);                                 // the first chunk was good
  CHECK (H.HaltsIn == 1 && H.InLength == 256 * 512);
  CHECK (memcmp (Buf, D.Data + 1000 * 512, 256 * 512) == 0);
  memset (Cdb, 0, 16);
  Cdb[0] = 3;
  Cdb[4] = 18;
  CHECK (Run (Cdb, 6, TRUE, 18, S, 0) == EFI_SUCCESS);
  CHECK (S[0] == 0xF0 && S[2] == 3 && S[12] == 0x11 && Get32 (S + 3) == 1256);

  Rw10 (Cdb, 0x2A, 1000, 1000);
  CHECK (Run (Cdb, 10, FALSE, 1000 * 512, Buf, 1000 * 512) == EFI_SUCCESS);
  FAILED (1000 * 512 - 256 * 512);
  CHECK (H.HaltsOut == 1);
  Sense (3, 0x0C, 0);

  Rw10 (Cdb, 0x2A, 1300, 1);                                       // no data left to refuse
  CHECK (Run (Cdb, 10, FALSE, 512, Buf, 512) == EFI_SUCCESS);
  FAILED (512);
  CHECK (H.HaltsOut == 0 && U.DiskErrors == 3);
  TestDiskFree (&D, &U);
}

static void
ResetInTheMiddle (void)
{
  UINT8   Cdb[16], Tur[16] = { 0 };
  UINT32  n;

  Setup (512, 8192, 0, 8192, 512);
  for (n = 1; n < 20; n++) {
    BOOLEAN  Done;

    memset (Buf, (int)n, sizeof (Buf));
    memcpy (Copy, D.Data, 8192 * 512);
    Rw10 (Cdb, 0x2A, 64, 1024);
    H.ResetAfter = n;
    Done         = Run (Cdb, 10, FALSE, 1024 * 512, Buf, 1024 * 512) == EFI_SUCCESS;
    H.ResetAfter = 0;
    //
    // Whole chunks, in order, or nothing.
    //
    {
      UINT32  Lba = 64;

      while (Lba < 64 + 1024 && memcmp (D.Data + Lba * 512, Buf, 256 * 512) == 0) {
        Lba += 256;
      }

      CHECK (!Done || Lba == 64 + 1024);
      CHECK (memcmp (D.Data + Lba * 512, Copy + Lba * 512, (8192 - Lba) * 512) == 0);
    }
    UsbDiskReset (&U);
    CHECK (Run (Tur, 6, FALSE, 0, NULL, 0) == EFI_SUCCESS);
    PASSED (0);

    Rw10 (Cdb, 0x28, 64, 1024);
    H.ResetAfter = n;
    Run (Cdb, 10, TRUE, 1024 * 512, Buf, 0);
    H.ResetAfter = 0;
    CHECK (Run (Tur, 6, FALSE, 0, NULL, 0) == EFI_SUCCESS);
    PASSED (0);
  }

  TestDiskFree (&D, &U);
}

static void
Eject (void)
{
  UINT8  Cdb[16] = { 0 }, Tur[16] = { 0 };

  Setup (512, 2048, 0, 2048, 512);
  Rw10 (Cdb, 0x2A, 0, 1);
  CHECK (Run (Cdb, 10, FALSE, 512, Buf, 512) == EFI_SUCCESS);

  memset (Cdb, 0, 16);
  Cdb[0] = 0x1E;
  Cdb[4] = 1;
  CHECK (Run (Cdb, 6, FALSE, 0, NULL, 0) == EFI_SUCCESS);
  Cdb[0] = 0x1B;
  Cdb[4] = 2;
  CHECK (Run (Cdb, 6, FALSE, 0, NULL, 0) == EFI_SUCCESS);
  FAILED (0);
  Sense (5, 0x53, 2);
  CHECK (!U.Ejected && U.Dirty);

  Cdb[0] = 0x1E;
  Cdb[4] = 0;
  CHECK (Run (Cdb, 6, FALSE, 0, NULL, 0) == EFI_SUCCESS);
  Cdb[0]      = 0x1B;
  Cdb[4]      = 2;
  D.FailFlush = TRUE;
  CHECK (Run (Cdb, 6, FALSE, 0, NULL, 0) == EFI_SUCCESS);          // not safe: not ejected
  FAILED (0);
  CHECK (!U.Ejected);
  D.FailFlush = FALSE;
  CHECK (Run (Cdb, 6, FALSE, 0, NULL, 0) == EFI_SUCCESS);
  PASSED (0);
  CHECK (U.Ejected && !U.Dirty && D.Flushes == 2);

  CHECK (Run (Tur, 6, FALSE, 0, NULL, 0) == EFI_SUCCESS);
  FAILED (0);
  Sense (2, 0x3A, 0);
  Rw10 (Cdb, 0x2A, 0, 1);
  CHECK (Run (Cdb, 10, FALSE, 512, Buf, 512) == EFI_SUCCESS);
  FAILED (512);
  TestDiskFree (&D, &U);
}

//
// docs/USB-DISK-AUTO.md: the place at 0x7000, and what the host cannot write
//
static UINT32      InfoReads, CommandWrites;
static EFI_STATUS  CommandAnswer;

static EFI_STATUS
PlaceInfo (VOID *C, VOID *Buffer)
{
  (void)C;
  InfoReads++;
  U.Backend.Locked = FALSE;                           // as Session.c
  memset (Buffer, 0xA5, USB_DISK_PLACE_SIZE);
  return EFI_SUCCESS;
}

static EFI_STATUS
PlaceCommand (VOID *C, CONST VOID *Buffer)
{
  (void)C;
  CommandWrites++;
  return ((CONST UINT8 *)Buffer)[0] == 'C' ? CommandAnswer : EFI_NOT_FOUND;
}

static void
Place (UINT32 BlockSize)
{
  UINT8   Cdb[16], Was[4096];
  UINT32  At = 0x7000 / BlockSize, Count = 4096 / BlockSize, Bs = BlockSize, i;

  Setup (Bs, 4096, 0, 4096, 1024);
  U.Backend.Info     = PlaceInfo;
  U.Backend.Command  = PlaceCommand;
  InfoReads          = CommandWrites = 0;
  CommandAnswer      = EFI_SUCCESS;
  memcpy (Was, D.Data + 0x7000, 4096);
  memset (Copy, 0xA5, 4096);

  Rw10 (Cdb, 0x28, At, Count);                        // exactly it: the answer, twice
  for (i = 0; i < 2; i++) {
    CHECK (Run (Cdb, 10, TRUE, 4096, Buf, 0) == EFI_SUCCESS);
    PASSED (0);
    CHECK (memcmp (Buf, Copy, 4096) == 0 && InfoReads == i + 1 && D.Reads == 0);
  }

  Rw10 (Cdb, 0x28, 0, At + 2 * Count);                // around it: the disk
  CHECK (Run (Cdb, 10, TRUE, (At + 2 * Count) * Bs, Buf, 0) == EFI_SUCCESS);
  CHECK (memcmp (Buf, D.Data, (At + 2 * Count) * Bs) == 0);
  Rw10 (Cdb, 0x28, At - Count, Count);                // a copy in steps of 4 KiB: the disk
  CHECK (Run (Cdb, 10, TRUE, 4096, Buf, 0) == EFI_SUCCESS);
  Rw10 (Cdb, 0x28, At, Count);
  CHECK (Run (Cdb, 10, TRUE, 4096, Buf, 0) == EFI_SUCCESS);
  CHECK (memcmp (Buf, Was, 4096) == 0 && InfoReads == 2);
  Rw10 (Cdb, 0x28, At, Count + 1);
  CHECK (Run (Cdb, 10, TRUE, 4096 + Bs, Buf, 0) == EFI_SUCCESS);
  CHECK (memcmp (Buf, D.Data + 0x7000, 4096 + Bs) == 0 && InfoReads == 2);

  memset (Buf, 'x', 4096);                            // no command: an ordinary write
  Rw10 (Cdb, 0x2A, At, Count);
  CHECK (Run (Cdb, 10, FALSE, 4096, Buf, 4096) == EFI_SUCCESS);
  PASSED (0);
  CHECK (CommandWrites == 1 && memcmp (D.Data + 0x7000, Buf, 4096) == 0);

  //
  // The same with the place, and more, protected
  //
  memcpy (D.Data + 0x7000, Was, 4096);
  U.Backend.RegionCount     = 2;
  U.Backend.Region[0].First = 0x5000 / Bs;
  U.Backend.Region[0].End   = 0x10000 / Bs;
  U.Backend.Region[1].First = 0x20000 / Bs;
  U.Backend.Region[1].End   = 0x40000 / Bs;
  memcpy (Copy, D.Data, 0x80000);
  D.Writes = 0;
  CHECK (Run (Cdb, 10, FALSE, 4096, Buf, 4096) == EFI_SUCCESS);
  FAILED (4096);
  Sense (7, 0x27, 0);
  CHECK (CommandWrites == 2);

  static CONST struct { UINT32 First, Bytes; BOOLEAN Ok; } W[] = {
    { 0x5000, 0x1000, FALSE }, { 0x4000, 0x2000, FALSE }, { 0xF000, 0x1000, FALSE }, { 0xF000, 0x2000, FALSE },
    { 0x0000, 0x80000, FALSE }, { 0x10000, 0x11000, FALSE }, { 0x3F000, 0x1000, FALSE }, { 0x6000, 0x2000, FALSE },
    { 0x0000, 0x5000, TRUE }, { 0x10000, 0x10000, TRUE }, { 0x40000, 0x1000, TRUE }, { 0x4000, 0x1000, TRUE }
  };

  for (i = 0; i < sizeof (W) / sizeof (W[0]); i++) {
    UINT32  Writes = D.Writes;

    Rw10 (Cdb, 0x2A, W[i].First / Bs, W[i].Bytes / Bs);
    CHECK (Run (Cdb, 10, FALSE, W[i].Bytes, Buf, W[i].Bytes) == EFI_SUCCESS);
    if (W[i].Ok) {
      PASSED (0);
      CHECK (memcmp (D.Data + W[i].First, Buf, W[i].Bytes) == 0);
    } else {
      FAILED (W[i].Bytes);
      Sense (7, 0x27, 0);
      CHECK (D.Writes == Writes);
    }
  }

  CHECK (memcmp (D.Data + 0x5000, Copy + 0x5000, 0xB000) == 0 && memcmp (D.Data + 0x20000, Copy + 0x20000, 0x20000) == 0);

  //
  // Commands.  Half of one is none; one whose flush fails does not end it.
  //
  memset (Buf, 'C', 4096);
  Rw10 (Cdb, 0x2A, At, Count);
  CHECK (Run (Cdb, 10, FALSE, 4096, Buf, 2048 + 512) == EFI_SUCCESS);
  CHECK (H.Csw[12] == 1 && CommandWrites == 2 && !U.Ejected);
  CommandAnswer = EFI_DEVICE_ERROR;
  CHECK (Run (Cdb, 10, FALSE, 4096, Buf, 4096) == EFI_SUCCESS);
  CHECK (H.Csw[12] == 1 && CommandWrites == 3 && !U.Ejected);
  Sense (3, 0x0C, 0);
  U.Backend.ReadOnly = TRUE;                          // a read-only disk takes none
  CommandAnswer      = EFI_SUCCESS;
  CHECK (Run (Cdb, 10, FALSE, 4096, Buf, 4096) == EFI_SUCCESS);
  FAILED (4096);
  CHECK (CommandWrites == 3 && !U.Ejected);
  U.Backend.ReadOnly = FALSE;
  CHECK (Run (Cdb, 10, FALSE, 4096, Buf, 4096) == EFI_SUCCESS);
  PASSED (0);
  CHECK (CommandWrites == 4 && U.Ejected);
  CHECK (memcmp (D.Data + 0x7000, Was, 4096) == 0);
  TestDiskFree (&D, &U);
}

//
// A session an installer asked for, before the installer is there: a PC that
// mounts what it finds changes nothing.
//
static void
Locked (void)
{
  UINT8   Cdb[16];
  UINT32  Writes;

  Setup (512, 4096, 0, 4096, 1024);
  U.Backend.Info    = PlaceInfo;
  U.Backend.Command = PlaceCommand;
  U.Backend.Locked  = TRUE;
  CommandAnswer     = EFI_SUCCESS;
  Writes            = D.Writes;
  memset (Buf, 'x', 4096);

  Rw10 (Cdb, 0x2A, 0, 8);
  CHECK (Run (Cdb, 10, FALSE, 4096, Buf, 4096) == EFI_SUCCESS);
  FAILED (4096);
  Sense (7, 0x27, 0);
  Rw10 (Cdb, 0x2A, 56, 8);                            // the place, no command
  CHECK (Run (Cdb, 10, FALSE, 4096, Buf, 4096) == EFI_SUCCESS);
  FAILED (4096);
  Sense (7, 0x27, 0);
  Rw10 (Cdb, 0x28, 0, 8);                             // reading is free, and unlocks nothing
  CHECK (Run (Cdb, 10, TRUE, 4096, Copy, 0) == EFI_SUCCESS);
  PASSED (0);
  CHECK (U.Backend.Locked && D.Writes == Writes);

  Rw10 (Cdb, 0x28, 56, 8);
  CHECK (Run (Cdb, 10, TRUE, 4096, Copy, 0) == EFI_SUCCESS);
  PASSED (0);
  memset (Buf, 'x', 4096);
  Rw10 (Cdb, 0x2A, 0, 8);
  CHECK (Run (Cdb, 10, FALSE, 4096, Buf, 4096) == EFI_SUCCESS);
  PASSED (0);
  CHECK (memcmp (D.Data, Buf, 4096) == 0);
  TestDiskFree (&D, &U);
}

static void
BigDisk (void)
{
  UINT64  Blocks = 9000000000ull;                                  // 4.6 TB of 512
  UINT8   Cdb[16] = { 0 };

  Setup (512, Blocks, Blocks - 1024, 1024, 1024);
  Cdb[0] = 0x25;
  CHECK (Run (Cdb, 10, TRUE, 8, Buf, 0) == EFI_SUCCESS);
  CHECK (Get32 (Buf) == 0xFFFFFFFF);
  memset (Cdb, 0, 16);
  Cdb[0]  = 0x9E;
  Cdb[1]  = 0x10;
  Cdb[13] = 32;
  CHECK (Run (Cdb, 16, TRUE, 32, Buf, 0) == EFI_SUCCESS);
  PASSED (0);
  CHECK (((UINT64)Get32 (Buf) << 32 | Get32 (Buf + 4)) == Blocks - 1 && Get32 (Buf + 8) == 512);

  Rw16 (Cdb, 0x88, Blocks - 600, 600);
  CHECK (Run (Cdb, 16, TRUE, 600 * 512, Buf, 0) == EFI_SUCCESS);
  PASSED (0);
  CHECK (memcmp (Buf, D.Data + 424 * 512, 600 * 512) == 0);
  Rw16 (Cdb, 0x8A, Blocks - 1, 1);
  CHECK (Run (Cdb, 16, FALSE, 512, Buf, 512) == EFI_SUCCESS);
  PASSED (0);
  CHECK (memcmp (Buf, D.Data + 1023 * 512, 512) == 0);
  Rw16 (Cdb, 0x8A, Blocks - 1, 2);
  CHECK (Run (Cdb, 16, FALSE, 1024, Buf, 1024) == EFI_SUCCESS);
  FAILED (1024);
  Sense (5, 0x21, 0);
  TestDiskFree (&D, &U);

  Setup (4096, 1000, 0, 1000, 1024);                               // 4096-byte sectors
  memset (Cdb, 0, 16);
  Cdb[0] = 0x25;
  CHECK (Run (Cdb, 10, TRUE, 8, Buf, 0) == EFI_SUCCESS);
  CHECK (Get32 (Buf) == 999 && Get32 (Buf + 4) == 4096);
  TestDiskFree (&D, &U);
}

static USB_REPLY
Ask (USB_FUNCTION *F, UINT8 Type, UINT8 Request, UINT16 Value, UINT16 Index, UINT16 Length)
{
  USB_SETUP_PACKET  S = { Type, Request, Value, Index, Length };
  USB_REPLY         R;

  UsbFunctionSetup (F, &S, &R);
  CHECK (R.Length <= MAX (Length, 0) || R.Action == UsbActionReceive);
  return R;
}

static void
ControlRequests (void)
{
  USB_FUNCTION  F = { .VendorId = 0x1209, .ProductId = 1, .Manufacturer = "Rockchip", .Product = "USB Disk eMMC", .Serial = "0123456789ABCDEF" };
  USB_REPLY     R;
  UINT32        n;
  char          Long[80];

  F.Speed             = UsbSpeedSuper;
  F.SuperSpeedCapable = TRUE;
  R = Ask (&F, 0x80, 6, 0x0100, 0, 64);
  CHECK (R.Action == UsbActionData && R.Length == 18 && R.Buffer[3] == 3 && R.Buffer[7] == 9);
  R = Ask (&F, 0x80, 6, 0x0200, 0, 9);
  CHECK (R.Length == 9 && R.Buffer[2] == 44);
  R = Ask (&F, 0x80, 6, 0x0200, 0, 255);
  CHECK (R.Length == 44);
  for (n = 0; n < R.Length; n += R.Buffer[n]) {
    CHECK (R.Buffer[n] != 0);
  }

  CHECK (n == 44 && R.Buffer[18 + 5] == 4 && R.Buffer[25 + 1] == 48 && R.Buffer[25 + 2] == 15);
  R = Ask (&F, 0x80, 6, 0x0F00, 0, 255);
  CHECK (R.Length == 22 && R.Buffer[2] == 22 && R.Buffer[5 + 7 + 4] == 0x0E);
  CHECK (Ask (&F, 0x80, 6, 0x0600, 0, 10).Action == UsbActionStall);
  R = Ask (&F, 0, 48, 0, 0, 6);
  CHECK (R.Action == UsbActionReceive);
  CHECK (Ask (&F, 0, 49, 40, 0, 0).Action == UsbActionStatus);
  CHECK (Ask (&F, 0, 3, 48, 0, 0).Action == UsbActionStall);       // U1_ENABLE

  F.Speed = UsbSpeedHigh;
  R = Ask (&F, 0x80, 6, 0x0100, 0, 18);
  CHECK (R.Buffer[2] == 0x10 && R.Buffer[3] == 2 && R.Buffer[7] == 64);
  R = Ask (&F, 0x80, 6, 0x0200, 0, 255);
  CHECK (R.Length == 32 && R.Buffer[2] == 32 && R.Buffer[23] == 2);
  R = Ask (&F, 0x80, 6, 0x0700, 0, 255);
  CHECK (R.Length == 32 && R.Buffer[1] == 7 && R.Buffer[22] == 64);
  CHECK (Ask (&F, 0x80, 6, 0x0600, 0, 10).Length == 10);
  CHECK (Ask (&F, 0, 48, 0, 0, 6).Action == UsbActionStall);
  F.SuperSpeedCapable = FALSE;
  CHECK (Ask (&F, 0x80, 6, 0x0F00, 0, 255).Action == UsbActionStall);
  CHECK (Ask (&F, 0x80, 6, 0x0100, 0, 18).Buffer[2] == 0);
  CHECK (Ask (&F, 0x80, 6, 0x03EE, 0, 18).Action == UsbActionStall);

  F.Product = Long;                                                // never a full last packet
  for (n = 0; n < 79; n++) {
    memset (Long, 'x', n);
    Long[n] = 0;
    R       = Ask (&F, 0x80, 6, 0x0302, 0x409, 255);
    CHECK (R.Length % 64 != 0 && R.Buffer[0] == R.Length);
  }

  CHECK (Ask (&F, 0xA1, 0xFE, 0, 0, 1).Action == UsbActionStall);  // not configured
  CHECK (Ask (&F, 0, 9, 2, 0, 0).Action == UsbActionStall);
  CHECK (Ask (&F, 0, 9, 1, 0, 0).Action == UsbActionSetConfiguration && F.Configuration == 1);
  R = Ask (&F, 0xA1, 0xFE, 0, 0, 1);
  CHECK (R.Length == 1 && R.Buffer[0] == 0);

  CHECK (Ask (&F, 2, 3, 0, 0x81, 0).Action == UsbActionSetHalt && F.Halted[1] && !F.Halted[0]);
  CHECK (Ask (&F, 0x82, 0, 0, 0x81, 2).Buffer[0] == 1);
  R = Ask (&F, 2, 1, 0, 0x81, 0);
  CHECK (R.Action == UsbActionClearHalt && R.Value == 1 && !F.Halted[1]);
  CHECK (Ask (&F, 2, 1, 0, 0x82, 0).Action == UsbActionStall);

  F.Halted[0] = F.Halted[1] = F.Wedged = TRUE;                     // wedged: only a reset helps
  CHECK (Ask (&F, 2, 1, 0, 0x81, 0).Action == UsbActionStatus && F.Halted[1]);
  CHECK (Ask (&F, 0x21, 0xFF, 0, 0, 0).Action == UsbActionBulkOnlyReset && F.Halted[1]);
  CHECK (Ask (&F, 2, 1, 0, 0x81, 0).Action == UsbActionClearHalt && !F.Halted[1] && F.Halted[0]);
}

/* Random command blocks: no crash, no access outside the disk, a sane residue. */
static void
Fuzz (void)
{
  UINT32  n, i, Length;
  UINT8   Cdb[16];
  static CONST UINT8  Ops[] = {
    0, 3, 8, 0xA, 0x12, 0x15, 0x1A, 0x1B, 0x1E, 0x23, 0x25, 0x28, 0x2A, 0x2F, 0x35, 0x5A, 0x88, 0x8A, 0x8F, 0x91, 0x9E, 0xA0, 0xA8, 0xAA
  };

  srand (1);
  Setup (512, 2048, 0, 2048, 512);
  for (n = 0; n < 200000; n++) {
    BOOLEAN  In = rand () & 1;

    for (i = 0; i < 16; i++) {
      Cdb[i] = (rand () & 3) ? 0 : (UINT8)rand ();
    }

    Cdb[0]    = (rand () % 20 == 0) ? (UINT8)rand () : Ops[rand () % sizeof (Ops)];
    Length    = (rand () & 1) ? (UINT32)(rand () % 5) * 512 : (UINT32)rand () % 100000;
    U.Ejected = FALSE;
    CHECK (Run (Cdb, 1 + rand () % 16, In, Length, Buf, In ? 0 : ((rand () % 8 || Length == 0) ? Length : 1 + (UINT32)rand () % Length)) == EFI_SUCCESS);
    CHECK (Residue () <= Length && H.Csw[12] <= 2);
    if (In) {
      CHECK (H.InLength == Length - Residue ());
    }
  }

  TestDiskFree (&D, &U);
}

static void
Watch (void)
{
  LINK_WATCH  W;
  UINT32      n;

  LinkWatchStart (&W, 0);
  CHECK (LinkWatchCheck (&W, 5000, FALSE, FALSE, 0, 0) == LinkWatchKeep);   // no cable: wait for ever
  CHECK (LinkWatchCheck (&W, 500000, FALSE, FALSE, 0, 0) == LinkWatchKeep);
  CHECK (LinkWatchCheck (&W, 500100, TRUE, FALSE, 0, 0) == LinkWatchKeep);  // plugged in
  CHECK (LinkWatchCheck (&W, 505000, TRUE, FALSE, 3, 0) == LinkWatchKeep);
  CHECK (LinkWatchCheck (&W, 513000, TRUE, FALSE, 3, 0) == LinkWatchHighSpeed);

  LinkWatchStart (&W, 0);
  CHECK (LinkWatchCheck (&W, 0, TRUE, FALSE, 0, 0) == LinkWatchKeep);
  CHECK (LinkWatchCheck (&W, 1000, TRUE, TRUE, 2, 0) == LinkWatchKeep);     // configured
  CHECK (LinkWatchCheck (&W, 99000, TRUE, TRUE, 2, 0) == LinkWatchKeep);    // and stays
  for (n = 1; n <= 3; n++) {
    CHECK (LinkWatchCheck (&W, 99000 + n * 1000, TRUE, TRUE, 2 + n, n) == LinkWatchKeep);
  }

  CHECK (LinkWatchCheck (&W, 104000, TRUE, TRUE, 6, 4) == LinkWatchHighSpeed);  // drops again and again
}

int
main (void)
{
  Name ();
  SmallCommands ();
  ReadsAndWrites (512, 512);
  ReadsAndWrites (512, 1024);
  ReadsAndWrites (512, 64);
  ReadsAndWrites (4096, 512);
  ReadsAndWrites (4096, 1024);
  OutOfRange ();
  ThirteenCases (512);
  ThirteenCases (1024);
  ThirteenCases (64);
  BadCommandBlocks ();
  ShortData ();
  DiskErrors ();
  ResetInTheMiddle ();
  Eject ();
  Place (512);
  Place (4096);
  Locked ();
  BigDisk ();
  ControlRequests ();
  Fuzz ();
  Watch ();
  printf ("bulk-only-host: all passed\n");
  return 0;
}
