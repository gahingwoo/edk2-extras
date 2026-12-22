/** @file
 *
 *  UsbDiskModeDxe: when to give up on SuperSpeed.
 *
 *  A cable without the SuperSpeed wires needs nothing: the controller then
 *  connects at high speed by itself.  What does need help is a link that
 *  trains and does not work: a bad contact, a bad cable or hub, lanes the
 *  wrong way round.  Two signs of it:
 *
 *    - plugged in, and LINK_WATCH_SETTLE_MS later still not configured;
 *    - commands voided by a bus reset, LINK_WATCH_DROPS of them within
 *      LINK_WATCH_WINDOW_MS.
 *
 *  Then the device leaves the bus and comes back at high speed only.
 *
 *  Copyright (c) 2026, Jiaxing Hu <gahing@gahingwoo.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#ifndef LINK_WATCH_H_
#define LINK_WATCH_H_

#define LINK_WATCH_SETTLE_MS  12000
#define LINK_WATCH_DROPS      4
#define LINK_WATCH_WINDOW_MS  30000

typedef enum {
  LinkWatchKeep,
  LinkWatchHighSpeed
} LINK_WATCH_ANSWER;

typedef struct {
  UINT64     PluggedAt;                  // ms
  UINT64     WindowAt;
  UINT32     WindowDrops;                // Drops when the window began
  BOOLEAN    Plugged;
  BOOLEAN    WasConfigured;
} LINK_WATCH;

STATIC inline
VOID
LinkWatchStart (
  OUT LINK_WATCH  *Watch,
  IN  UINT64      Now
  )
{
  ZeroMem (Watch, sizeof (*Watch));
  Watch->PluggedAt = Now;
  Watch->WindowAt  = Now;
}

/**
  @param  Now         Milliseconds, from any start.
  @param  Plugged     The bus is not idle: a host is there.
  @param  Configured  The host uses the disk.
  @param  Connects    Times a speed was agreed, for a link that never settles.
  @param  Drops       Commands voided by a bus reset.
**/
STATIC inline
LINK_WATCH_ANSWER
LinkWatchCheck (
  IN OUT LINK_WATCH  *Watch,
  IN     UINT64      Now,
  IN     BOOLEAN     Plugged,
  IN     BOOLEAN     Configured,
  IN     UINT32      Connects,
  IN     UINT32      Drops
  )
{
  if (Configured) {
    Watch->WasConfigured = TRUE;
  }

  if (!Plugged || !Watch->Plugged) {
    Watch->Plugged   = Plugged;
    Watch->PluggedAt = Now;
  }

  if (Now - Watch->WindowAt > LINK_WATCH_WINDOW_MS) {
    Watch->WindowAt    = Now;
    Watch->WindowDrops = Drops;
  }

  if (Drops - Watch->WindowDrops >= LINK_WATCH_DROPS) {
    return LinkWatchHighSpeed;
  }

  if (Plugged && !Watch->WasConfigured && (Connects != 0) && (Now - Watch->PluggedAt > LINK_WATCH_SETTLE_MS)) {
    return LinkWatchHighSpeed;
  }

  return LinkWatchKeep;
}

#endif
