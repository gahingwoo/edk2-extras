/** @file
 *
 *  The DWC3 driver over a model of the controller, with a PC on the other
 *  end: enumeration at each speed, reads and writes, a halted pipe, a bad
 *  command block and reset recovery, a bus reset and a pulled cable in the
 *  middle of a write.
 *
 *  The model checks how the driver uses the controller (whole packets,
 *  configured endpoints, no transfer started twice).  It was written from
 *  the same understanding of the controller as the driver, so it finds
 *  mistakes in the logic, not in that understanding: only a board does.
 *
 *  Driver and PC run as two contexts.  The driver polls for events; when
 *  there is none, the PC goes on.
 *
 *  Copyright (c) 2026, Jiaxing Hu <gahing@gahingwoo.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#include <ucontext.h>
#include "TestDisk.h"
#include "Dwc3Device.h"

#define BASE  0x23000000u

static UINT32      Regs[0xD000 / 4];
static ucontext_t  DriverCtx, HostCtx;
static BOOLEAN     HostDone, InHost;

typedef struct {
  DWC3_TRB   *Trb;                            // the active transfer
  UINT8      Resource;
  BOOLEAN    Configured, Halted;
  UINT32     Mps, Seq, Taken;
} MODEL_EP;

static MODEL_EP  M[4];
static UINT32    EventWrite, EventsPending;   // bytes
static UINT8     NextResource;

#define REG(o)  Regs[(o) / 4]

static void
PushEvent (UINT32 Event)
{
  UINT32  *Buffer = (UINT32 *)(UINTN)((UINT64)REG (0xC404) << 32 | REG (0xC400));

  CHECK (EventsPending < SIZE_4KB);
  Buffer[EventWrite / 4] = Event;
  EventWrite             = (EventWrite + 4) % SIZE_4KB;
  EventsPending         += 4;
}

static void DeviceEv (UINT32 Type, UINT32 Info) { PushEvent (1 | Type << 8 | Info << 16); }
static void EpEv (UINT32 Ep, UINT32 Type, UINT32 Status) { PushEvent (Ep << 1 | Type << 6 | Status << 12); }

static void
DoCommand (UINT32 Ep, UINT32 Cmd)
{
  UINT32    Par0 = REG (0xC808 + 0x10 * Ep), Par1 = REG (0xC804 + 0x10 * Ep), Answer = 0;
  MODEL_EP  *E = &M[Ep];

  CHECK (Ep < 4);
  switch (Cmd & 0xF) {
    case 1:
      E->Mps = (Par0 >> 3) & 0x7FF;
      CHECK (((Par1 >> 25) & 0x1F) == Ep);
      CHECK (((Par0 >> 1) & 3) == ((Ep < 2) ? 0u : 2u));
      CHECK (Ep < 2 || ((Par0 >> 17) & 0x1F) == ((Ep & 1) ? Ep / 2 : 0));
      E->Configured = TRUE;
      E->Seq        = 0;
      break;
    case 2:
      CHECK (Par0 == 1);
      break;
    case 4:
      E->Halted = TRUE;
      if (Ep == 0) {
        M[1].Halted = TRUE;
      }

      break;
    case 5:
      CHECK (E->Trb == NULL);
      E->Halted = FALSE;
      E->Seq    = 0;
      break;
    case 6:
      CHECK (E->Configured && E->Trb == NULL && (REG (0xC720) & 1u << Ep) != 0);
      CHECK (Ep < 2 || !E->Halted);
      E->Trb = (DWC3_TRB *)(UINTN)((UINT64)Par0 << 32 | Par1);
      CHECK ((E->Trb->Control & 3) == 3);
      CHECK ((Ep & 1) || ((E->Trb->Control >> 4) & 0x3F) == 2 || E->Trb->Size % E->Mps == 0);
      E->Taken    = 0;
      E->Resource = ++NextResource & 0x7F;
      Answer      = (UINT32)E->Resource << 16;
      break;
    case 8:
      CHECK (E->Trb != NULL && ((Cmd >> 16) & 0x7F) == E->Resource);
      E->Trb = NULL;
      break;
    case 9:
      CHECK (Ep == 0 && ((Cmd >> 16) == 0 || (Cmd >> 16) == 2));
      break;
    default:
      CHECK (FALSE);
  }

  REG (0xC80C + 0x10 * Ep) = Answer | (Cmd & 0xF);
}

UINT32
MmioWrite32 (UINTN Address, UINT32 Value)
{
  UINT32  O = Address - BASE;

  CHECK (O < sizeof (Regs) && O % 4 == 0);
  if (O == 0xC40C) {
    CHECK (Value <= EventsPending);
    EventsPending -= Value;
    return Value;
  }

  if (O == 0xC704) {
    if (Value & BIT30) {
      Value &= ~(BIT30 | BIT31);              // the reset is over at once
      memset (M, 0, sizeof (M));
      EventsPending = 0;
      EventWrite    = 0;
    }

    REG (0xC70C) = (Value & BIT31) ? REG (0xC70C) & ~BIT22 : REG (0xC70C) | BIT22;
  }

  REG (O) = Value;
  if (O >= 0xC800 && O < 0xCA00 && (O & 0xC) == 0xC) {
    CHECK (Value & BIT10);
    DoCommand ((O - 0xC800) / 0x10, Value & ~BIT10);
  }

  return Value;
}

UINT32
MmioRead32 (UINTN Address)
{
  UINT32  O = Address - BASE;

  CHECK (O < sizeof (Regs) && O % 4 == 0);
  if (O == 0xC40C) {
    if (EventsPending == 0 && !HostDone && !InHost && (REG (0xC704) & BIT31)) {
      InHost = TRUE;
      swapcontext (&DriverCtx, &HostCtx);
      InHost = FALSE;
    }

    return EventsPending;
  }

  return REG (O);
}

//
// The PC
//
static TEST_DISK    D;
static USB_DISK     U;
static DWC3_DEVICE  Dev;
static BOOLEAN      StopServing;
static UINT32       BusErrors;

static void
Yield (void)
{
  swapcontext (&HostCtx, &DriverCtx);
}

/* Let the driver work until it has a transfer on Ep. */
static BOOLEAN
WaitFor (UINT32 Ep)
{
  UINT32  n;

  for (n = 0; n < 1000; n++) {
    if (M[Ep].Trb != NULL || M[Ep].Halted) {
      return M[Ep].Trb != NULL && !M[Ep].Halted;
    }

    Yield ();
  }

  CHECK (!"the device never got ready");
  return FALSE;
}

