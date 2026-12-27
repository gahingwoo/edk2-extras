/** @file
 *
 *  See Include/Library/SystemListLib.h.
 *
 *  Every part is painted in memory and then copied to the screen in one
 *  Blt, and only a part that has changed: the frame buffer is not cached,
 *  and slower still when the picture is turned.  The console splitter's GOP
 *  is used, as the boot logo does, so every screen of the console shows it;
 *  the on-screen keyboard and the mouse cursor stay on top (they are layers
 *  over that Blt).
 *
 *  Copyright (c) 2026, Jiaxing Hu <gahing@gahingwoo.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#include <Uefi.h>
#include <Guid/ConsoleOutDevice.h>
#include <Guid/MdeModuleHii.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PrintLib.h>
#include <Library/SystemListLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/AbsolutePointer.h>
#include <Protocol/GraphicsOutput.h>
#include <Protocol/HiiFont.h>
#include <Protocol/PlatformLogo.h>
#include <Protocol/SimpleTextIn.h>
#include <Protocol/SimpleTextOut.h>

#include "ListScreen.h"

STATIC_ASSERT (SYSTEM_LIST_MAX == LS_MAX_ITEMS, "SystemListLib.h and ListScreen.h");
STATIC_ASSERT ((SystemListOpens == LS_OPENS) && (SystemListBack == LS_BACK), "SystemListLib.h and ListScreen.h");
STATIC_ASSERT (EFI_GLYPH_HEIGHT == LS_CELL_H, "ListScreen.h cells");
STATIC_ASSERT (EFI_GLYPH_WIDTH == LS_CELL_W, "ListScreen.h cells");
STATIC_ASSERT (sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL) == sizeof (ls_u32), "ListScreen.h pixels");

//
// The on-screen keyboard's clicks as text cells, of an 8 x 19 grid in the
// middle of the picture.  A copy of DISPLAY_POINTER_CLICK_PROTOCOL
// (Include/Protocol/RockchipOnScreenKeyboard.h), so that this library can be
// copied into a tree that builds without ExtrasPkg; GUID and layout must stay
// the same.
//
typedef struct _LIST_POINTER_CLICK LIST_POINTER_CLICK;

typedef
EFI_STATUS
(EFIAPI *LIST_POINTER_GET_CLICK)(
  IN  LIST_POINTER_CLICK  *This,
  OUT UINTN               *Column,
  OUT UINTN               *Row
  );

typedef
VOID
(EFIAPI *LIST_POINTER_SET_READING)(
  IN LIST_POINTER_CLICK  *This,
  IN BOOLEAN             Reading
  );

typedef
EFI_STATUS
(EFIAPI *LIST_POINTER_GET_POSITION)(
  IN  LIST_POINTER_CLICK  *This,
  OUT UINTN               *Column,
  OUT UINTN               *Row,
  OUT UINT32              *Moves
  );

struct _LIST_POINTER_CLICK {
  UINT32                       Revision;
  EFI_EVENT                    WaitForClick;
  LIST_POINTER_GET_CLICK       GetClick;
  LIST_POINTER_SET_READING     SetReading;
  LIST_POINTER_GET_POSITION    GetPosition;    // revision 2
  EFI_EVENT                    WaitForMove;    // revision 2
};

STATIC EFI_GUID  mListPointerClickGuid =
{
  0x5b0d2c6e, 0x8e41, 0x4b7a, { 0x9f, 0x13, 0x2a, 0x6c, 0x70, 0x4e, 0xd1, 0x95 }
};

//
// The glyphs seen so far.  A list needs some 100.
//
#define LIST_GLYPHS     256
#define LIST_LINE_SIZE  256       // CHAR16s of a line on a text console

typedef struct {
  CHAR16      Char;
  BOOLEAN     Missing;
  LS_GLYPH    Glyph;
} LIST_GLYPH;

struct _SYSTEM_LIST_VIEW {
  CONST SYSTEM_LIST                *List;
  LS_ITEM                          Items[SYSTEM_LIST_MAX];
  LS_INPUT                         In;
  LS_LAYOUT                        L;
  EFI_GRAPHICS_OUTPUT_PROTOCOL     *Gop;            // NULL: no screen
  EFI_HII_FONT_PROTOCOL            *Font;
  LIST_GLYPH                       Glyphs[LIST_GLYPHS];
  UINTN                            GlyphCount;
  EFI_IMAGE_INPUT                  Logo;            // Bitmap NULL: none
  UINTN                            LogoLeft;
  UINTN                            LogoTop;
  BOOLEAN                          LogoCentred;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL    *Buffer;         // for the largest part
  UINTN                            BufferPixels;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL    *Frame;          // the whole box, while all of it is drawn

  BOOLEAN                          Drawn;
  UINTN                            First;           // the first entry shown
  UINTN                            Choice;
  CHAR16                           Countdown[LIST_LINE_SIZE];

  EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  **Text;          // consoles without a screen
  UINTN                            TextCount;

  LIST_POINTER_CLICK               *Click;          // NULL: no on-screen keyboard
  BOOLEAN                          Watch;           // revision 2
  UINT32                           Moves;
  EFI_ABSOLUTE_POINTER_PROTOCOL    *Touch;          // NULL: no touch keys driver
  BOOLEAN                          TouchDown;
  BOOLEAN                          TapEnded;        // the finger is up; its Enter, if a tap, is next
  UINTN                            TapItem;         // where it came down, or Count
};

/**
  LS_GET_GLYPH: a glyph of the HII simple font.
**/
STATIC
CONST LS_GLYPH *
ListGlyph (
  IN VOID    *Context,
  IN ls_u16  Char
  )
{
  SYSTEM_LIST_VIEW  *View;
  LIST_GLYPH        *Slot;
  EFI_IMAGE_OUTPUT  *Image;
  UINTN             Index;
  UINTN             X;
  UINTN             Y;

  View = Context;
  for (Index = 0; Index < View->GlyphCount; Index++) {
    if (View->Glyphs[Index].Char == Char) {
      return View->Glyphs[Index].Missing ? NULL : &View->Glyphs[Index].Glyph;
    }
  }

  //
  // The last place is used again and again once the others are taken.
  //
  Slot = &View->Glyphs[MIN (View->GlyphCount, LIST_GLYPHS - 1)];
  if (View->GlyphCount < LIST_GLYPHS) {
    View->GlyphCount++;
  }

  ZeroMem (Slot, sizeof (*Slot));
  Slot->Char    = Char;
  Slot->Missing = TRUE;
  Image         = NULL;
  if ((View->Font->GetGlyph (View->Font, Char, NULL, &Image, NULL) == EFI_SUCCESS) && (Image != NULL) &&
      (Image->Image.Bitmap != NULL) && (Image->Height == LS_CELL_H) &&
      ((Image->Width == LS_CELL_W) || (Image->Width == 2 * LS_CELL_W)))
  {
    Slot->Missing     = FALSE;
    Slot->Glyph.Width = Image->Width;
    for (Y = 0; Y < LS_CELL_H; Y++) {
      for (X = 0; X < Image->Width; X++) {
        if ((*(UINT32 *)&Image->Image.Bitmap[Y * Image->Width + X] & 0xFFFFFF) != 0) {
          Slot->Glyph.Rows[Y] |= (UINT16)(1 << (Image->Width - 1 - X));
        }
      }
    }
  }

  if (Image != NULL) {
    if (Image->Image.Bitmap != NULL) {
      FreePool (Image->Image.Bitmap);
    }

    FreePool (Image);
  }

  return Slot->Missing ? NULL : &Slot->Glyph;
}

