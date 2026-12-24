/** @file
 *
 *  When a press of the power key counts.  Plain C with no EDK2 header, so that
 *  scripts/tests/power-key-host checks it.
 *
 *  Copyright (c) 2026, Jiaxing Hu <gahing@gahingwoo.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#ifndef HOLD_PLAN_H_
#define HOLD_PLAN_H_

#ifndef HOLD_INLINE
#define HOLD_INLINE  static inline
#endif

#define HOLD_POLL_MS     100
#define HOLD_MS          1000
#define HOLD_MIN_DOWN    8     // looks that found it down: two taps far apart are not a hold
#define HOLD_MIN_UP      2     // looks that found it up, before the first press counts

typedef enum {
  HoldKeyUp,
  HoldKeyDown,
  HoldKeyUnknown               // the bus was busy, or the PMIC did not answer
} HOLD_KEY;

typedef struct {
  unsigned int          Ups;
  unsigned int          Downs;
  unsigned long long    Since;   // ms, the first look of this press
  int                   Armed;   // was seen up: the press that switched the board on is over
  int                   Spent;   // this press has counted
} HOLD_PLAN;

/**
  One look at the key.  1: it has been held long enough, once per press.
**/
HOLD_INLINE int
HoldLook (
  HOLD_PLAN           *Plan,
  HOLD_KEY            Key,
  unsigned long long  NowMs
  )
{
  if (Key == HoldKeyUnknown) {
    return 0;
  }

  if (Key == HoldKeyUp) {
    Plan->Downs = 0;
    Plan->Spent = 0;
    if (Plan->Ups < HOLD_MIN_UP) {
      Plan->Ups++;
    }

    if (Plan->Ups >= HOLD_MIN_UP) {
      Plan->Armed = 1;
    }

    return 0;
  }

  if (!Plan->Armed) {
    Plan->Ups = 0;
    return 0;
  }

  if (Plan->Downs == 0) {
    Plan->Since = NowMs;
  }

  if (Plan->Downs < HOLD_MIN_DOWN) {
    Plan->Downs++;
  }

  if (Plan->Spent || (Plan->Downs < HOLD_MIN_DOWN) || (NowMs - Plan->Since < HOLD_MS)) {
    return 0;
  }

  Plan->Spent = 1;
  return 1;
}

#endif
