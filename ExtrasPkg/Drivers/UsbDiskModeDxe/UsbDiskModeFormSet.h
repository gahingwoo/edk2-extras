/** @file
 *
 *  UsbDiskModeDxe: what the setup pages (UsbDiskMode.vfr) and the C code
 *  share.
 *
 *  Copyright (c) 2026, Jiaxing Hu <gahing@gahingwoo.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#ifndef USB_DISK_MODE_FORM_SET_H_
#define USB_DISK_MODE_FORM_SET_H_

#define USB_DISK_MODE_FORMSET_GUID \
  { 0x228c8aa4, 0x867d, 0x491d, { 0xb3, 0x02, 0x3c, 0x03, 0x8f, 0xa9, 0xc5, 0x27 } }

#define USB_DISK_MODE_HII_DEVICE_GUID \
  { 0x4f4cc65f, 0x66eb, 0x4626, { 0xae, 0xec, 0xd5, 0x62, 0x88, 0x53, 0x36, 0xa7 } }

#define USB_DISK_FORM_INTRO    1
#define USB_DISK_FORM_STORAGE  2
#define USB_DISK_FORM_CONFIRM  3

#define USB_DISK_QUESTION_CHOOSE      0x1001
#define USB_DISK_QUESTION_READ_ONLY   0x1002
#define USB_DISK_QUESTION_WRITE       0x1003
#define USB_DISK_QUESTION_STORAGE     0x1100   // + the storage's number

#define USB_DISK_LABEL_STORAGE        0x2001
#define USB_DISK_LABEL_CONTENTS       0x2002
#define USB_DISK_LABEL_END            0x2FFF

#endif