static void
Complete (UINT32 Ep, UINT32 Left)
{
  M[Ep].Trb->Size    = Left;
  M[Ep].Trb->Control &= ~1u;
  M[Ep].Trb          = NULL;
  EpEv (Ep, 1, 8);
}

static VOID *
TrbBuffer (CONST DWC3_TRB *T)
{
  return (VOID *)(UINTN)((UINT64)T->AddressHigh << 32 | T->AddressLow);
}

/* TRUE: all taken.  FALSE: halted, *Sent says how much went out before. */
static BOOLEAN
BulkOut (CONST VOID *Data, UINT32 Length, UINT32 *Sent)
{
  MODEL_EP  *E = &M[2];
  UINT32    N, Done = 0;

  do {
    if (!WaitFor (2)) {
      *Sent = Done;
      return FALSE;
    }

    N = MIN (Length - Done, E->Mps);
    CHECK (E->Taken + N <= E->Trb->Size);
    memcpy ((UINT8 *)TrbBuffer (E->Trb) + E->Taken, (CONST UINT8 *)Data + Done, N);
    E->Taken += N;
    Done     += N;
    if (N < E->Mps || E->Taken == E->Trb->Size) {
      Complete (2, E->Trb->Size - E->Taken);
    }
  } while (Done < Length);

  *Sent = Done;
  return TRUE;
}

