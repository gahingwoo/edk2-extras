/** @file
 *
 *  A PMIC nobody can reach, to compile PowerKeyDxe without a platform.
 *
 *  Copyright (c) 2026, Jiaxing Hu <gahing@gahingwoo.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#include <Library/PowerKeyPmicLib.h>

EFI_STATUS
EFIAPI
PowerKeyPmicInit (
  VOID
  )
{
  return EFI_UNSUPPORTED;
}

EFI_STATUS
EFIAPI
PowerKeyPmicRead (
  IN  UINT8  Register,
  OUT UINT8  *Value
  )
{
  return EFI_UNSUPPORTED;
}