/**
  The board's logo without its black border.
**/
STATIC
VOID
ListReadLogo (
  IN OUT SYSTEM_LIST_VIEW  *View
  )
{
  EDKII_PLATFORM_LOGO_PROTOCOL           *PlatformLogo;
  EDKII_PLATFORM_LOGO_DISPLAY_ATTRIBUTE  Attribute;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL          *Pixel;
  UINT32                                 Instance;
  INTN                                   OffsetX;
  INTN                                   OffsetY;
  UINTN                                  X;
  UINTN                                  Y;
  UINTN                                  Right;
  UINTN                                  Bottom;

  Instance = 0;
  if (EFI_ERROR (gBS->LocateProtocol (&gEdkiiPlatformLogoProtocolGuid, NULL, (VOID **)&PlatformLogo)) ||
      EFI_ERROR (PlatformLogo->GetImage (PlatformLogo, &Instance, &View->Logo, &Attribute, &OffsetX, &OffsetY)))
  {
    ZeroMem (&View->Logo, sizeof (View->Logo));
    return;
  }

  View->LogoCentred = (BOOLEAN)((Attribute == EdkiiPlatformLogoDisplayAttributeCenter) && (OffsetX == 0) && (OffsetY == 0));
  View->LogoLeft    = View->Logo.Width;
  View->LogoTop     = View->Logo.Height;
  Right             = 0;
  Bottom            = 0;
  Pixel             = View->Logo.Bitmap;
  for (Y = 0; Y < View->Logo.Height; Y++) {
    for (X = 0; X < View->Logo.Width; X++, Pixel++) {
      if ((Pixel->Red | Pixel->Green | Pixel->Blue) >= 0x10) {
        View->LogoLeft = MIN (View->LogoLeft, X);
        View->LogoTop  = MIN (View->LogoTop, Y);
        Right          = MAX (Right, X + 1);
        Bottom         = MAX (Bottom, Y + 1);
      }
    }
  }

  if (Right != 0) {
    View->In.LogoW = (ls_u32)(Right - View->LogoLeft);
    View->In.LogoH = (ls_u32)(Bottom - View->LogoTop);
  }
}

