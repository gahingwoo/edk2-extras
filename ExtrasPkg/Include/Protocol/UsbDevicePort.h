/** @file
 *
 *  A USB port that can be a USB device, as the platform sees it.
 *
 *  The platform installs one of these for a port whose DWC3 controller can
 *  work as a device: the USB-C or USB-A port its MaskROM uses, usually.
 *  UsbDiskModeDxe drives the controller; everything around it is behind
 *  this protocol: the host controller driver that has the port now, VBUS,
 *  the CC lines, clocks and PHYs.
 *
 *  Copyright (c) 2026, Jiaxing Hu <gahing@gahingwoo.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#ifndef EXTRAS_USB_DEVICE_PORT_H_
#define EXTRAS_USB_DEVICE_PORT_H_

#define EXTRAS_USB_DEVICE_PORT_PROTOCOL_GUID \
  { 0x324103a5, 0xd7fc, 0x4643, { 0xbd, 0x56, 0x42, 0xfb, 0xb6, 0x92, 0x08, 0x52 } }

#define EXTRAS_USB_DEVICE_PORT_REVISION  1

typedef struct _EXTRAS_USB_DEVICE_PORT_PROTOCOL EXTRAS_USB_DEVICE_PORT_PROTOCOL;

//
// What to call the port on the screen.
//
typedef enum {
  ExtrasUsbConnectorTypeC,
  ExtrasUsbConnectorTypeA,
  ExtrasUsbConnectorTypeAUpper           // the upper one of two
} EXTRAS_USB_CONNECTOR;

typedef struct {
  //
  // A powered USB host, or a cable to one, is plugged in.  A port that
  // cannot tell says TRUE.
  //
  BOOLEAN    Attached;
  //
  // Which way round, on a USB-C port: 0 when not known.  When it changes
  // the PHY has to be set up again, so UsbDiskModeDxe calls Connect again.
  //
  UINT8      Orientation;
} EXTRAS_USB_DEVICE_PORT_STATE;

/**
  Take the port from the USB host stack and stop supplying VBUS to it.
  There is no way back but a reset: UsbDiskModeDxe restarts the board when
  it is done.

  @retval EFI_ACCESS_DENIED  The host controller driver did not let go.
**/
typedef
EFI_STATUS
(EFIAPI *EXTRAS_USB_DEVICE_PORT_ENTER)(
  IN EXTRAS_USB_DEVICE_PORT_PROTOCOL  *This
  );

/**
  What is plugged in now.  Called a few times a second between Enter and the
  reset.
**/
typedef
EFI_STATUS
(EFIAPI *EXTRAS_USB_DEVICE_PORT_GET_STATE)(
  IN  EXTRAS_USB_DEVICE_PORT_PROTOCOL  *This,
  OUT EXTRAS_USB_DEVICE_PORT_STATE     *State
  );

/**
  Bring up the PHYs for what is plugged in, reset the controller core, put it
  in device mode and tell it that VBUS is there.  The controller is stopped
  when this is called.

  @param  SuperSpeed  On input, whether SuperSpeed is wanted.  On output,
                      whether the SuperSpeed PHY is up; high speed still
                      works when it is not.
**/
typedef
EFI_STATUS
(EFIAPI *EXTRAS_USB_DEVICE_PORT_CONNECT)(
  IN     EXTRAS_USB_DEVICE_PORT_PROTOCOL  *This,
  IN OUT BOOLEAN                          *SuperSpeed
  );

/**
  The cable is gone, or the mode ends: tell the controller that VBUS is not
  there.  The controller is stopped when this is called.
**/
typedef
VOID
(EFIAPI *EXTRAS_USB_DEVICE_PORT_DISCONNECT)(
  IN EXTRAS_USB_DEVICE_PORT_PROTOCOL  *This
  );

struct _EXTRAS_USB_DEVICE_PORT_PROTOCOL {
  UINT32                               Revision;
  UINTN                                Dwc3Base;           // xHCI base; the DWC3 registers are at +0xC100
  BOOLEAN                              SuperSpeedLanes;    // the board wires them
  EXTRAS_USB_CONNECTOR                 Connector;
  CONST CHAR16                         *Marking;           // printed next to it on the board, or NULL
  CONST CHAR8                          *Serial;            // of this board: 12 or more of 0-9, A-F
  EXTRAS_USB_DEVICE_PORT_ENTER         Enter;
  EXTRAS_USB_DEVICE_PORT_GET_STATE     GetState;
  EXTRAS_USB_DEVICE_PORT_CONNECT       Connect;
  EXTRAS_USB_DEVICE_PORT_DISCONNECT    Disconnect;
};

extern EFI_GUID  gExtrasUsbDevicePortProtocolGuid;

#endif