/* Up to Length bytes; ends on a short packet.  FALSE: halted. */
static BOOLEAN
BulkIn (VOID *Data, UINT32 Length, UINT32 *Got)
{
  MODEL_EP  *E = &M[3];
  UINT32    N, Done = 0;

  while (Done < Length) {
    if (!WaitFor (3)) {
      *Got = Done;
      return FALSE;
    }

    N = MIN (E->Trb->Size - E->Taken, E->Mps);
    CHECK (N <= Length - Done);
    memcpy ((UINT8 *)Data + Done, (UINT8 *)TrbBuffer (E->Trb) + E->Taken, N);
    E->Taken += N;
    Done     += N;
    if (E->Taken == E->Trb->Size) {
      Complete (3, 0);
    }

    if (N < E->Mps) {
      break;
    }
  }

  *Got = Done;
  return TRUE;
}

/* A control transfer.  The bytes received, or -1 for a stall. */
static int
Control (UINT8 Type, UINT8 Request, UINT16 Value, UINT16 Index, UINT16 Length, VOID *Data)
{
  UINT8   S[8] = { Type, Request, (UINT8)Value, Value >> 8, (UINT8)Index, Index >> 8, (UINT8)Length, Length >> 8 };
  UINT32  n, Got = 0;
  UINT32  DataEp = (Type & 0x80) ? 1 : 0, StatusEp = (Length != 0 && (Type & 0x80)) ? 0 : 1;

  CHECK (WaitFor (0) || M[0].Trb != NULL);
  M[0].Halted = M[1].Halted = FALSE;                // a new request clears a stall
  CHECK (((M[0].Trb->Control >> 4) & 0x3F) == 2);
  memcpy (TrbBuffer (M[0].Trb), S, 8);
  Complete (0, 0);

  if (Length != 0) {
    EpEv (DataEp, 3, 1);
    for (n = 0; n < 10 && M[DataEp].Trb == NULL; n++) {
      Yield ();
      if (M[0].Halted) {
        return -1;
      }
    }

    CHECK (M[DataEp].Trb != NULL && ((M[DataEp].Trb->Control >> 4) & 0x3F) == 5);
    if (DataEp == 1) {
      Got = M[1].Trb->Size;
      CHECK (Got <= Length);
      CHECK (Got == Length || Got % M[1].Mps != 0); // else the host waits for more
      memcpy (Data, TrbBuffer (M[1].Trb), Got);
      Complete (1, 0);
    } else {
      memcpy (TrbBuffer (M[0].Trb), Data, Length);
      Complete (0, M[0].Trb->Size - Length);
    }
  }

  Yield ();
  EpEv (StatusEp, 3, 2);
  for (n = 0; n < 10 && M[StatusEp].Trb == NULL; n++) {
    Yield ();
    if (M[0].Halted) {
      return -1;
    }
  }

  CHECK (M[StatusEp].Trb != NULL);
  CHECK (((M[StatusEp].Trb->Control >> 4) & 0x3F) == ((Length != 0) ? 4u : 3u));
  Complete (StatusEp, 0);
  Yield ();
  return (int)Got;
}

static void
Connect (UINT32 Code)
{
  DeviceEv (1, 0);
  REG (0xC70C) = (REG (0xC70C) & ~7u) | Code;
  DeviceEv (2, 0);
  Yield ();
  Yield ();
}

static UINT32
DeviceAddress (void)
{
  return (REG (0xC700) >> 3) & 0x7F;
}

