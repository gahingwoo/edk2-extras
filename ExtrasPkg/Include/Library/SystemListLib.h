/** @file
 *
 *  The list of systems to start, on the screen and on a serial console, and
 *  the keys, touches and clicks that choose from it.  What is listed, in
 *  which language, and what is then started is the platform's.
 *
 *  On a screen it is drawn through the GOP with the glyphs of the HII
 *  simple font, enlarged to suit the screen (ListScreen.h has the layout and
 *  the painting).  A console without a screen gets it as plain text, one
 *  entry a line:
 *
 *    > 1. Windows 11 (eMMC)  default
 *
 *  Copyright (c) 2026, Jiaxing Hu <gahing@gahingwoo.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#ifndef SYSTEM_LIST_LIB_H_
#define SYSTEM_LIST_LIB_H_

#define SYSTEM_LIST_MAX  16

//
// Says where an entry leads: an arrow, drawn on a screen, ">>" or "<<" on a
// text console.
//
typedef enum {
  SystemListNoMark,   // it starts something
  SystemListOpens,    // another list or a menu: at the right end of the row
  SystemListBack      // back to the list before: in front of the name
} SYSTEM_LIST_MARK;

//
// Texts may have the \wide and \narrow markers of HII strings.
//
typedef struct {
  CONST CHAR16    *Name;
  CONST CHAR16    *ShortName;   // for a screen too narrow for Name, or NULL
  CONST CHAR16    *Note;        // dimmer, behind the name, or NULL
  CONST CHAR16    *ShortNote;   // or NULL
  BOOLEAN         NewGroup;     // a gap before it
  UINT8           Mark;         // SYSTEM_LIST_MARK
} SYSTEM_LIST_ITEM;

typedef struct {
  CONST CHAR16              *Title;
  CONST CHAR16              *Countdown;   // as long as it gets, or NULL: there is none
  CONST CHAR16              *Hint;        // one line: the keys
  CONST CHAR16              *Board;       // beside the logo: the name of the board,
  CONST CHAR16              *Version;     // the firmware's version,
  CONST CHAR16              *Link;        // where it comes from,
  CONST CHAR16              *LinkMore;    // on a second line; NULL: none
  CONST UINT32              *Qr;          // a QR code of the link, or NULL: a row of modules
  UINTN                     QrSize;       // each, the leftmost in bit QrSize - 1; dark is 1
  CONST SYSTEM_LIST_ITEM    *Items;
  UINTN                     Count;        // 1 to SYSTEM_LIST_MAX
  BOOLEAN                   Touch;        // a touch screen drives the keys: high rows
} SYSTEM_LIST;

typedef enum {
  SystemListTick,     // Timer was signalled
  SystemListKey,      // *Key was typed (a touch gesture other than a tap too)
  SystemListPick,     // *Item was tapped, or clicked
  SystemListTouch,    // somebody is there: a finger, or the mouse moved
  SystemListError
} SYSTEM_LIST_EVENT;

typedef struct {
  UINTN    ScreenWidth, ScreenHeight;     // 0: no screen
  UINTN    Scale;
  UINTN    LogoX, LogoY, LogoWidth, LogoHeight;   // LogoWidth 0: not shown
  UINTN    Visible;                       // entries shown at once
  UINTN    ListX, ListY, RowHeight;       // the bar on the first of them
} SYSTEM_LIST_PLACE;

typedef struct _SYSTEM_LIST_VIEW SYSTEM_LIST_VIEW;

/**
  Get ready to show List, which has to stay as it is until SystemListClose.
  Nothing is on the screen before the first SystemListDraw.

  @param[in]  List   what to show
  @param[out] View   for the other functions
  @param[out] Place  where it will be, for the log; optional
**/
EFI_STATUS
EFIAPI
SystemListOpen (
  IN  CONST SYSTEM_LIST  *List,
  OUT SYSTEM_LIST_VIEW   **View,
  OUT SYSTEM_LIST_PLACE  *Place  OPTIONAL
  );

/**
  Show the list, or what has changed since the last call.

  @param[in] View       from SystemListOpen
  @param[in] Choice     the entry Enter starts
  @param[in] Countdown  the line under the title, NULL for an empty one
**/
VOID
EFIAPI
SystemListDraw (
  IN SYSTEM_LIST_VIEW  *View,
  IN UINTN             Choice,
  IN CONST CHAR16      *Countdown  OPTIONAL
  );

/**
  Something else was on the screen: the next SystemListDraw draws it all.
**/
VOID
EFIAPI
SystemListRefresh (
  IN SYSTEM_LIST_VIEW  *View
  );

/**
  Wait for Timer or for somebody.

  @param[out] Key   with SystemListKey
  @param[out] Item  with SystemListPick
**/
SYSTEM_LIST_EVENT
EFIAPI
SystemListWait (
  IN  SYSTEM_LIST_VIEW  *View,
  IN  EFI_EVENT         Timer,
  OUT EFI_INPUT_KEY     *Key,
  OUT UINTN             *Item
  );

/**
  Take the list away and free View.

  @param[in] LogoFollows  the caller puts the boot logo up next
                          (BootLogoEnableLogo): its place is left as it is,
                          so that the screen is never all black in between
**/
VOID
EFIAPI
SystemListClose (
  IN SYSTEM_LIST_VIEW  *View,
  IN BOOLEAN           LogoFollows
  );

#endif
