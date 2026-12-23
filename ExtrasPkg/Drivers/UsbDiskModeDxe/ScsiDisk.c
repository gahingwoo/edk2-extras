/** @file
 *
 *  UsbDiskModeDxe: the SCSI commands of a direct access block device.
 *
 *  SPC-4 for INQUIRY, MODE SENSE, REQUEST SENSE and the like, SBC-3 for the
 *  block commands, and READ FORMAT CAPACITIES (MMC), which Windows sends to
 *  every removable disk.
 *
 *  Copyright (c) 2026, Jiaxing Hu <gahing@gahingwoo.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#include "UsbDiskCore.h"

#define SCSI_TEST_UNIT_READY          0x00
#define SCSI_REQUEST_SENSE            0x03
#define SCSI_READ_6                   0x08
#define SCSI_WRITE_6                  0x0A
#define SCSI_INQUIRY                  0x12
#define SCSI_MODE_SENSE_6             0x1A
#define SCSI_START_STOP_UNIT          0x1B
#define SCSI_PREVENT_ALLOW_REMOVAL    0x1E
#define SCSI_READ_FORMAT_CAPACITIES   0x23
#define SCSI_READ_CAPACITY_10         0x25
#define SCSI_READ_10                  0x28
#define SCSI_WRITE_10                 0x2A
#define SCSI_VERIFY_10                0x2F
#define SCSI_SYNCHRONIZE_CACHE_10     0x35
#define SCSI_MODE_SENSE_10            0x5A
#define SCSI_READ_16                  0x88
#define SCSI_WRITE_16                 0x8A
#define SCSI_VERIFY_16                0x8F
#define SCSI_SYNCHRONIZE_CACHE_16     0x91
#define SCSI_SERVICE_ACTION_IN_16     0x9E
#define SCSI_SA_READ_CAPACITY_16      0x10
#define SCSI_REPORT_LUNS              0xA0
#define SCSI_READ_12                  0xA8
#define SCSI_WRITE_12                 0xAA

#define MODE_PAGE_CACHING     0x08
#define MODE_PAGE_ALL         0x3F
#define MODE_DEVICE_WP        BIT7
#define MODE_DEVICE_DPOFUA    BIT4

#define INQUIRY_VENDOR        "Rockchip"   // all 8 characters; a name for people, no proof
#define INQUIRY_REVISION      "1.0"

STATIC
UINT16
Be16 (
  IN CONST UINT8  *P
  )
{
  return (UINT16)((P[0] << 8) | P[1]);
}

STATIC
UINT32
Be32 (
  IN CONST UINT8  *P
  )
{
  return ((UINT32)P[0] << 24) | ((UINT32)P[1] << 16) | ((UINT32)P[2] << 8) | P[3];
}

STATIC
UINT64
Be64 (
  IN CONST UINT8  *P
  )
{
  return LShiftU64 (Be32 (P), 32) | Be32 (P + 4);
}

STATIC
VOID
PutBe16 (
  OUT UINT8   *P,
  IN  UINT16  Value
  )
{
  P[0] = (UINT8)(Value >> 8);
  P[1] = (UINT8)Value;
}

STATIC
VOID
PutBe32 (
  OUT UINT8   *P,
  IN  UINT32  Value
  )
{
  PutBe16 (P, (UINT16)(Value >> 16));
  PutBe16 (P + 2, (UINT16)Value);
}

/**
  A string field: the text, then spaces.  Returns the text's length.
**/
STATIC
UINT32
PutText (
  OUT UINT8        *P,
  IN  UINT32       Size,
  IN  CONST CHAR8  *Text
  )
{
  UINT32  Index;
  UINT32  Length;

  for (Length = 0; (Length < Size) && (Text[Length] != '\0'); Length++) {
    P[Length] = (UINT8)Text[Length];
  }

  for (Index = Length; Index < Size; Index++) {
    P[Index] = ' ';
  }

  return Length;
}

