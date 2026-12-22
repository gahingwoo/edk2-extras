/** @file
 *
 *  UsbDiskModeDxe: Bulk-Only Transport.
 *
 *  A command block (CBW) comes in on the OUT pipe, data moves one way or
 *  the other, a status block (CSW) goes out on the IN pipe.  Section 6.7 of
 *  the specification lists the thirteen ways in which what the host expects
 *  (Hn, Hi, Ho) and what the command wants (Dn, Di, Do) can relate:
 *
 *    agree                      the data moves
 *    the host expects more      what there is moves, the pipe is halted for
 *                               the rest, and the residue says how much
 *    the host expects less, or  nothing moves and nothing is written: phase
 *    the other direction        error, which makes the host reset the device
 *
 *  Copyright (c) 2026, Jiaxing Hu <gahing@gahingwoo.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#include "UsbDiskCore.h"

#pragma pack (1)
typedef struct {
  UINT32    Signature;
  UINT32    Tag;
  UINT32    DataLength;
  UINT8     Flags;                       // bit 7: the data goes to the host
  UINT8     Lun;
  UINT8     CdbLength;
  UINT8     Cdb[16];
} BULK_CBW;

typedef struct {
  UINT32    Signature;
  UINT32    Tag;
  UINT32    Residue;
  UINT8     Status;
} BULK_CSW;
#pragma pack ()

STATIC_ASSERT (sizeof (BULK_CBW) == CBW_LENGTH, "CBW layout");
STATIC_ASSERT (sizeof (BULK_CSW) == CSW_LENGTH, "CSW layout");

//
// One command on its way: what the host expects, what has moved, how it went.
//
typedef struct {
  UINT32     HostLength;
  BOOLEAN    HostIn;
  UINT32     Moved;                      // sent to the host, or written to the disk
  UINT32     Received;                   // taken from the host, written or not
  BOOLEAN    Good;
  BOOLEAN    Command;                    // a write that was a command, and was carried out
} TRANSFER;

STATIC
VOID
DiskFailed (
  IN OUT USB_DISK  *Disk,
  IN     UINT8     Asc,
  IN     UINT64    Lba
  )
{
  ScsiSetSense (Disk, SENSE_MEDIUM_ERROR, Asc, 0x00);
  Disk->SenseLba      = Lba;
  Disk->SenseLbaValid = TRUE;
  Disk->DiskErrors++;
}

EFI_STATUS
UsbDiskFlush (
  IN OUT USB_DISK  *Disk
  )
{
  EFI_STATUS  Status;

  if (!Disk->Dirty) {
    return EFI_SUCCESS;
  }

  Status = Disk->Backend.Flush (Disk->Backend.Context);
  if (EFI_ERROR (Status)) {
    Disk->DiskErrors++;
    return Status;
  }

  Disk->Dirty = FALSE;
  return EFI_SUCCESS;
}

VOID
UsbDiskReset (
  IN OUT USB_DISK  *Disk
  )
{
  Disk->RemovalPrevented = FALSE;
  ScsiSetSense (Disk, SENSE_NO_SENSE, 0, 0);
}

STATIC
EFI_STATUS
FlushForCommand (
  IN OUT USB_DISK  *Disk,
  IN OUT TRANSFER  *Transfer
  )
{
  if (EFI_ERROR (UsbDiskFlush (Disk))) {
    ScsiSetSense (Disk, SENSE_MEDIUM_ERROR, 0x0C, 0x00);       // WRITE ERROR
    Transfer->Good = FALSE;
  }

  return EFI_SUCCESS;
}

/**
  How many blocks to move at a time (USB_DISK_CHUNK_SIZE).
**/
STATIC
UINT32
ChunkBlocksFor (
  IN CONST USB_DISK   *Disk,
  IN CONST SCSI_PLAN  *Plan
  )
{
  UINT32  Size;

  Size = (MultU64x32 (Plan->Blocks, Disk->Backend.BlockSize) > SIZE_256KB) ? USB_DISK_CHUNK_SIZE : USB_DISK_CHUNK_SIZE_SHORT;
  return Size / Disk->Backend.BlockSize;
}