/**
  The screen, its font, and the layout.  Without them Gop stays NULL.
**/
STATIC
VOID
ListOpenScreen (
  IN OUT SYSTEM_LIST_VIEW  *View
  )
{
  EFI_GRAPHICS_OUTPUT_PROTOCOL  *Gop;
  CONST SYSTEM_LIST             *List;
  LS_INPUT                      *In;
  LS_LAYOUT                     *L;
  UINTN                         Index;

  if (EFI_ERROR (gBS->HandleProtocol (gST->ConsoleOutHandle, &gEfiGraphicsOutputProtocolGuid, (VOID **)&Gop)) ||
      (Gop->Mode == NULL) || (Gop->Mode->Info == NULL) ||
      EFI_ERROR (gBS->LocateProtocol (&gEfiHiiFontProtocolGuid, NULL, (VOID **)&View->Font)))
  {
    return;
  }

  List = View->List;
  for (Index = 0; Index < List->Count; Index++) {
    View->Items[Index].Name      = List->Items[Index].Name;
    View->Items[Index].ShortName = List->Items[Index].ShortName;
    View->Items[Index].Note      = List->Items[Index].Note;
    View->Items[Index].ShortNote = List->Items[Index].ShortNote;
    View->Items[Index].NewGroup  = List->Items[Index].NewGroup;
    View->Items[Index].Mark      = List->Items[Index].Mark;
  }

  In            = &View->In;
  L             = &View->L;
  In->ScreenW   = Gop->Mode->Info->HorizontalResolution;
  In->ScreenH   = Gop->Mode->Info->VerticalResolution;
  In->Touch     = List->Touch;
  In->Keyboard  = (View->Click != NULL);
  In->Title     = List->Title;
  In->Countdown = List->Countdown;
  In->Hint      = List->Hint;
  In->Info[0]   = List->Board;
  In->Info[1]   = List->Version;
  In->Info[2]   = List->Link;
  In->Info[3]   = List->LinkMore;
  In->Qr        = List->Qr;
  In->QrSize    = (List->Qr != NULL) ? (ls_u32)List->QrSize : 0;
  In->Items     = View->Items;
  In->Count     = (ls_u32)List->Count;
  In->Get       = ListGlyph;
  In->Context   = View;
  ListReadLogo (View);
  if (!LsLayout (In, L)) {
    return;
  }

  View->BufferPixels = MAX ((UINTN)L->BoxW * MAX (L->RowH, L->Scale * LS_CELL_H), (UINTN)L->LogoW * L->LogoH);
  View->BufferPixels = MAX (View->BufferPixels, (UINTN)L->QrW * L->QrW);
  View->Buffer       = AllocatePool (View->BufferPixels * sizeof (*View->Buffer));
  if (View->Buffer != NULL) {
    View->Gop = Gop;
  }
}

/**
  The consoles that are not a screen: a serial port.
**/
STATIC
VOID
ListOpenText (
  IN OUT SYSTEM_LIST_VIEW  *View
  )
{
  EFI_HANDLE                       *Handles;
  EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *Text;
  VOID                             *Interface;
  UINTN                            Count;
  UINTN                            Index;

  if (EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiConsoleOutDeviceGuid, NULL, &Count, &Handles))) {
    return;
  }

  View->Text = AllocatePool (Count * sizeof (*View->Text));
  for (Index = 0; (Index < Count) && (View->Text != NULL); Index++) {
    if ((Handles[Index] != gST->ConsoleOutHandle) &&
        EFI_ERROR (gBS->HandleProtocol (Handles[Index], &gEfiGraphicsOutputProtocolGuid, &Interface)) &&
        !EFI_ERROR (gBS->HandleProtocol (Handles[Index], &gEfiSimpleTextOutProtocolGuid, (VOID **)&Text)))
    {
      View->Text[View->TextCount++] = Text;
    }
  }

  FreePool (Handles);
}