VOID
ScsiSetSense (
  IN OUT USB_DISK  *Disk,
  IN     UINT8     Key,
  IN     UINT8     Asc,
  IN     UINT8     Ascq
  )
{
  Disk->SenseKey      = Key;
  Disk->Asc           = Asc;
  Disk->Ascq          = Ascq;
  Disk->SenseLbaValid = FALSE;
  Disk->SenseLba      = 0;
}

STATIC
BOOLEAN
Refuse (
  IN OUT USB_DISK  *Disk,
  IN     UINT8     Key,
  IN     UINT8     Asc,
  IN     UINT8     Ascq
  )
{
  ScsiSetSense (Disk, Key, Asc, Ascq);
  return FALSE;
}

STATIC
BOOLEAN
RefuseField (
  IN OUT USB_DISK  *Disk
  )
{
  return Refuse (Disk, SENSE_ILLEGAL_REQUEST, 0x24, 0x00);   // INVALID FIELD IN CDB
}

/**
  Answer with Length bytes, or as many as the command allows.
**/
STATIC
BOOLEAN
Respond (
  OUT SCSI_PLAN  *Plan,
  IN  UINT32     Length,
  IN  UINT32     Allocation
  )
{
  Plan->Length = MIN (Length, Allocation);
  Plan->Phase  = (Plan->Length != 0) ? ScsiPhaseResponse : ScsiPhaseNone;
  return TRUE;
}

STATIC
BOOLEAN
PlanInquiry (
  IN OUT USB_DISK     *Disk,
  IN     CONST UINT8  *Cdb,
  OUT    UINT8        *R,
  OUT    SCSI_PLAN    *Plan
  )
{
  UINT32  Allocation;
  UINT32  Length;

  Allocation = Be16 (&Cdb[3]);

  if ((Cdb[1] & BIT0) == 0) {
    if (Cdb[2] != 0) {
      return RefuseField (Disk);
    }

    R[0] = 0x00;                         // direct access block device
    R[1] = 0x80;                         // removable: imaging tools list it, and it can be ejected
    R[2] = 0x04;                         // SPC-2
    R[3] = 0x02;                         // response data format
    R[4] = 36 - 5;
    PutText (&R[8], 8, INQUIRY_VENDOR);
    PutText (&R[16], 16, Disk->Backend.Product);
    PutText (&R[32], 4, INQUIRY_REVISION);
    return Respond (Plan, 36, Allocation);
  }

  R[1] = Cdb[2];
  switch (Cdb[2]) {
    case 0x00:                           // supported pages
      R[3] = 4;
      R[4] = 0x00;
      R[5] = 0x80;
      R[6] = 0x83;
      R[7] = 0xB0;
      return Respond (Plan, 8, Allocation);

    case 0x80:                           // unit serial number
      Length = PutText (&R[4], 64, Disk->Backend.Serial);
      R[3]   = (UINT8)Length;
      return Respond (Plan, 4 + Length, Allocation);

    case 0x83:                           // identification: vendor and serial number
      R[4]   = 0x02;                     // ASCII
      R[5]   = 0x01;                     // T10 vendor ID based, of the logical unit
      PutText (&R[8], 8, INQUIRY_VENDOR);
      Length = 8 + PutText (&R[16], 64, Disk->Backend.Serial);
      R[7]   = (UINT8)Length;
      R[3]   = (UINT8)(4 + Length);
      return Respond (Plan, 8 + Length, Allocation);

    case 0xB0:                           // block limits
      PutBe16 (&R[2], 0x3C);
      PutBe16 (&R[6], (UINT16)MAX (1, SIZE_4KB / Disk->Backend.BlockSize));
      PutBe32 (&R[12], USB_DISK_CHUNK_SIZE / Disk->Backend.BlockSize);
      return Respond (Plan, 64, Allocation);

    default:
      return RefuseField (Disk);
  }
}