/**
  Disk to host.
**/
STATIC
EFI_STATUS
MoveRead (
  IN OUT USB_DISK         *Disk,
  IN     CONST SCSI_PLAN  *Plan,
  IN OUT TRANSFER         *Transfer
  )
{
  EFI_STATUS  Status;
  EFI_STATUS  ReadStatus;
  UINT64      Lba;
  UINT32      Left;
  UINT32      Count;
  UINT32      ChunkBlocks;
  UINTN       Current;
  BOOLEAN     Sending;

  ChunkBlocks = ChunkBlocksFor (Disk, Plan);
  Lba         = Plan->Lba;
  Left        = Plan->Blocks;
  Current     = 0;
  Sending     = FALSE;

  while (Left != 0) {
    Count      = MIN (Left, ChunkBlocks);
    if (Plan->Place) {
      ReadStatus = Disk->Backend.Info (Disk->Backend.Context, Disk->Chunk[Current]);
    } else {
      ReadStatus = Disk->Backend.Read (Disk->Backend.Context, Lba, Count, Disk->Chunk[Current]);
    }

    if (Sending) {
      Sending = FALSE;
      Status  = Disk->Pipe.WaitIn (Disk->Pipe.Context);
      if (EFI_ERROR (Status)) {
        return Status;
      }
    }

    if (EFI_ERROR (ReadStatus)) {
      DiskFailed (Disk, 0x11, Lba);                            // UNRECOVERED READ ERROR
      Transfer->Good = FALSE;
      return EFI_SUCCESS;
    }

    Status = Disk->Pipe.StartIn (Disk->Pipe.Context, Disk->Chunk[Current], Count * Disk->Backend.BlockSize);
    if (EFI_ERROR (Status)) {
      return Status;
    }

    Sending          = TRUE;
    Transfer->Moved += Count * Disk->Backend.BlockSize;
    Disk->BytesRead += Count * Disk->Backend.BlockSize;
    Lba             += Count;
    Left            -= Count;
    Current         ^= 1;
  }

  return Sending ? Disk->Pipe.WaitIn (Disk->Pipe.Context) : EFI_SUCCESS;
}

/**
  Put what arrived on the disk, or do what it says.
**/
STATIC
VOID
StoreChunk (
  IN OUT USB_DISK         *Disk,
  IN     CONST SCSI_PLAN  *Plan,
  IN OUT TRANSFER         *Transfer,
  IN     UINT64           Lba,
  IN     UINT32           Blocks,
  IN     CONST UINT8      *Data
  )
{
  EFI_STATUS  Status;

  if (Plan->Place) {
    Status = EFI_NOT_FOUND;
    if (Blocks == Plan->Blocks) {
      Status = Disk->Backend.Command (Disk->Backend.Context, Data);
    }

    if (!EFI_ERROR (Status)) {
      Transfer->Command = TRUE;
      Transfer->Moved  += Blocks * Disk->Backend.BlockSize;
      return;
    }

    if (Status != EFI_NOT_FOUND) {
      ScsiSetSense (Disk, SENSE_MEDIUM_ERROR, 0x0C, 0x00);     // the flush for it failed
      Transfer->Good = FALSE;
      return;
    }

    if (Plan->Protected) {
      Disk->Refused++;
      ScsiSetSense (Disk, SENSE_DATA_PROTECT, 0x27, 0x00);     // WRITE PROTECTED
      Transfer->Good = FALSE;
      return;
    }
  }

  Disk->Dirty = TRUE;
  if (EFI_ERROR (Disk->Backend.Write (Disk->Backend.Context, Lba, Blocks, Data))) {
    DiskFailed (Disk, 0x0C, Lba);                              // WRITE ERROR
    Transfer->Good = FALSE;
    return;
  }

  Transfer->Moved    += Blocks * Disk->Backend.BlockSize;
  Disk->BytesWritten += Blocks * Disk->Backend.BlockSize;
}