static void
Enumerate (UINT32 Code)
{
  UINT8  B[256];
  UINT8  Sel[6] = { 0 };

  Connect (Code);
  CHECK (DeviceAddress () == 0);
  CHECK (Control (0x80, 6, 0x0100, 0, (Code == 4) ? 8 : 64, B) == ((Code == 4) ? 8 : 18));
  CHECK (B[7] == ((Code == 4) ? 9 : 64) && M[0].Mps == ((Code == 4) ? 512u : 64u));
  DeviceEv (1, 0);
  Yield ();
  CHECK (Control (0, 5, 9, 0, 0, NULL) == 0);
  CHECK (DeviceAddress () == 9);
  CHECK (Control (0x80, 6, 0x0100, 0, 18, B) == 18);
  CHECK (Control (0x80, 6, 0x0F00, 0, 5, B) == 5);
  CHECK (Control (0x80, 6, 0x0600, 0, 10, B) == ((Code == 4) ? -1 : 10));
  CHECK (Control (0x80, 6, 0x0200, 0, 255, B) == ((Code == 4) ? 44 : 32));
  CHECK (Control (0x80, 6, 0x0302, 0x409, 255, B) > 2);
  if (Code == 4) {
    CHECK (Control (0, 48, 0, 0, 6, Sel) == 0);
  }

  CHECK (Control (0, 9, 1, 0, 0, NULL) == 0);
  CHECK (M[2].Mps == ((Code == 4) ? 1024u : (Code == 0) ? 512u : 64u));
  CHECK (Control (0xA1, 0xFE, 0, 0, 1, B) == 1 && B[0] == 0);
}

static void
ClearHalt (UINT16 Endpoint)
{
  CHECK (Control (2, 1, 0, Endpoint, 0, NULL) == 0);
}

/* A whole command as a careful host does it.  The CSW status, -1 for none. */
static int
Scsi (CONST UINT8 *Cdb, UINT8 CdbLength, BOOLEAN In, UINT32 Length, VOID *Data, UINT32 *Residue)
{
  static UINT32  Tag;
  UINT8          Cbw[31], Csw[13];
  UINT32         n;

  MakeCbw (Cbw, ++Tag, Length, In, Cdb, CdbLength);
  if (!BulkOut (Cbw, 31, &n)) {
    return -1;
  }

  if (Length != 0) {
    if (In) {
      if (!BulkIn (Data, Length, &n)) {
        ClearHalt (0x81);
      }
    } else if (!BulkOut (Data, Length, &n)) {
      ClearHalt (0x01);
    }
  }

  if (!BulkIn (Csw, 13, &n)) {
    ClearHalt (0x81);
    CHECK (BulkIn (Csw, 13, &n));
  }

  CHECK (n == 13 && memcmp (Csw, "USBS", 4) == 0 && memcmp (Csw + 4, &Tag, 4) == 0);
  memcpy (Residue, Csw + 8, 4);
  return Csw[12];
}

static UINT8  Buf[1024 * 1024], Back[1024 * 1024];

static void
ReadWrite (UINT32 Seed)
{
  UINT8   Cdb[16];
  UINT32  R, n, i;
  static CONST UINT32  Sizes[] = { 1, 8, 127, 128, 129, 240, 513, 1024, 2048 };

  for (i = 0; i < sizeof (Sizes) / sizeof (Sizes[0]); i++) {
    for (n = 0; n < Sizes[i] * 512; n++) {
      Buf[n] = (UINT8)(n * 3 + (n >> 9) + Seed + i);
    }

    Rw10 (Cdb, 0x2A, 100, Sizes[i]);
    CHECK (Scsi (Cdb, 10, FALSE, Sizes[i] * 512, Buf, &R) == 0 && R == 0);
    CHECK (memcmp (D.Data + 100 * 512, Buf, Sizes[i] * 512) == 0);
    Rw10 (Cdb, 0x28, 100, Sizes[i]);
    CHECK (Scsi (Cdb, 10, TRUE, Sizes[i] * 512, Back, &R) == 0 && R == 0);
    CHECK (memcmp (Back, Buf, Sizes[i] * 512) == 0);
  }

  Rw10 (Cdb, 0x28, 8190, 8);                        // past the end: halted, cleared, failed
  CHECK (Scsi (Cdb, 10, TRUE, 4096, Back, &R) == 1 && R == 4096);
  Rw10 (Cdb, 0x2A, 8190, 8);
  CHECK (Scsi (Cdb, 10, FALSE, 4096, Buf, &R) == 1 && R == 4096);
  memset (Cdb, 0, 16);
  CHECK (Scsi (Cdb, 6, FALSE, 0, NULL, &R) == 0);
}

