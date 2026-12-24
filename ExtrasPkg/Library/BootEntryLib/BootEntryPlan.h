/** @file
 *
 *  The decisions of BootEntryLib, as plain C with no EDK2 header so that
 *  scripts/tests/boot-entry-host can check them on the host.  Paths come
 *  from variables and are bounds-checked here.
 *
 *  Copyright (c) 2026, Jiaxing Hu <gahing@gahingwoo.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#ifndef BOOT_ENTRY_PLAN_H_
#define BOOT_ENTRY_PLAN_H_

typedef unsigned char       bep_u8;
typedef unsigned int        bep_u32;
typedef unsigned long long  bep_u64;

/*
 * A partition and the disk it is on, as BootEntryDisks keeps them.  Disk is
 * BepDiskId () of the disk's serial number, 0 for a disk that has none or
 * that can be taken out.
 */
typedef struct {
  bep_u8   Signature[16];
  bep_u32  Number;
  bep_u8   SignatureType;
  bep_u8   Reserved[3];
  bep_u64  Disk;
} BEP_PARTITION;

#define BEP_MAX_REMEMBERED  16u

#define BEP_HD_SIZE  42u

/*
 * FNV-1a, never 0.
 */
static inline bep_u64
BepDiskId (const bep_u8 *Data, bep_u32 Size, bep_u64 Seed)
{
  bep_u64  Hash;
  bep_u32  Index;

  Hash = 0xcbf29ce484222325ull ^ Seed;
  for (Index = 0; Index < Size; Index++) {
    Hash = (Hash ^ Data[Index]) * 0x100000001b3ull;
  }

  return (Hash != 0) ? Hash : 1;
}

/*
 * All bytes 0x00, 0xFF or blank: not a serial number.
 */
static inline int
BepIsBlank (const bep_u8 *Data, bep_u32 Size)
{
  bep_u32  Index;

  for (Index = 0; Index < Size; Index++) {
    if ((Data[Index] != 0) && (Data[Index] != 0xFF) && (Data[Index] != ' ')) {
      return 0;
    }
  }

  return 1;
}

/*
 * Offset of the first partition node HD() of the device path in Dp, which
 * may be damaged, or Size when there is none within Size bytes.
 */
static inline bep_u32
BepFindHd (const bep_u8 *Dp, bep_u32 Size)
{
  bep_u32  Off;
  bep_u32  Len;

  for (Off = 0; Size - Off >= 4u; Off += Len) {
    Len = (bep_u32)Dp[Off + 2] | ((bep_u32)Dp[Off + 3] << 8);
    if ((Len < 4u) || (Len > Size - Off) || (Dp[Off] == 0x7Fu)) {
      break;
    }

    if ((Dp[Off] == 0x04u) && (Dp[Off + 1] == 0x01u) && (Len >= BEP_HD_SIZE)) {
      return Off;
    }
  }

  return Size;
}

/*
 * The partition an HD() node names.
 */
static inline void
BepFromHd (const bep_u8 *Hd, BEP_PARTITION *P)
{
  bep_u32  Index;

  for (Index = 0; Index < 16u; Index++) {
    P->Signature[Index] = Hd[24 + Index];
  }

  P->Number        = (bep_u32)Hd[4] | ((bep_u32)Hd[5] << 8) | ((bep_u32)Hd[6] << 16) | ((bep_u32)Hd[7] << 24);
  P->SignatureType = Hd[41];
  P->Reserved[0]   = P->Reserved[1] = P->Reserved[2] = 0;
  P->Disk          = 0;
}

static inline int
BepSameSignature (const BEP_PARTITION *A, const BEP_PARTITION *B)
{
  bep_u32  Index;

  if (A->SignatureType != B->SignatureType) {
    return 0;
  }

  for (Index = 0; Index < 16u; Index++) {
    if (A->Signature[Index] != B->Signature[Index]) {
      return 0;
    }
  }

  return 1;
}

static inline int
BepSame (const BEP_PARTITION *A, const BEP_PARTITION *B)
{
  return (A->Number == B->Number) && BepSameSignature (A, B);
}

/*
 * The place of P in List, or Count.
 */
static inline bep_u32
BepFind (const BEP_PARTITION *List, bep_u32 Count, const BEP_PARTITION *P)
{
  bep_u32  Index;

  for (Index = 0; (Index < Count) && !BepSame (&List[Index], P); Index++) {
  }

  return Index;
}

/*
 * Remember P with its disk in List (room for BEP_MAX_REMEMBERED).  A full
 * list drops its oldest.  A P on a disk that can be taken out (Disk 0) is
 * not remembered, and forgotten when it was: it moved there.  Returns
 * non-zero when List changed.
 */