/**
  The on-screen keyboard's clicks (it owns the mice and USB touch screens),
  and the touch keys driver's own pointer: the handle with both a text input
  and an absolute pointer, which the keyboard does not read itself.
**/
STATIC
VOID
ListOpenPointers (
  IN OUT SYSTEM_LIST_VIEW  *View
  )
{
  EFI_HANDLE                     *Handles;
  EFI_ABSOLUTE_POINTER_PROTOCOL  *Touch;
  VOID                           *Interface;
  UINTN                          Count;
  UINTN                          Index;
  UINTN                          Column;
  UINTN                          Row;

  View->TapItem = View->List->Count;
  if (EFI_ERROR (gBS->LocateProtocol (&mListPointerClickGuid, NULL, (VOID **)&View->Click)) ||
      (View->Click->WaitForClick == NULL))
  {
    View->Click = NULL;
  } else {
    View->Click->SetReading (View->Click, TRUE);
    if ((View->Click->Revision >= 2) && (View->Click->GetPosition != NULL) && (View->Click->WaitForMove != NULL)) {
      View->Watch = TRUE;
      View->Click->GetPosition (View->Click, &Column, &Row, &View->Moves);   // where moves count from
    }
  }

  if (EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiAbsolutePointerProtocolGuid, NULL, &Count, &Handles))) {
    return;
  }

  for (Index = 0; Index < Count; Index++) {
    if ((Handles[Index] != gST->ConsoleInHandle) &&
        !EFI_ERROR (gBS->HandleProtocol (Handles[Index], &gEfiSimpleTextInProtocolGuid, &Interface)) &&
        !EFI_ERROR (gBS->HandleProtocol (Handles[Index], &gEfiAbsolutePointerProtocolGuid, (VOID **)&Touch)) &&
        (Touch->WaitForInput != NULL) && (Touch->Mode != NULL))
    {
      View->Touch = Touch;
      break;
    }
  }

  FreePool (Handles);
}