static void
HostMain (void)
{
  UINT8   Cdb[16], Cbw[31];
  UINT32  n, R;

  Enumerate (4);
  ReadWrite (1);

  Enumerate (0);                                    // comes back at high speed
  ReadWrite (2);

  Enumerate (1);
  ReadWrite (3);

  Enumerate (4);

  //
  // A broken command block: both pipes halted, clearing does not help, a
  // bulk-only reset does.
  //
  memset (Cbw, 0x11, sizeof (Cbw));
  CHECK (BulkOut (Cbw, 31, &n));
  CHECK (!BulkIn (Back, 13, &n) && !BulkOut (Cbw, 31, &n));
  ClearHalt (0x81);
  CHECK (M[3].Halted);
  CHECK (Control (0x21, 0xFF, 0, 0, 0, NULL) == 0);
  ClearHalt (0x81);
  ClearHalt (0x01);
  CHECK (!M[2].Halted && !M[3].Halted);
  ReadWrite (4);

  //
  // Reset recovery with nothing wrong: the transfer for the next command
  // block is queued already and must survive the clearing.
  //
  CHECK (WaitFor (2));
  CHECK (Control (0x21, 0xFF, 0, 0, 0, NULL) == 0);
  CHECK (WaitFor (2));
  ClearHalt (0x81);
  ClearHalt (0x01);
  ReadWrite (5);

  //
  // A bus reset in the middle of a write.
  //
  Rw10 (Cdb, 0x2A, 2000, 1024);
  MakeCbw (Cbw, 77, 1024 * 512, FALSE, Cdb, 10);
  CHECK (BulkOut (Cbw, 31, &n));
  memset (Buf, 0x99, sizeof (Buf));
  memcpy (Back, D.Data + 2000 * 512, 1024 * 512);
  CHECK (BulkOut (Buf, 200 * 1024, &n));
  Enumerate (4);
  for (n = 0; n < 1024 * 512; n += 512) {
    CHECK (memcmp (D.Data + 2000 * 512 + n, Buf, 512) == 0 || memcmp (D.Data + 2000 * 512 + n, Back + n, 512) == 0);
  }

  ReadWrite (6);

  //
  // The cable pulled in the middle of a write, with and without the
  // controller noticing that VBUS went.
  //
  Rw10 (Cdb, 0x2A, 2000, 1024);
  MakeCbw (Cbw, 78, 1024 * 512, FALSE, Cdb, 10);
  CHECK (BulkOut (Cbw, 31, &n) && BulkOut (Buf, 100 * 1024, &n));
  DeviceEv (0, 0);
  Yield ();
  Yield ();
  CHECK (!Dev.Connected && Dev.Function.Configuration == 0);
  Enumerate (0);
  ReadWrite (7);

  Rw10 (Cdb, 0x2A, 2000, 1024);
  MakeCbw (Cbw, 79, 1024 * 512, FALSE, Cdb, 10);
  CHECK (BulkOut (Cbw, 31, &n) && BulkOut (Buf, 100 * 1024, &n));
  DeviceEv (6, 3);
  Yield ();
  Yield ();
  CHECK (Dev.Suspended);
  Enumerate (4);
  CHECK (!Dev.Suspended);
  ReadWrite (8);

  //
  // A request the host gives up on: SETUP PENDING ends the data stage.
  //
  CHECK (WaitFor (0));
  {
    UINT8  S[8] = { 0x80, 6, 0, 1, 0, 0, 18, 0 };

    memcpy (TrbBuffer (M[0].Trb), S, 8);
    Complete (0, 0);
    for (n = 0; n < 10 && M[1].Trb == NULL; n++) {
      Yield ();
    }

    CHECK (M[1].Trb != NULL);
    Complete (1, 2u << 28 | 18);
  }

  CHECK (Control (0x80, 0, 0, 0, 2, Back) == 2 && Back[0] == 1);
  ReadWrite (9);

  //
  // The controller could not store a chunk: nothing of it reaches the disk,
  // no status is sent, and the driver leaves the bus.
  //
  Rw10 (Cdb, 0x2A, 2000, 128);
  MakeCbw (Cbw, 80, 128 * 512, FALSE, Cdb, 10);
  CHECK (BulkOut (Cbw, 31, &n));
  memcpy (Back, D.Data + 2000 * 512, 128 * 512);
  CHECK (WaitFor (2));
  M[2].Trb->Size    = 0;
  M[2].Trb->Control &= ~1u;
  M[2].Trb          = NULL;
  EpEv (2, 1, 8 | 1);
  for (n = 0; n < 5 && BusErrors == 0; n++) {
    Yield ();
  }

  CHECK (BusErrors == 1 && memcmp (Back, D.Data + 2000 * 512, 128 * 512) == 0);
  Enumerate (4);
  ReadWrite (10);

  memset (Cdb, 0, 16);                              // eject
  Cdb[0] = 0x1B;
  Cdb[4] = 2;
  CHECK (Scsi (Cdb, 6, FALSE, 0, NULL, &R) == 0);
  Yield ();
  CHECK (U.Ejected && !U.Dirty && D.Flushes == 1);

  HostDone    = TRUE;
  StopServing = TRUE;
  Yield ();
  CHECK (!"not reached");
}

