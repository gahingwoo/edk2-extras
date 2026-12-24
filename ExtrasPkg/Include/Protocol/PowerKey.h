/** @file
 *
 *  A driver that must not be switched off in the middle takes the power key:
 *  from then on PowerKeyDxe only tells it that the key was held.
 *
 *  Copyright (c) 2026, Jiaxing Hu <gahing@gahingwoo.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#ifndef EXTRAS_POWER_KEY_H_
#define EXTRAS_POWER_KEY_H_

#include <Uefi/UefiBaseType.h>

#define EXTRAS_POWER_KEY_PROTOCOL_GUID \
  { 0x0e6fdc6b, 0x6a3c, 0x4b0f, { 0x9b, 0x61, 0x2f, 0x5d, 0x9c, 0x77, 0x41, 0xd8 } }

#define EXTRAS_POWER_KEY_REVISION  1

typedef struct _EXTRAS_POWER_KEY_PROTOCOL EXTRAS_POWER_KEY_PROTOCOL;

/**
  Take the key (TRUE), or give it back.
**/
typedef
VOID
(EFIAPI *EXTRAS_POWER_KEY_TAKE)(
  IN EXTRAS_POWER_KEY_PROTOCOL  *This,
  IN BOOLEAN                    Take
  );

/**
  Whether the key was held since the last call.  Only while it is taken.
**/
typedef
BOOLEAN
(EFIAPI *EXTRAS_POWER_KEY_HELD)(
  IN EXTRAS_POWER_KEY_PROTOCOL  *This
  );

struct _EXTRAS_POWER_KEY_PROTOCOL {
  UINT32                   Revision;
  EXTRAS_POWER_KEY_TAKE    Take;
  EXTRAS_POWER_KEY_HELD    Held;
};

extern EFI_GUID  gExtrasPowerKeyProtocolGuid;

#endif
