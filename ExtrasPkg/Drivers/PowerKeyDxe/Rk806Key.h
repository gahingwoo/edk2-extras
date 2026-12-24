/** @file
 *
 *  The power key of an RK806 PMIC, read without changing anything in the chip.
 *
 *  Register and field names are those of Rockchip's rk806-core.c.  SYS_STS has
 *  the level of the PWRON pin, which the key pulls low; so the interrupt
 *  registers (INT_STS, INT_MSK), which the operating system uses, are not
 *  even read.
 *
 *  Copyright (c) 2026, Jiaxing Hu <gahing@gahingwoo.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#ifndef RK806_KEY_H_
#define RK806_KEY_H_

#define RK806_CHIP_NAME      0x5A
#define RK806_CHIP_VER       0x5B
#define RK806_SYS_STS        0x5D
#define RK806_PWRON_STS      0x80         // 1: not pressed
#define RK806_PWRON_KEY      0x76

#define RK806_ID(Name, Ver)  ((((unsigned int)(Name) << 8) | (Ver)) & 0xFFF0)
#define RK806_ID_EXPECTED    0x8060

//
// PWRON_KEY: the PMIC's own long press.
//
#define RK806_PWRON_ON_TIME(v)      (((v) >> 7) & 1)   // 0: 500 ms, 1: 20 ms
#define RK806_PWRON_LP_ACT(v)       (((v) >> 6) & 1)
#define RK806_PWRON_LP_OFF_TIME(v)  (((v) >> 4) & 3)
#define RK806_PWRON_LP_TM_SEL(v)    (((v) >> 2) & 3)
#define RK806_PWRON_DB_SEL(v)       ((v) & 3)

#endif