static EFI_STATUS
TestIdle (VOID *Context)
{
  (void)Context;
  return StopServing ? EFI_ABORTED : EFI_SUCCESS;
}

int
main (void)
{
  static UINT8  Stack[1024 * 1024];
  VOID          *Dma = aligned_alloc (4096, 4096 * DWC3_DMA_PAGES);
  EFI_STATUS    Status;

  TestDiskInit (&D, &U, 512, 8192, 0, 8192);
  Dev.Function = (USB_FUNCTION) {
    .VendorId = 0x1209, .ProductId = 1, .Manufacturer = "Rockchip", .Product = "USB Disk eMMC",
    .Serial   = "0123456789ABCDEF", .SuperSpeedCapable = TRUE
  };
  Dev.Idle     = TestIdle;

  CHECK (Dwc3DeviceStart (&Dev, BASE, Dma) == EFI_NOT_FOUND);
  REG (0xC120) = 0x5533320A;
  REG (0xC140) = 0x2020400A;
  REG (0xC15C) = 0x04000A00;
  REG (0xC70C) = BIT22;

  getcontext (&HostCtx);
  HostCtx.uc_stack.ss_sp   = Stack;
  HostCtx.uc_stack.ss_size = sizeof (Stack);
  HostCtx.uc_link          = NULL;
  makecontext (&HostCtx, HostMain, 0);

  InHost = TRUE;                                    // no PC before the controller runs
  CHECK (Dwc3DeviceStart (&Dev, BASE, Dma) == EFI_SUCCESS);
  InHost = FALSE;
  CHECK ((REG (0xC700) & 7) == 4 && ((REG (0xC700) >> 17) & 0x1F) == 7);

  U.Pipe = Dev.Pipe;
  while (!StopServing) {
    if (Dev.Function.Configuration == 0) {
      Dwc3DevicePoll (&Dev);
      continue;
    }

    U.Pipe.MaxPacket = Dev.Pipe.MaxPacket;
    Status           = UsbDiskServeOne (&U);
    if (EFI_ERROR (Status)) {
      if (Status == EFI_DEVICE_ERROR) {
        BusErrors++;
      } else {
        CHECK (Status == EFI_ABORTED);
      }

      UsbDiskReset (&U);
    }
  }

  Dwc3DeviceStop (&Dev);
  CHECK (!Dev.Running && (REG (0xC704) & BIT31) == 0);
  CHECK (M[0].Trb == NULL && M[1].Trb == NULL && M[2].Trb == NULL && M[3].Trb == NULL);
  free (Dma);
  TestDiskFree (&D, &U);
  printf ("dwc3-host: all passed\n");
  return 0;
}
