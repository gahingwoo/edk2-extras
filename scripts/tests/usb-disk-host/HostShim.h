/** @file
 *
 *  Just enough of EDK2's types and libraries to compile UsbDiskModeDxe's
 *  hardware-independent files, and the DWC3 driver over a model, on a PC.
 *
 *  Copyright (c) 2026, Jiaxing Hu <gahing@gahingwoo.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#ifndef HOST_SHIM_H_
#define HOST_SHIM_H_

#include <assert.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint8_t    UINT8;
typedef uint16_t   UINT16;
typedef uint32_t   UINT32;
typedef uint64_t   UINT64;
typedef uintptr_t  UINTN;
typedef uint8_t    BOOLEAN;
typedef char       CHAR8;
typedef void       VOID;
typedef UINTN      EFI_STATUS;

#define CONST     const
#define STATIC    static
#define IN
#define OUT
#define OPTIONAL
#define TRUE      1
#define FALSE     0

#define EFI_SUCCESS       0
#define ERR(n)            ((EFI_STATUS)((UINTN)1 << 63 | (n)))
#define EFI_DEVICE_ERROR  ERR (7)
#define EFI_NOT_FOUND     ERR (14)
#define EFI_TIMEOUT       ERR (18)
#define EFI_ABORTED       ERR (21)
#define EFI_ERROR(s)      (((s) >> 63) != 0)

#define MIN(a, b)  (((a) < (b)) ? (a) : (b))
#define MAX(a, b)  (((a) > (b)) ? (a) : (b))
#define ALIGN_VALUE(v, a)  (((v) + ((a) - 1)) & ~((__typeof__ (v))(a) - 1))
#define MAX_UINT32  0xFFFFFFFFu
#define SIZE_4KB    0x1000
#define SIZE_64KB   0x10000
#define SIZE_128KB  0x20000
#define SIZE_256KB  0x40000
#define EFI_PAGES_TO_SIZE(n)  ((UINTN)(n) << 12)
#define STATIC_ASSERT(e, m)   _Static_assert (e, m)

#define BIT0   0x1u
#define BIT1   0x2u
#define BIT2   0x4u
#define BIT3   0x8u
#define BIT4   0x10u
#define BIT6   0x40u
#define BIT7   0x80u
#define BIT8   0x100u
#define BIT9   0x200u
#define BIT10  0x400u
#define BIT11  0x800u
#define BIT12  0x1000u
#define BIT13  0x2000u
#define BIT17  0x20000u
#define BIT22  0x400000u
#define BIT30  0x40000000u
#define BIT31  0x80000000u

#define ZeroMem(p, n)       memset ((p), 0, (n))
#define CopyMem(d, s, n)    memcpy ((d), (s), (n))
#define CompareMem(a, b, n)  memcmp ((a), (b), (n))
#define LShiftU64(v, n)     ((UINT64)(v) << (n))
#define RShiftU64(v, n)     ((UINT64)(v) >> (n))
#define MultU64x32(a, b)    ((UINT64)(a) * (UINT32)(b))

#define DEBUG(x)
#define DEBUG_ERROR  0
#define DEBUG_WARN   0
#define DEBUG_INFO   0
#define MemoryFence()        __sync_synchronize ()
#define MicroSecondDelay(n)  ((void)(n))
#define WriteBackInvalidateDataCacheRange(p, n)  ((void)(p), (void)(n))
#define InvalidateDataCacheRange(p, n)           ((void)(p), (void)(n))

/* BaseLib's: CRC-32, IEEE */
static inline UINT32
CalculateCrc32 (CONST VOID *Buffer, UINTN Length)
{
  CONST UINT8  *P = Buffer;
  UINT32       Crc = ~0u;
  int          Bit;

  while (Length-- != 0) {
    Crc ^= *P++;
    for (Bit = 0; Bit < 8; Bit++) {
      Crc = (Crc >> 1) ^ ((Crc & 1) ? 0xEDB88320u : 0);
    }
  }

  return ~Crc;
}

UINT32
MmioRead32 (
  UINTN  Address
  );

UINT32
MmioWrite32 (
  UINTN   Address,
  UINT32  Value
  );

#endif