static inline int
BepRemember (BEP_PARTITION *List, bep_u32 *Count, const BEP_PARTITION *P)
{
  bep_u32  At;
  bep_u32  Index;

  At = BepFind (List, *Count, P);
  if ((At < *Count) && (List[At].Disk == P->Disk)) {
    return 0;
  }

  if (P->Disk == 0) {
    if (At == *Count) {
      return 0;
    }

    for (Index = At + 1; Index < *Count; Index++) {
      List[Index - 1] = List[Index];
    }

    (*Count)--;
    return 1;
  }

  if (At < *Count) {
    List[At].Disk = P->Disk;
    return 1;
  }

  if (*Count == BEP_MAX_REMEMBERED) {
    for (Index = 1; Index < *Count; Index++) {
      List[Index - 1] = List[Index];
    }

    (*Count)--;
  }

  List[(*Count)++] = *P;
  return 1;
}

/*
 * Is the entry for P left over from a partition that is gone?  P->Disk is
 * the disk it was on (0: not known), Here[0..HereCount) every partition of
 * every disk that is here, with its disk.
 *
 * No when a partition with its signature is here, under any number and on
 * any disk; and no unless its disk is among Here, which also says that the
 * disk's partition table was read.
 */
static inline int
BepIsGone (const BEP_PARTITION *P, const BEP_PARTITION *Here, bep_u32 HereCount)
{
  bep_u32  Index;
  int      DiskIsHere;

  if (P->Disk == 0) {
    return 0;
  }

  DiskIsHere = 0;
  for (Index = 0; Index < HereCount; Index++) {
    if (BepSameSignature (P, &Here[Index])) {
      return 0;
    }

    DiskIsHere |= (Here[Index].Disk == P->Disk);
  }

  return DiskIsHere;
}

/*
 * The first system U-Boot starts among Count drives in its order (Drive 0:
 * not known which), or Count when that cannot be told.  A single one that it
 * may start is the one.
 */
static inline bep_u32
BepUBootStarts (const bep_u8 *Drive, const bep_u8 *Sure, bep_u32 Count)
{
  bep_u32  Index;

  if ((Count == 0) || (Drive[0] == 0)) {
    return Count;
  }

  if (Count == 1) {
    return 0;
  }

  for (Index = 0; Index < Count; Index++) {
    if (Drive[Index] == 0) {
      return Count;
    }
  }

  return Sure[0] ? 0 : Count;
}

/*
 * Does U-Boot's "bootflow scan" look at this partition?  Number 0 is a disk
 * without partitions.
 */
static inline int
BepUBootLooksAt (int DiskHasBootable, int Bootable, bep_u32 Number)
{
  return (Number == 0) || (DiskHasBootable ? Bootable : (Number == 1));
}

/*
 * A U-Boot that is told to run boot.scr of partitions 1 to Max of one drive
 * first: what does it do with a partition of that drive?  Script: boot.scr
 * was seen there; Unread: a Linux file system that cannot be opened here;
 * Armbian: a label says so, and an Armbian has boot.scr.
 */
#define BEP_FIRST_NO     0
#define BEP_FIRST_MAYBE  1
#define BEP_FIRST_YES    2

static inline int
BepUBootFirst (bep_u32 Number, bep_u32 Max, int Script, int Unread, int Armbian)
{
  if ((Number == 0) || (Number > Max)) {
    return BEP_FIRST_NO;
  }

  if (Script || (Unread && Armbian)) {
    return BEP_FIRST_YES;
  }

  return Unread ? BEP_FIRST_MAYBE : BEP_FIRST_NO;
}

/*
 * Does a label (Step bytes a character, Size bytes, NUL terminated or full)
 * start with "armbi", in any case?
 */
static inline int
BepIsArmbianLabel (const bep_u8 *Label, bep_u32 Size, bep_u32 Step)
{
  static const bep_u8  Want[5] = { 'a', 'r', 'm', 'b', 'i' };
  bep_u32              Index;
  bep_u8               Char;

  if (Size < 5u * Step) {
    return 0;
  }

  for (Index = 0; Index < 5u; Index++) {
    Char = Label[Index * Step];
    if ((Char >= 'A') && (Char <= 'Z')) {
      Char = (bep_u8)(Char + 'a' - 'A');
    }

    if ((Char != Want[Index]) || ((Step > 1u) && (Label[Index * Step + 1u] != 0))) {
      return 0;
    }
  }

  return 1;
}

/*
 * Do the bytes at 1 KiB of a volume (at least 58 of them) and at 64 KiB + 64
 * (at least 8) say that it is ext2 to ext4, or btrfs?
 */
static inline int
BepIsLinuxFs (const bep_u8 *At1K, const bep_u8 *AtBtrfs)
{
  static const bep_u8  Btrfs[8] = { '_', 'B', 'H', 'R', 'f', 'S', '_', 'M' };
  bep_u32              Index;

  if ((At1K[56] == 0x53u) && (At1K[57] == 0xEFu)) {
    return 1;
  }

  for (Index = 0; Index < 8u; Index++) {
    if (AtBtrfs[Index] != Btrfs[Index]) {
      return 0;
    }
  }

  return 1;
}

#endif
