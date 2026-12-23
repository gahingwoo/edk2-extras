/** @file
 *
 *  A page of memory the test on the host writes and the firmware reads.
 *
 *  QEMU's RAM is a shared file (memory-backend-file, share=on).
 *  QemuTestDxe prints where the page is ("QEMUTEST: mailbox 0x..."), the
 *  test finds it in the file at that address less the start of RAM.
 *
 *  Copyright (c) 2026, Jiaxing Hu <gahing@gahingwoo.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#ifndef QEMU_TEST_MAILBOX_H_
#define QEMU_TEST_MAILBOX_H_

#define QEMU_TEST_MAILBOX_MAGIC  SIGNATURE_32 ('Q', 'T', 'M', 'B')

//
// What is there, from fw_cfg "opt/qemutest/flags" (a little endian UINT32).
//
#define QEMU_TEST_USB_PORT      BIT0   // a USB port that can be a device
#define QEMU_TEST_TOUCH_OSK     BIT1   // QemuTestDxe hands touches to the on-screen keyboard itself

//
// The layout Scripts/qemuboot.py writes.
//
typedef struct {
  UINT32             Magic;
  UINT32             Flags;
  volatile UINT32    Fingers;       // 0: nothing touches the screen
  volatile UINT32    X;             // pixels, in the panel's own scan
  volatile UINT32    Y;
  volatile UINT32    Reports;       // written by the firmware: touch reports it took
} QEMU_TEST_MAILBOX;

extern EFI_GUID  gQemuTestMailboxProtocolGuid;

#endif
