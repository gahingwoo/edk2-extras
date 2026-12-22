/** @file
 *
 *  UsbDiskModeDxe: a DesignWare USB 3 controller (DWC3) as a USB device.
 *
 *  Polled, no interrupts.  One function with a bulk pipe in each direction,
 *  which this driver offers as a USB_DISK_PIPE.
 *
 *  Copyright (c) 2026, Jiaxing Hu <gahing@gahingwoo.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#ifndef DWC3_DEVICE_H_
#define DWC3_DEVICE_H_

#include "UsbDiskCore.h"

//
// Transfer request block, in memory the controller and the CPU both see
// uncached.
//
typedef struct {
  UINT32    AddressLow;
  UINT32    AddressHigh;
  UINT32    Size;                        // 23:0 bytes left, 31:28 status
  UINT32    Control;
} DWC3_TRB;

#define DWC3_EVENT_BUFFER_SIZE  SIZE_4KB
#define DWC3_DMA_PAGES          2        // the event buffer, then DWC3_SHARED

typedef struct {
  DWC3_TRB    Trb[4];                    // one per physical endpoint
  UINT8       Setup[64];
  UINT8       Control[1024];             // control data, whole 512-byte packets
} DWC3_SHARED;

//
// Physical endpoints: twice the USB endpoint number, plus 1 for IN.
//
#define EP_CONTROL_OUT  0
#define EP_CONTROL_IN   1
#define EP_BULK_OUT     2
#define EP_BULK_IN      3
#define EP_COUNT        4

typedef struct {
  BOOLEAN    Active;                     // the controller owns the TRB
  UINT8      Resource;                   // of the active transfer
  VOID       *Buffer;
  UINT32     Length;                     // as programmed
  UINT32     Done;                       // bytes moved by the last transfer
  BOOLEAN    BusError;                   // it hit a memory bus error: the data is not to be used
} DWC3_ENDPOINT;

typedef enum {
  ControlSetup,                          // waiting for a request
  ControlData,                           // its data moves
  ControlStatusWait,                     // until the host starts the status stage
  ControlStatus
} DWC3_CONTROL_STATE;

typedef struct {
  UINTN                 Base;
  USB_FUNCTION          Function;
  USB_DISK_PIPE         Pipe;

  /**
    Called over and over while a transfer is waited for.  EFI_ABORTED ends
    the wait and the mode.
  **/
  EFI_STATUS            (*Idle)(VOID *Context);
  VOID                  *IdleContext;

  BOOLEAN               Running;
  BOOLEAN               Suspended;       // the bus is idle: PC asleep, or no cable
  BOOLEAN               Connected;       // a speed was agreed
  UINT32                Generation;      // counts everything that voids a command
  UINT32                CommandGeneration;

  DWC3_ENDPOINT         Ep[EP_COUNT];
  DWC3_CONTROL_STATE    ControlState;
  UINT8                 ControlDataEp;   // of the data stage
  UINT8                 ControlStatusEp;
  BOOLEAN               ControlThreeStage;

  volatile UINT32       *Events;
  UINTN                 EventOffset;
  DWC3_SHARED           *Shared;

  //
  // For the log and the page.
  //
  UINT32                Resets;
  UINT32                Connects;
  UINT32                Configured;      // times
  UINT32                LinkErrors;
  CONST CHAR8           *Failed;         // the step Dwc3DeviceStart stopped at
} DWC3_DEVICE;

/**
  Take the controller at Base, which the platform has put in device mode,
  with its clocks and PHYs running, and appear on the bus.

  Device->Function must be filled in: identity and SuperSpeedCapable.

  @param  Dma  DWC3_DMA_PAGES pages, uncached for the CPU.

  @retval EFI_NOT_FOUND     No DWC3 there.
  @retval EFI_TIMEOUT       The controller did not come out of reset or did
                            not take a command; Device->Failed names it.
**/
EFI_STATUS
Dwc3DeviceStart (
  IN OUT DWC3_DEVICE  *Device,
  IN     UINTN        Base,
  IN     VOID         *Dma
  );

/**
  Leave the bus.  The host sees the cable pulled.
**/
VOID
Dwc3DeviceStop (
  IN OUT DWC3_DEVICE  *Device
  );

/**
  Handle what the controller has to say.  Call it often.
**/
VOID
Dwc3DevicePoll (
  IN OUT DWC3_DEVICE  *Device
  );

#endif