STATIC
BOOLEAN
PlanModeSense (
  IN OUT USB_DISK     *Disk,
  IN     CONST UINT8  *Cdb,
  IN     BOOLEAN      Ten,
  OUT    UINT8        *R,
  OUT    SCSI_PLAN    *Plan
  )
{
  UINT8   Page;
  UINT8   Control;
  UINT8   Flags;
  UINT32  Length;

  Page    = Cdb[2] & 0x3F;
  Control = Cdb[2] >> 6;
  if (Control == 3) {
    return Refuse (Disk, SENSE_ILLEGAL_REQUEST, 0x39, 0x00);   // SAVING PARAMETERS NOT SUPPORTED
  }

  if (((Cdb[3] != 0) && (Cdb[3] != 0xFF)) || ((Page != MODE_PAGE_CACHING) && (Page != MODE_PAGE_ALL))) {
    return RefuseField (Disk);
  }

  Flags  = MODE_DEVICE_DPOFUA | (Disk->Backend.ReadOnly ? MODE_DEVICE_WP : 0);
  Length = Ten ? 8 : 4;

  //
  // The write cache is reported as on, so that every host sends SYNCHRONIZE
  // CACHE: UEFI does not say whether the disk has a volatile cache.
  //
  R[Length]     = MODE_PAGE_CACHING;
  R[Length + 1] = 18;
  if (Control != 1) {                    // 1 asks what can be changed: nothing
    R[Length + 2] = BIT2;                // WCE
  }

  Length += 20;
  if (Ten) {
    PutBe16 (&R[0], (UINT16)(Length - 2));
    R[3] = Flags;
    return Respond (Plan, Length, Be16 (&Cdb[7]));
  }

  R[0] = (UINT8)(Length - 1);
  R[2] = Flags;
  return Respond (Plan, Length, Cdb[4]);
}

/**
  Whether this is a transfer of exactly the place.  A read that goes on where
  the last one ended is a copy of the disk in small steps, and gets the disk.
**/
STATIC
BOOLEAN
IsPlace (
  IN CONST USB_DISK  *Disk,
  IN SCSI_PHASE      Phase,
  IN UINT64          Lba,
  IN UINT32          Blocks
  )
{
  if ((Lba != USB_DISK_PLACE_OFFSET / Disk->Backend.BlockSize) ||
      (Blocks != USB_DISK_PLACE_SIZE / Disk->Backend.BlockSize))
  {
    return FALSE;
  }

  if (Phase == ScsiPhaseRead) {
    return (BOOLEAN)((Disk->Backend.Info != NULL) && (Disk->ReadEnd != Lba));
  }

  return (BOOLEAN)((Phase == ScsiPhaseWrite) && (Disk->Backend.Command != NULL));
}

STATIC
BOOLEAN
IsProtected (
  IN CONST USB_DISK  *Disk,
  IN UINT64          Lba,
  IN UINT32          Blocks
  )
{
  UINT32  Index;

  for (Index = 0; Index < Disk->Backend.RegionCount; Index++) {
    if ((Lba < Disk->Backend.Region[Index].End) && (Lba + Blocks > Disk->Backend.Region[Index].First)) {
      return TRUE;
    }
  }

  return FALSE;
}

STATIC
BOOLEAN
PlanBlocks (
  IN OUT USB_DISK    *Disk,
  IN     SCSI_PHASE  Phase,
  IN     UINT64      Lba,
  IN     UINT32      Blocks,
  OUT    SCSI_PLAN   *Plan
  )
{
  if ((Phase == ScsiPhaseWrite) && Disk->Backend.ReadOnly) {
    Disk->Refused++;
    return Refuse (Disk, SENSE_DATA_PROTECT, 0x27, 0x00);      // WRITE PROTECTED
  }

  //
  // Written so that nothing can overflow: Lba is any 64-bit number.
  //
  if ((Lba > Disk->Backend.LastLba) ||
      ((Blocks != 0) && (Blocks - 1 > Disk->Backend.LastLba - Lba)))
  {
    Disk->Refused++;
    return Refuse (Disk, SENSE_ILLEGAL_REQUEST, 0x21, 0x00);   // LBA OUT OF RANGE
  }

  if (Blocks == 0) {
    return TRUE;
  }

  Plan->Place     = IsPlace (Disk, Phase, Lba, Blocks);
  Plan->Protected = (BOOLEAN)((Phase == ScsiPhaseWrite) && (Disk->Backend.Locked || IsProtected (Disk, Lba, Blocks)));
  if (Plan->Protected && !Plan->Place) {
    Disk->Refused++;
    return Refuse (Disk, SENSE_DATA_PROTECT, 0x27, 0x00);      // WRITE PROTECTED
  }

  if (Phase == ScsiPhaseRead) {
    Disk->ReadEnd = Lba + Blocks;
  }

  Disk->Transfers++;
  Plan->Lba    = Lba;
  Plan->Blocks = Blocks;
  Plan->Phase  = Phase;
  return TRUE;
}

