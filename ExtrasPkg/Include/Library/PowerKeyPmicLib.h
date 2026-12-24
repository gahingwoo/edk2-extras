/** @file
 *
 *  How PowerKeyDxe reaches the PMIC the power key is on: the board's part.
 *
 *  Both functions are called at TPL_CALLBACK from a timer, in boot services
 *  only.
 *
 *  Copyright (c) 2026, Jiaxing Hu <gahing@gahingwoo.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#ifndef POWER_KEY_PMIC_LIB_H_
#define POWER_KEY_PMIC_LIB_H_

#include <Uefi/UefiBaseType.h>

/**
  Find the bus.  Called before every use until it succeeds.

  @retval EFI_NOT_READY  Not there yet.
**/
EFI_STATUS
EFIAPI
PowerKeyPmicInit (
  VOID
  );

/**
  Read one register of the PMIC, as one transfer that nothing can come
  between.  Never waits for the bus.

  @retval EFI_NOT_READY  Somebody lower is in the middle of a transfer.
**/
EFI_STATUS
EFIAPI
PowerKeyPmicRead (
  IN  UINT8  Register,
  OUT UINT8  *Value
  );

#endif