EFI_STATUS
EFIAPI
SystemListOpen (
  IN  CONST SYSTEM_LIST  *List,
  OUT SYSTEM_LIST_VIEW   **View,
  OUT SYSTEM_LIST_PLACE  *Place  OPTIONAL
  )
{
  SYSTEM_LIST_VIEW  *New;

  if ((List->Count == 0) || (List->Count > SYSTEM_LIST_MAX)) {
    return EFI_INVALID_PARAMETER;
  }

  New = AllocateZeroPool (sizeof (*New));
  if (New == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  New->List = List;
  gST->ConOut->EnableCursor (gST->ConOut, FALSE);
  ListOpenPointers (New);
  ListOpenScreen (New);
  ListOpenText (New);

  if (Place != NULL) {
    ZeroMem (Place, sizeof (*Place));
    if (New->Gop != NULL) {
      Place->ScreenWidth  = New->In.ScreenW;
      Place->ScreenHeight = New->In.ScreenH;
      Place->Scale        = New->L.Scale;
      Place->LogoX        = New->L.LogoX;
      Place->LogoY        = New->L.LogoY;
      Place->LogoWidth    = New->L.LogoW;
      Place->LogoHeight   = New->L.LogoH;
      Place->Visible      = New->L.Visible;
      Place->ListX        = New->L.BoxX;
      Place->ListY        = New->L.ListY;
      Place->RowHeight    = New->L.RowH;
    }
  }

  *View = New;
  return EFI_SUCCESS;
}

STATIC
VOID
ListBlack (
  IN SYSTEM_LIST_VIEW  *View,
  IN UINTN             X,
  IN UINTN             Y,
  IN UINTN             Width,
  IN UINTN             Height
  )
{
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Black;

  if ((Width != 0) && (Height != 0) && (View->Frame == NULL)) {
    ZeroMem (&Black, sizeof (Black));
    View->Gop->Blt (View->Gop, &Black, EfiBltVideoFill, 0, 0, X, Y, Width, Height, 0);
  }
}

/**
  Black everywhere but in a rectangle.
**/
STATIC
VOID
ListBlackAround (
  IN SYSTEM_LIST_VIEW  *View,
  IN UINTN             X,
  IN UINTN             Y,
  IN UINTN             Width,
  IN UINTN             Height
  )
{
  ListBlack (View, 0, 0, View->In.ScreenW, Y);
  ListBlack (View, 0, Y, X, Height);
  ListBlack (View, X + Width, Y, View->In.ScreenW - X - Width, Height);
  ListBlack (View, 0, Y + Height, View->In.ScreenW, View->In.ScreenH - Y - Height);
}

STATIC
VOID
ListShow (
  IN SYSTEM_LIST_VIEW  *View,
  IN CONST LS_CANVAS   *Canvas,
  IN UINTN             X,
  IN UINTN             Y
  )
{
  UINTN  Row;

  if (View->Frame == NULL) {
    View->Gop->Blt (View->Gop, View->Buffer, EfiBltBufferToVideo, 0, 0, X, Y, Canvas->W, Canvas->H, 0);
    return;
  }

  for (Row = 0; Row < Canvas->H; Row++) {
    CopyMem (
      &View->Frame[(Y - View->L.Top + Row) * View->L.BoxW + X - View->L.BoxX],
      &View->Buffer[Row * Canvas->W],
      Canvas->W * sizeof (*View->Buffer)
      );
  }
}

STATIC
VOID
ListShowLine (
  IN SYSTEM_LIST_VIEW  *View,
  IN UINTN             Y,
  IN CONST CHAR16      *Text,
  IN UINT32            Color
  )
{
  LS_CANVAS  Canvas;

  Canvas.Pixels = (ls_u32 *)View->Buffer;
  Canvas.W      = View->L.TextW;
  Canvas.H      = LS_CELL_H * View->L.Scale;
  LsPaintLine (&Canvas, &View->In, &View->L, Text, Color);
  ListShow (View, &Canvas, View->L.TextX, Y);
}

STATIC
VOID
ListShowRow (
  IN SYSTEM_LIST_VIEW  *View,
  IN UINTN             Index
  )
{
  LS_CANVAS  Canvas;

  if ((Index < View->First) || (Index >= View->First + View->L.Visible)) {
    return;
  }

  Canvas.Pixels = (ls_u32 *)View->Buffer;
  Canvas.W      = View->L.BoxW;
  Canvas.H      = View->L.RowH;
  LsPaintRow (&Canvas, &View->In, &View->L, (ls_u32)Index, Index == View->Choice);
  ListShow (View, &Canvas, View->L.BoxX, LsRowY (&View->In, &View->L, (ls_u32)View->First, (ls_u32)Index));
}

/**
  The entries, and the arrows when there are more above or below.
**/
STATIC
VOID
ListShowRows (
  IN SYSTEM_LIST_VIEW  *View
  )
{
  STATIC CONST CHAR16  Up[]   = { ARROW_UP, 0 };
  STATIC CONST CHAR16  Down[] = { ARROW_DOWN, 0 };
  LS_LAYOUT            *L;
  UINTN                Index;
  UINTN                Y;
  UINTN                Below;

  L     = &View->L;
  Below = L->HintY;
  if (L->ArrowGap != 0) {
    //
    // Scrolled: the gaps between the groups are somewhere else now.
    //
    ListShowLine (View, L->ListY - L->ArrowGap, (View->First != 0) ? Up : L"", LS_DIM);
    for (Index = View->First + 1; Index < View->First + L->Visible; Index++) {
      if (View->In.Items[Index].NewGroup) {
        Y = LsRowY (&View->In, L, (ls_u32)View->First, (ls_u32)Index);
        ListBlack (View, L->BoxX, Y - L->GroupGap, L->BoxW, L->GroupGap);
      }
    }

    Y = LsRowY (&View->In, L, (ls_u32)View->First, (ls_u32)(View->First + L->Visible - 1)) + L->RowH;
    ListBlack (View, L->BoxX, Y, L->BoxW, Below - Y);
    if (View->First + L->Visible < View->In.Count) {
      ListShowLine (View, Y, Down, LS_DIM);
    }
  }

  for (Index = View->First; Index < View->First + L->Visible; Index++) {
    ListShowRow (View, Index);
  }
}

/**
  All of it: put together in memory and shown at once, and only then is the
  rest of the screen cleared.  So what was there, the boot logo, is replaced
  without a black screen in between.
**/
STATIC
VOID
ListShowAll (
  IN SYSTEM_LIST_VIEW  *View
  )
{
  LS_LAYOUT  *L;
  LS_CANVAS  Canvas;
  UINTN      Index;

  L             = &View->L;
  Canvas.Pixels = (ls_u32 *)View->Buffer;
  View->Frame   = AllocateZeroPool ((UINTN)L->BoxW * (L->Bottom - L->Top) * sizeof (*View->Frame));
  ListBlack (View, 0, 0, View->In.ScreenW, View->In.ScreenH);   // only without the memory
  if (L->LogoW != 0) {
    Canvas.W = L->LogoW;
    Canvas.H = L->LogoH;
    LsPaintLogo (
      &Canvas,
      (ls_u32 *)&View->Logo.Bitmap[View->LogoTop * View->Logo.Width + View->LogoLeft],
      View->Logo.Width,
      View->In.LogoW,
      View->In.LogoH
      );
    ListShow (View, &Canvas, L->LogoX, L->LogoY);
  }

  Canvas.W = L->InfoW;
  Canvas.H = LS_CELL_H * L->Scale;
  for (Index = 0; Index < L->InfoLines; Index++) {
    LsPaintInfo (&Canvas, &View->In, L, (ls_u32)Index);
    ListShow (View, &Canvas, L->InfoX, L->InfoY + Index * Canvas.H);
  }

  if (L->QrW != 0) {
    Canvas.W = L->QrW;
    Canvas.H = L->QrW;
    LsPaintQr (&Canvas, &View->In, L);
    ListShow (View, &Canvas, L->QrX, L->QrY);
  }

  ListShowLine (View, L->TitleY, View->In.Title, LS_TITLE);
  ListShowLine (View, L->CountdownY, View->Countdown, LS_DIM);
  ListShowRows (View);
  ListShowLine (View, L->HintY, View->In.Hint, LS_DIM);
  if (View->Frame != NULL) {
    View->Gop->Blt (View->Gop, View->Frame, EfiBltBufferToVideo, 0, 0, L->BoxX, L->Top, L->BoxW, L->Bottom - L->Top, 0);
    FreePool (View->Frame);
    View->Frame = NULL;
    ListBlackAround (View, L->BoxX, L->Top, L->BoxW, L->Bottom - L->Top);
  }
}

/**
  Append Text to a line for a text console, without the markers that only
  mean something to a screen.
**/
STATIC
VOID
ListAppend (
  IN OUT CHAR16        *Line,
  IN     CONST CHAR16  *Text
  )
{
  UINTN  Length;

  for (Length = StrLen (Line); (Text != NULL) && (*Text != 0) && (Length + 1 < LIST_LINE_SIZE); Text++) {
    if ((*Text != WIDE_CHAR) && (*Text != NARROW_CHAR)) {
      Line[Length++] = *Text;
    }
  }

  Line[Length] = 0;
}

/**
  One line on every text console.  Row 1 is the title.
**/
STATIC
VOID
ListTextLine (
  IN SYSTEM_LIST_VIEW  *View,
  IN UINTN             Row,
  IN CONST CHAR16      *Line,
  IN BOOLEAN           Bar
  )
{
  EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *Out;
  CHAR16                           Padded[LIST_LINE_SIZE];
  UINTN                            Index;
  UINTN                            Each;
  UINTN                            Columns;
  UINTN                            Rows;
  UINTN                            Used;

  for (Index = 0; Index < View->TextCount; Index++) {
    Out = View->Text[Index];
    if (EFI_ERROR (Out->QueryMode (Out, Out->Mode->Mode, &Columns, &Rows))) {
      Columns = 80;
      Rows    = 25;
    }

    if (Row >= Rows) {
      continue;
    }

    //
    // Padded, so that nothing of a longer line stays.  A character of a
    // wide script takes two columns.
    //
    Columns = MIN (Columns - 4, 76);
    Used    = 0;
    for (Each = 0; (Line[Each] != 0) && (Each + 1 < LIST_LINE_SIZE); Each++) {
      Used += (Line[Each] >= 0x2E80) ? 2 : 1;
      if (Used > Columns) {
        break;
      }

      Padded[Each] = Line[Each];
    }

    for ( ; (Used < Columns) && (Each + 1 < LIST_LINE_SIZE); Used++) {
      Padded[Each++] = L' ';
    }

    Padded[Each] = 0;
    Out->SetAttribute (Out, Bar ? EFI_TEXT_ATTR (EFI_BLACK, EFI_LIGHTGRAY) : EFI_TEXT_ATTR (EFI_LIGHTGRAY, EFI_BLACK));
    Out->SetCursorPosition (Out, 2, Row);
    Out->OutputString (Out, Padded);
    Out->SetAttribute (Out, EFI_TEXT_ATTR (EFI_LIGHTGRAY, EFI_BLACK));
  }
}

STATIC
VOID
ListTextRow (
  IN SYSTEM_LIST_VIEW  *View,
  IN UINTN             Index
  )
{
  CONST SYSTEM_LIST_ITEM  *Item;
  CHAR16                  Line[LIST_LINE_SIZE];
  UINTN                   Row;
  UINTN                   Each;

  Row = 4 + Index;
  for (Each = 1; Each <= Index; Each++) {
    Row += View->List->Items[Each].NewGroup ? 1 : 0;
  }

  Item = &View->List->Items[Index];
  UnicodeSPrint (Line, sizeof (Line), L"%c %d. ", (Index == View->Choice) ? L'>' : L' ', (INT32)Index + 1);
  if (Item->Mark == SystemListBack) {
    ListAppend (Line, L"<< ");
  }

  ListAppend (Line, Item->Name);
  if (Item->Note != NULL) {
    ListAppend (Line, L"  ");
    ListAppend (Line, Item->Note);
  }

  if (Item->Mark == SystemListOpens) {
    ListAppend (Line, L"  >>");
  }

  ListTextLine (View, Row, Line, Index == View->Choice);
}

STATIC
VOID
ListTextAll (
  IN SYSTEM_LIST_VIEW  *View
  )
{
  CHAR16  Line[LIST_LINE_SIZE];
  UINTN   Index;
  UINTN   Row;

  for (Index = 0; Index < View->TextCount; Index++) {
    View->Text[Index]->SetAttribute (View->Text[Index], EFI_TEXT_ATTR (EFI_LIGHTGRAY, EFI_BLACK));
    View->Text[Index]->ClearScreen (View->Text[Index]);
  }

  Line[0] = 0;
  ListAppend (Line, View->List->Title);
  ListTextLine (View, 1, Line, FALSE);
  if (View->Countdown[0] != 0) {
    ListTextLine (View, 2, View->Countdown, FALSE);
  }

  Row = 4 + View->List->Count + 1;
  for (Index = 0; Index < View->List->Count; Index++) {
    ListTextRow (View, Index);
    Row += ((Index != 0) && View->List->Items[Index].NewGroup) ? 1 : 0;
  }

  Line[0] = 0;
  ListAppend (Line, View->List->Hint);
  ListTextLine (View, Row, Line, FALSE);
}

VOID
EFIAPI
SystemListDraw (
  IN SYSTEM_LIST_VIEW  *View,
  IN UINTN             Choice,
  IN CONST CHAR16      *Countdown  OPTIONAL
  )
{
  CHAR16   Line[LIST_LINE_SIZE];
  UINTN    First;
  UINTN    Before;
  BOOLEAN  NewLine;

  //
  // The markers go here already: a glyph knows its width, and the text
  // consoles do not want them.
  //
  Line[0] = 0;
  ListAppend (Line, Countdown);
  NewLine = (BOOLEAN)(StrCmp (Line, View->Countdown) != 0);
  CopyMem (View->Countdown, Line, sizeof (Line));
  Before       = View->Choice;
  View->Choice = Choice;
  First        = (View->Gop != NULL) ? LsScroll (&View->L, View->In.Count, (ls_u32)Choice, (ls_u32)View->First) : 0;

  if (!View->Drawn) {
    View->Drawn = TRUE;
    View->First = First;
    if (View->Gop != NULL) {
      ListShowAll (View);
    }

    ListTextAll (View);
    return;
  }

  if (NewLine) {
    if (View->Gop != NULL) {
      ListShowLine (View, View->L.CountdownY, View->Countdown, LS_DIM);
    }

    ListTextLine (View, 2, View->Countdown, FALSE);
  }

  if (Before != Choice) {
    if (View->Gop != NULL) {
      if (First != View->First) {
        View->First = First;
        ListShowRows (View);
      } else {
        ListShowRow (View, Before);
        ListShowRow (View, Choice);
      }
    }

    ListTextRow (View, Before);
    ListTextRow (View, Choice);
  }
}

VOID
EFIAPI
SystemListRefresh (
  IN SYSTEM_LIST_VIEW  *View
  )
{
  View->Drawn = FALSE;
  if (View->Click != NULL) {
    View->Click->SetReading (View->Click, TRUE);
  }

  gST->ConOut->EnableCursor (gST->ConOut, FALSE);
}

/**
  The entry at a point of the screen, or Count.
**/
STATIC
UINTN
ListHit (
  IN SYSTEM_LIST_VIEW  *View,
  IN UINT64            X,
  IN UINT64            Y
  )
{
  if ((View->Gop == NULL) || (X >= View->In.ScreenW) || (Y >= View->In.ScreenH)) {
    return View->List->Count;
  }

  return LsHit (&View->In, &View->L, (ls_u32)View->First, (ls_u32)X, (ls_u32)Y);
}

/**
  A click of the on-screen keyboard's protocol: the middle of its text cell.
**/
STATIC
UINTN
ListTakeClick (
  IN SYSTEM_LIST_VIEW  *View
  )
{
  UINTN  Column;
  UINTN  Row;
  UINTN  Columns;
  UINTN  Rows;

  if (EFI_ERROR (View->Click->GetClick (View->Click, &Column, &Row)) ||
      EFI_ERROR (gST->ConOut->QueryMode (gST->ConOut, gST->ConOut->Mode->Mode, &Columns, &Rows)) ||
      (Columns * LS_CELL_W > View->In.ScreenW) || (Rows * LS_CELL_H > View->In.ScreenH))
  {
    return View->List->Count;
  }

  return ListHit (
           View,
           (View->In.ScreenW - Columns * LS_CELL_W) / 2 + Column * LS_CELL_W + LS_CELL_W / 2,
           (View->In.ScreenH - Rows * LS_CELL_H) / 2 + Row * LS_CELL_H + LS_CELL_H / 2
           );
}

/**
  A report of the touch screen.  Its gestures come as keys from the touch
  keys driver (arrows for a drag, Enter for a tap, Esc for two fingers);
  here the place the finger came down on is noted for the tap's Enter.  It
  reports the picture's coordinates, turned or not.
**/
STATIC
VOID
ListTakeTouch (
  IN SYSTEM_LIST_VIEW  *View
  )
{
  EFI_ABSOLUTE_POINTER_STATE  State;
  EFI_ABSOLUTE_POINTER_MODE   *Mode;

  if (EFI_ERROR (View->Touch->GetState (View->Touch, &State))) {
    return;
  }

  if ((State.ActiveButtons & EFI_ABSP_TouchActive) == 0) {
    View->TapEnded  = View->TouchDown;
    View->TouchDown = FALSE;
    return;
  }

  if (!View->TouchDown) {
    Mode            = View->Touch->Mode;
    View->TouchDown = TRUE;
    View->TapEnded  = FALSE;
    View->TapItem   = View->List->Count;
    if ((State.CurrentX >= Mode->AbsoluteMinX) && (State.CurrentY >= Mode->AbsoluteMinY)) {
      View->TapItem = ListHit (View, State.CurrentX - Mode->AbsoluteMinX, State.CurrentY - Mode->AbsoluteMinY);
    }
  }
}

SYSTEM_LIST_EVENT
EFIAPI
SystemListWait (
  IN  SYSTEM_LIST_VIEW  *View,
  IN  EFI_EVENT         Timer,
  OUT EFI_INPUT_KEY     *Key,
  OUT UINTN             *Item
  )
{
  EFI_EVENT  Events[5];
  UINTN      Count;
  UINTN      Which;
  UINTN      Column;
  UINTN      Row;
  UINT32     Moves;
  BOOLEAN    Tap;

  while (TRUE) {
    //
    // WaitForEvent reports the first one that is signalled: the touch screen
    // comes before the keys, so that the finger's place is known before the
    // Enter that is made of it.
    //
    Count = 0;
    if (View->Touch != NULL) {
      Events[Count++] = View->Touch->WaitForInput;
    }

    if (View->Click != NULL) {
      Events[Count++] = View->Click->WaitForClick;
    }

    if (View->Watch) {
      Events[Count++] = View->Click->WaitForMove;
    }

    Events[Count++] = gST->ConIn->WaitForKey;
    Events[Count++] = Timer;
    if (EFI_ERROR (gBS->WaitForEvent (Count, Events, &Which))) {
      return SystemListError;
    }

    if (Events[Which] == Timer) {
      View->TapEnded = FALSE;
      return SystemListTick;
    }

    if (Events[Which] == gST->ConIn->WaitForKey) {
      if (EFI_ERROR (gST->ConIn->ReadKeyStroke (gST->ConIn, Key))) {
        continue;
      }

      //
      // The first key after a finger left the screen is its gesture's.  A
      // tap starts the entry it is on.  Beside the entries it stays the Enter
      // it is in the setup pages, for the highlighted entry.
      //
      Tap            = View->TapEnded;
      View->TapEnded = FALSE;
      if (Tap && (Key->ScanCode == SCAN_NULL) && (Key->UnicodeChar == CHAR_CARRIAGE_RETURN) && (View->Gop != NULL)) {
        *Item = View->TapItem;
        if (*Item < View->List->Count) {
          return SystemListPick;
        }
      }

      return SystemListKey;
    }

    if ((View->Touch != NULL) && (Events[Which] == View->Touch->WaitForInput)) {
      ListTakeTouch (View);
      return SystemListTouch;
    }

    if (Events[Which] == View->Click->WaitForClick) {
      *Item = ListTakeClick (View);
      return (*Item < View->List->Count) ? SystemListPick : SystemListTouch;
    }

    //
    // The mouse.  Asking for the place is what clears the event.
    //
    View->Click->GetPosition (View->Click, &Column, &Row, &Moves);
    if (Moves != View->Moves) {
      View->Moves = Moves;
      return SystemListTouch;
    }
  }
}

VOID
EFIAPI
SystemListClose (
  IN SYSTEM_LIST_VIEW  *View,
  IN BOOLEAN           LogoFollows
  )
{
  UINTN  Index;

  if (View->Click != NULL) {
    View->Click->SetReading (View->Click, FALSE);
  }

  for (Index = 0; Index < View->TextCount; Index++) {
    View->Text[Index]->SetAttribute (View->Text[Index], EFI_TEXT_ATTR (EFI_LIGHTGRAY, EFI_BLACK));
    View->Text[Index]->ClearScreen (View->Text[Index]);
  }

  if (LogoFollows && (View->Gop != NULL) && (View->Logo.Bitmap != NULL) && View->LogoCentred &&
      (View->Logo.Width <= View->In.ScreenW) && (View->Logo.Height <= View->In.ScreenH))
  {
    ListBlackAround (
      View,
      (View->In.ScreenW - View->Logo.Width) / 2,
      (View->In.ScreenH - View->Logo.Height) / 2,
      View->Logo.Width,
      View->Logo.Height
      );
    gST->ConOut->SetAttribute (gST->ConOut, EFI_TEXT_ATTR (EFI_LIGHTGRAY, EFI_BLACK));
    gST->ConOut->SetCursorPosition (gST->ConOut, 0, 0);
  } else {
    gST->ConOut->SetAttribute (gST->ConOut, EFI_TEXT_ATTR (EFI_LIGHTGRAY, EFI_BLACK));
    gST->ConOut->ClearScreen (gST->ConOut);
  }

  if (View->Logo.Bitmap != NULL) {
    FreePool (View->Logo.Bitmap);
  }

  if (View->Buffer != NULL) {
    FreePool (View->Buffer);
  }

  if (View->Text != NULL) {
    FreePool (View->Text);
  }

  FreePool (View);
}