BOOLEAN
ScsiPlanCommand (
  IN OUT USB_DISK     *Disk,
  IN     CONST UINT8  *Cdb,
  IN     UINT8        CdbLength,
  OUT    SCSI_PLAN    *Plan
  )
{
  STATIC CONST UINT8  GroupLength[8] = { 6, 10, 10, 0, 16, 12, 0, 0 };
  UINT8               *R;
  UINT8               Op;
  BOOLEAN             Ok;

  ZeroMem (Plan, sizeof (*Plan));
  Op = Cdb[0];
  R  = Disk->Small + USB_DISK_RESPONSE_OFFSET;
  ZeroMem (R, USB_DISK_RESPONSE_MAX);

  if (CdbLength < GroupLength[Op >> 5]) {
    return RefuseField (Disk);
  }

  if (Op == SCSI_REQUEST_SENSE) {
    R[0]  = 0x70 | (Disk->SenseLbaValid && (Disk->SenseLba <= MAX_UINT32) ? BIT7 : 0);
    R[2]  = Disk->SenseKey;
    if ((R[0] & BIT7) != 0) {
      PutBe32 (&R[3], (UINT32)Disk->SenseLba);
    }

    R[7]  = 18 - 8;
    R[12] = Disk->Asc;
    R[13] = Disk->Ascq;
    ScsiSetSense (Disk, SENSE_NO_SENSE, 0, 0);
    return Respond (Plan, 18, Cdb[4]);
  }

  ScsiSetSense (Disk, SENSE_NO_SENSE, 0, 0);

  switch (Op) {
    case SCSI_INQUIRY:
      return PlanInquiry (Disk, Cdb, R, Plan);

    case SCSI_REPORT_LUNS:
      R[3] = 8;                          // one entry: LUN 0
      return Respond (Plan, 16, Be32 (&Cdb[6]));

    default:
      break;
  }

  //
  // Everything else needs the medium, and after an eject there is none.
  //
  if (Disk->Ejected) {
    return Refuse (Disk, SENSE_NOT_READY, 0x3A, 0x00);         // MEDIUM NOT PRESENT
  }

  switch (Op) {
    case SCSI_TEST_UNIT_READY:
      return TRUE;

    case SCSI_MODE_SENSE_6:
      return PlanModeSense (Disk, Cdb, FALSE, R, Plan);

    case SCSI_MODE_SENSE_10:
      return PlanModeSense (Disk, Cdb, TRUE, R, Plan);

    case SCSI_PREVENT_ALLOW_REMOVAL:
      Disk->RemovalPrevented = (BOOLEAN)((Cdb[4] & BIT0) != 0);
      return TRUE;

    case SCSI_START_STOP_UNIT:
      if ((Cdb[4] & 0xF0) != 0) {
        return TRUE;                     // power conditions: accepted, nothing to do
      }

      if ((Cdb[4] & BIT0) == 0) {        // stop, with BIT1 also eject
        if ((Cdb[4] & BIT1) != 0) {
          if (Disk->RemovalPrevented) {
            return Refuse (Disk, SENSE_ILLEGAL_REQUEST, 0x53, 0x02);   // REMOVAL PREVENTED
          }

          Plan->Eject = TRUE;
        }

        Plan->Flush = TRUE;
      }

      return TRUE;

    case SCSI_SYNCHRONIZE_CACHE_10:
    case SCSI_SYNCHRONIZE_CACHE_16:
      Plan->Flush = TRUE;                // the whole disk, whatever range is asked for
      return TRUE;

    case SCSI_READ_FORMAT_CAPACITIES:
      R[3] = 8;
      PutBe32 (&R[4], (UINT32)MIN (Disk->Backend.LastLba + 1, MAX_UINT32));
      PutBe32 (&R[8], Disk->Backend.BlockSize);
      R[8] = 0x02;                       // formatted media
      return Respond (Plan, 12, Be16 (&Cdb[7]));

    case SCSI_READ_CAPACITY_10:
      //
      // All ones: too big for this command, ask READ CAPACITY (16).
      //
      PutBe32 (&R[0], (UINT32)MIN (Disk->Backend.LastLba, MAX_UINT32));
      PutBe32 (&R[4], Disk->Backend.BlockSize);
      return Respond (Plan, 8, 8);

    case SCSI_SERVICE_ACTION_IN_16:
      if ((Cdb[1] & 0x1F) != SCSI_SA_READ_CAPACITY_16) {
        return RefuseField (Disk);
      }

      PutBe32 (&R[0], (UINT32)RShiftU64 (Disk->Backend.LastLba, 32));
      PutBe32 (&R[4], (UINT32)Disk->Backend.LastLba);
      PutBe32 (&R[8], Disk->Backend.BlockSize);
      return Respond (Plan, 32, Be32 (&Cdb[10]));

    case SCSI_READ_6:
    case SCSI_WRITE_6:
      return PlanBlocks (
               Disk,
               (Op == SCSI_READ_6) ? ScsiPhaseRead : ScsiPhaseWrite,
               Be32 (&Cdb[0]) & 0x1FFFFF,
               (Cdb[4] != 0) ? Cdb[4] : 256,
               Plan
               );

    case SCSI_READ_10:
    case SCSI_WRITE_10:
      Ok = PlanBlocks (
             Disk,
             (Op == SCSI_READ_10) ? ScsiPhaseRead : ScsiPhaseWrite,
             Be32 (&Cdb[2]),
             Be16 (&Cdb[7]),
             Plan
             );
      break;

    case SCSI_READ_12:
    case SCSI_WRITE_12:
      Ok = PlanBlocks (
             Disk,
             (Op == SCSI_READ_12) ? ScsiPhaseRead : ScsiPhaseWrite,
             Be32 (&Cdb[2]),
             Be32 (&Cdb[6]),
             Plan
             );
      break;

    case SCSI_READ_16:
    case SCSI_WRITE_16:
      Ok = PlanBlocks (
             Disk,
             (Op == SCSI_READ_16) ? ScsiPhaseRead : ScsiPhaseWrite,
             Be64 (&Cdb[2]),
             Be32 (&Cdb[10]),
             Plan
             );
      break;

    case SCSI_VERIFY_10:
    case SCSI_VERIFY_16:
      if ((Cdb[1] & (BIT1 | BIT2)) != 0) {
        return RefuseField (Disk);       // comparing with data from the host
      }

      if (Op == SCSI_VERIFY_10) {
        return PlanBlocks (Disk, ScsiPhaseVerify, Be32 (&Cdb[2]), Be16 (&Cdb[7]), Plan);
      }

      return PlanBlocks (Disk, ScsiPhaseVerify, Be64 (&Cdb[2]), Be32 (&Cdb[10]), Plan);

    default:
      return Refuse (Disk, SENSE_ILLEGAL_REQUEST, 0x20, 0x00);   // INVALID COMMAND
  }

  Plan->Fua = (BOOLEAN)(Ok && ((Cdb[1] & BIT3) != 0));
  return Ok;
}