/**
  Host to disk.  Only whole blocks that arrived are written, and the status
  goes out only after the last of them is on the disk.
**/
STATIC
EFI_STATUS
MoveWrite (
  IN OUT USB_DISK         *Disk,
  IN     CONST SCSI_PLAN  *Plan,
  IN OUT TRANSFER         *Transfer,
  OUT    BOOLEAN          *HostEnded
  )
{
  EFI_STATUS  Status;
  UINT32      BlockSize;
  UINT32      ChunkBlocks;
  UINT64      Lba;
  UINT32      Left;                      // blocks not asked for yet
  UINT32      Want;
  UINT32      Next;
  UINT32      Got;
  UINT32      Whole;
  UINTN       Current;

  BlockSize   = Disk->Backend.BlockSize;
  ChunkBlocks = ChunkBlocksFor (Disk, Plan);
  Lba         = Plan->Lba;
  Left        = Plan->Blocks;
  Current     = 0;
  *HostEnded  = FALSE;

  Want   = MIN (Left, ChunkBlocks);
  Left  -= Want;
  Status = Disk->Pipe.StartOut (Disk->Pipe.Context, Disk->Chunk[Current], Want * BlockSize);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  for ( ; ; ) {
    Status = Disk->Pipe.WaitOut (Disk->Pipe.Context, &Got);
    if (EFI_ERROR (Status)) {
      return Status;
    }

    Transfer->Received += Got;
    if (Got < Want * BlockSize) {
      *HostEnded = TRUE;
    }

    Got = MIN (Got, Want * BlockSize);

    //
    // The other buffer takes the next chunk while this one is written.
    //
    Next = 0;
    if (!*HostEnded && Transfer->Good) {
      Next = MIN (Left, ChunkBlocks);
    }

    if (Next != 0) {
      Left  -= Next;
      Status = Disk->Pipe.StartOut (Disk->Pipe.Context, Disk->Chunk[Current ^ 1], Next * BlockSize);
      if (EFI_ERROR (Status)) {
        return Status;
      }
    }

    Whole = Got / BlockSize;
    if (Transfer->Good && (Whole != 0)) {
      StoreChunk (Disk, Plan, Transfer, Lba, Whole, Disk->Chunk[Current]);
      Lba += Whole;
    }

    if (Next == 0) {
      break;
    }

    Want     = Next;
    Current ^= 1;
  }

  if (*HostEnded && Transfer->Good) {
    ScsiSetSense (Disk, SENSE_ABORTED_COMMAND, 0x4B, 0x00);    // DATA PHASE ERROR
    Transfer->Good = FALSE;
  }

  if (Transfer->Good && Plan->Fua) {
    FlushForCommand (Disk, Transfer);
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
RunVerify (
  IN OUT USB_DISK         *Disk,
  IN     CONST SCSI_PLAN  *Plan,
  IN OUT TRANSFER         *Transfer
  )
{
  EFI_STATUS  Status;
  UINT64      Lba;
  UINT32      Left;
  UINT32      Count;

  Lba = Plan->Lba;
  for (Left = Plan->Blocks; Left != 0; Left -= Count) {
    Count = MIN (Left, USB_DISK_CHUNK_SIZE / Disk->Backend.BlockSize);
    if (EFI_ERROR (Disk->Backend.Read (Disk->Backend.Context, Lba, Count, Disk->Chunk[0]))) {
      DiskFailed (Disk, 0x11, Lba);
      Transfer->Good = FALSE;
      return EFI_SUCCESS;
    }

    Lba   += Count;
    Status = Disk->Pipe.Poll (Disk->Pipe.Context);
    if (EFI_ERROR (Status)) {
      return Status;
    }
  }

  return EFI_SUCCESS;
}

/**
  Tell the host that no more data comes, or is taken, for this command.
**/
STATIC
EFI_STATUS
EndDataEarly (
  IN OUT USB_DISK  *Disk,
  IN     BOOLEAN   In
  )
{
  EFI_STATUS  Status;

  Status = Disk->Pipe.Halt (Disk->Pipe.Context, In);
  if (EFI_ERROR (Status) || !In) {
    //
    // The OUT pipe stays halted until the host clears it; the next
    // command block waits for that.
    //
    return Status;
  }

  //
  // The status goes out on this pipe.
  //
  return Disk->Pipe.WaitClear (Disk->Pipe.Context, TRUE);
}

STATIC
EFI_STATUS
SendStatus (
  IN OUT USB_DISK  *Disk,
  IN     UINT32    Tag,
  IN     UINT32    Residue,
  IN     UINT8     CswStatus
  )
{
  EFI_STATUS  Status;
  BULK_CSW    Csw;

  Csw.Signature = CSW_SIGNATURE;
  Csw.Tag       = Tag;
  Csw.Residue   = Residue;
  Csw.Status    = CswStatus;
  CopyMem (Disk->Small + USB_DISK_CSW_OFFSET, &Csw, sizeof (Csw));

  Status = Disk->Pipe.StartIn (Disk->Pipe.Context, Disk->Small + USB_DISK_CSW_OFFSET, CSW_LENGTH);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  return Disk->Pipe.WaitIn (Disk->Pipe.Context);
}

EFI_STATUS
UsbDiskServeOne (
  IN OUT USB_DISK  *Disk
  )
{
  EFI_STATUS  Status;
  BULK_CBW    Cbw;
  UINT32      Got;
  SCSI_PLAN   Plan;
  TRANSFER    Transfer;
  UINT64      DeviceLength;
  BOOLEAN     DeviceIn;
  BOOLEAN     HostEnded;
  BOOLEAN     EndEarly;

  Disk->Pipe.Begin (Disk->Pipe.Context);

  Status = Disk->Pipe.WaitClear (Disk->Pipe.Context, FALSE);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = Disk->Pipe.StartOut (Disk->Pipe.Context, Disk->Small + USB_DISK_CBW_OFFSET, USB_DISK_CBW_SIZE);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = Disk->Pipe.WaitOut (Disk->Pipe.Context, &Got);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  CopyMem (&Cbw, Disk->Small + USB_DISK_CBW_OFFSET, sizeof (Cbw));

  //
  // Not a valid and meaningful command block (6.2): refuse everything until
  // the host resets us, because we no longer know where in the stream we are.
  //
  if ((Got != CBW_LENGTH) || (Cbw.Signature != CBW_SIGNATURE) || ((Cbw.Lun & 0x0F) != 0) ||
      ((Cbw.CdbLength & 0x1F) < 1) || ((Cbw.CdbLength & 0x1F) > 16))
  {
    return Disk->Pipe.Wedge (Disk->Pipe.Context);
  }

  Disk->Commands++;
  Transfer.HostLength = Cbw.DataLength;
  Transfer.HostIn     = (BOOLEAN)((Cbw.Flags & BIT7) != 0);
  Transfer.Moved      = 0;
  Transfer.Received   = 0;
  Transfer.Command    = FALSE;
  Transfer.Good       = ScsiPlanCommand (Disk, Cbw.Cdb, Cbw.CdbLength & 0x1F, &Plan);

  DeviceLength = 0;
  if (Plan.Phase == ScsiPhaseResponse) {
    DeviceLength = Plan.Length;
  } else if ((Plan.Phase == ScsiPhaseRead) || (Plan.Phase == ScsiPhaseWrite)) {
    DeviceLength = MultU64x32 (Plan.Blocks, Disk->Backend.BlockSize);
  }

  DeviceIn = (BOOLEAN)(Plan.Phase != ScsiPhaseWrite);

  if ((DeviceLength != 0) &&
      ((DeviceLength > Transfer.HostLength) || (DeviceIn != Transfer.HostIn)))
  {
    if (Transfer.HostLength != 0) {
      Status = EndDataEarly (Disk, Transfer.HostIn);
      if (EFI_ERROR (Status)) {
        return Status;
      }
    }

    return SendStatus (Disk, Cbw.Tag, Transfer.HostLength, CSW_STATUS_PHASE_ERROR);
  }

  HostEnded = FALSE;
  switch (Plan.Phase) {
    case ScsiPhaseResponse:
      Status = Disk->Pipe.StartIn (Disk->Pipe.Context, Disk->Small + USB_DISK_RESPONSE_OFFSET, Plan.Length);
      if (!EFI_ERROR (Status)) {
        Status = Disk->Pipe.WaitIn (Disk->Pipe.Context);
      }

      Transfer.Moved = Plan.Length;
      break;

    case ScsiPhaseRead:
      Status = MoveRead (Disk, &Plan, &Transfer);
      break;

    case ScsiPhaseWrite:
      Status = MoveWrite (Disk, &Plan, &Transfer, &HostEnded);
      break;

    case ScsiPhaseVerify:
      Status = RunVerify (Disk, &Plan, &Transfer);
      break;

    default:
      if (Transfer.Good && Plan.Flush) {
        Status = FlushForCommand (Disk, &Transfer);
      }

      break;
  }

  if (EFI_ERROR (Status)) {
    return Status;
  }

  //
  // The host waits for data that will not come, or has data left that we do
  // not take.  A short packet has told it already.
  //
  if (Transfer.HostIn) {
    EndEarly = (BOOLEAN)((Transfer.Moved < Transfer.HostLength) &&
                         ((Transfer.Moved % Disk->Pipe.MaxPacket) == 0));
  } else {
    EndEarly = (BOOLEAN)((Transfer.Received < Transfer.HostLength) && !HostEnded);
  }

  if (EndEarly) {
    Status = EndDataEarly (Disk, Transfer.HostIn);
    if (EFI_ERROR (Status)) {
      return Status;
    }
  }

  Status = SendStatus (
             Disk,
             Cbw.Tag,
             Transfer.HostLength - Transfer.Moved,
             Transfer.Good ? CSW_STATUS_PASSED : CSW_STATUS_FAILED
             );

  //
  // Ejected only once the data is safe; the host may not have seen the
  // status when the cable goes, so this does not depend on it.
  //
  if ((Plan.Eject || Transfer.Command) && Transfer.Good) {
    Disk->Ejected = TRUE;
  }

  return Status;
}
