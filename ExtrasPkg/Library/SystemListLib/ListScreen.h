/** @file
 *
 *  What the list of systems looks like: where everything goes and how it is
 *  painted, as plain C with no EDK2 header so that
 *  scripts/tests/system-list-host can check it on the host.
 *
 *    [ logo ]        Board name
 *                       Version
 *                          Link   [ QR ]
 *
 *    Title
 *    Countdown                     (its line stays when it stops)
 *
 *  [ 1  Name   note             ]  <- the bar: the entry Enter starts
 *    2  Name
 *    3  Name   note            >     (a drawn arrow: it opens another list)
 *
 *    4  Name                       (a new group: half a row lower)
 *
 *    Hint
 *
 *  The box is as wide as the widest line and in the middle of the screen.
 *  Every line and the logo start at the same left edge; what is about the
 *  board ends at the right one, beside the logo.
 *
 *  Glyphs are the 8 x 19 and 16 x 19 ones of the HII simple font, enlarged
 *  by a whole number: 1 below 900 lines, 2 below 2160, 3 from there on, and
 *  less when the lines would not fit.  On a small screen the QR code goes
 *  first, then the link, the logo gets smaller, the rows close up, the logo
 *  goes, and last the list scrolls.
 *
 *  Copyright (c) 2026, Jiaxing Hu <gahing@gahingwoo.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#ifndef LIST_SCREEN_H_
#define LIST_SCREEN_H_

#ifndef LS_INLINE
#ifdef _MSC_VER
#define LS_INLINE  static __inline
#else
#define LS_INLINE  static inline
#endif
#endif

typedef unsigned int    ls_u32;
typedef unsigned short  ls_u16;
typedef unsigned char   ls_u8;

#define LS_MAX_ITEMS  16
#define LS_CELL_W     8u
#define LS_CELL_H     19u
#define LS_PAD_X      12u     /* the bar, left and right of the text */
#define LS_PAD_Y      4u      /* and above and below it */
#define LS_PAD_TIGHT  2u
#define LS_FINGER     24u     /* a row on a touch screen is at most Scale + 1 times this */
#define LS_NUMBER     3u      /* cells: "1  " */
#define LS_NOTE_GAP   2u      /* cells between a name and its note */
#define LS_MARK       3u      /* cells for the arrow at the end of a row, with its gap */
#define LS_MARK_BACK  2u      /* and for the one in front of a name */
#define LS_OPENS      1u      /* LS_ITEM Mark, SYSTEM_LIST_MARK */
#define LS_BACK       2u
#define LS_MIN_CELLS  30u     /* of text in the box */
#define LS_MAX_CELLS  64u
#define LS_LOGO_CELLS 19u     /* a wide logo is not wider than this */
#define LS_INFO       4u      /* lines beside the logo */
#define LS_INFO_VERSION  1u
#define LS_INFO_CELLS 28u     /* the longest version */
#define LS_HEAD_CELLS 72u     /* the box may get this wide for them */
#define LS_INFO_GAP   4u      /* cells between them and the logo, at least */
#define LS_QR_GAP     3u
#define LS_QR_QUIET   4u      /* modules around a QR code */

#define LS_WIDE       0xFFF1  /* WIDE_CHAR and NARROW_CHAR of Uefi.h: */
#define LS_NARROW     0xFFF0  /* not drawn, the glyph knows its width */

/* 0x00RRGGBB, as EFI_GRAPHICS_OUTPUT_BLT_PIXEL has it in memory */
#define LS_BLACK      0x000000u
#define LS_BAR        0xD0D0D0u
#define LS_TITLE      0xFFFFFFu
#define LS_TEXT       0xD0D0D0u
#define LS_DIM        0x8C8C8Cu
#define LS_BAR_TEXT   0x000000u
#define LS_BAR_DIM    0x585858u

typedef struct {
  ls_u16  Width;              /* 8 or 16 */
  ls_u16  Rows[LS_CELL_H];    /* the leftmost pixel in bit Width - 1 */
} LS_GLYPH;

/* The glyph of a character, or 0 for none.  The one it gave last may go. */
typedef const LS_GLYPH *(*LS_GET_GLYPH)(void *Context, ls_u16 Char);

typedef struct {
  const ls_u16  *Name;
  const ls_u16  *ShortName;   /* 0: none */
  const ls_u16  *Note;        /* dimmer, behind the name; 0: none */
  const ls_u16  *ShortNote;   /* 0: none */
  ls_u32        NewGroup;
  ls_u32        Mark;         /* LS_OPENS, LS_BACK or 0 */
} LS_ITEM;

typedef struct {
  ls_u32         ScreenW, ScreenH;    /* the picture, turned or not */
  ls_u32         LogoW, LogoH;        /* without its border; 0: none */
  ls_u32         Touch;               /* rows for a finger */
  ls_u32         Keyboard;            /* its key is in the top right corner */
  const ls_u16   *Title;
  const ls_u16   *Countdown;          /* the longest it gets; 0: never one */
  const ls_u16   *Hint;
  const ls_u16   *Info[LS_INFO];      /* the board, the version, the link in two parts; 0: none */
  const ls_u32   *Qr;                 /* a row of modules each, the leftmost in bit QrSize - 1; 0: none */
  ls_u32         QrSize;
  const LS_ITEM  *Items;
  ls_u32         Count;
  LS_GET_GLYPH   Get;
  void           *Context;
} LS_INPUT;

typedef struct {
  ls_u32  Scale;
  ls_u32  Short;                      /* the short names and notes */
  ls_u32  BoxX, BoxW;                 /* the bar */
  ls_u32  TextX, TextW;               /* every line */
  ls_u32  LogoX, LogoY, LogoW, LogoH; /* as shown; LogoW 0: none */
  ls_u32  InfoLines, InfoX, InfoY, InfoW;
  ls_u32  QrX, QrY, QrW, QrModule;    /* with its quiet zone; QrW 0: none */
  ls_u32  TitleY, CountdownY, ListY, HintY;
  ls_u32  RowH, PadY, GroupGap;
  ls_u32  Visible;                    /* rows on the screen, of Count */
  ls_u32  ArrowGap;                   /* above and below a list that scrolls */
  ls_u32  Top, Bottom;                /* of all of it */
} LS_LAYOUT;

LS_INLINE ls_u32 LsMin (ls_u32 A, ls_u32 B) { return (A < B) ? A : B; }
LS_INLINE ls_u32 LsMax (ls_u32 A, ls_u32 B) { return (A > B) ? A : B; }

/* The width of Text in pixels of the font. */
LS_INLINE ls_u32
LsWidth (
  const LS_INPUT  *In,
  const ls_u16    *Text
  )
{
  const LS_GLYPH  *Glyph;
  ls_u32          Width;

  Width = 0;
  for ( ; (Text != 0) && (*Text != 0); Text++) {
    if ((*Text != LS_WIDE) && (*Text != LS_NARROW)) {
      Glyph  = In->Get (In->Context, *Text);
      Width += (Glyph != 0) ? Glyph->Width : LS_CELL_W;
    }
  }

  return Width;
}

LS_INLINE const ls_u16 *
LsName (
  const LS_ITEM  *Item,
  ls_u32         Short
  )
{
  return (Short && (Item->ShortName != 0)) ? Item->ShortName : Item->Name;
}

LS_INLINE const ls_u16 *
LsNote (
  const LS_ITEM  *Item,
  ls_u32         Short
  )
{
  return (Short && (Item->ShortNote != 0)) ? Item->ShortNote : Item->Note;
}

/* The cells the arrow of an entry takes. */
LS_INLINE ls_u32
LsMarkCells (
  const LS_ITEM  *Item
  )
{
  return (Item->Mark == LS_OPENS) ? LS_MARK : (Item->Mark == LS_BACK) ? LS_MARK_BACK : 0;
}

/* The widest line, in pixels of the font. */
LS_INLINE ls_u32
LsWidest (
  const LS_INPUT  *In,
  ls_u32          Short
  )
{
  ls_u32  Index, Width, Widest;

  Widest = LsMax (LsWidth (In, In->Title), LsWidth (In, In->Countdown));
  Widest = LsMax (Widest, LsWidth (In, In->Hint));
  for (Index = 0; Index < In->Count; Index++) {
    Width = (LS_NUMBER + LsMarkCells (&In->Items[Index])) * LS_CELL_W + LsWidth (In, LsName (&In->Items[Index], Short));
    if (LsNote (&In->Items[Index], Short) != 0) {
      Width += LS_NOTE_GAP * LS_CELL_W + LsWidth (In, LsNote (&In->Items[Index], Short));
    }

    Widest = LsMax (Widest, Width);
  }

  return LsMin (LsMax (Widest, LS_MIN_CELLS * LS_CELL_W), LS_MAX_CELLS * LS_CELL_W);
}

/*
 * The corner the on-screen keyboard's key takes.  Its place is
 * OnScreenKeyboardDxe's (ToggleLayout.h); this is the largest it gets on
 * such a screen, and a margin.
 */
LS_INLINE void
LsKeyboardCorner (
  ls_u32  W,
  ls_u32  H,
  ls_u32  *Left,
  ls_u32  *Bottom
  )
{
  ls_u32  Key;

  Key = LsMax (H * 4 / 75, 24);
  if (LsMin (W, H) < 600) {
    Key = LsMax (Key, LsMin (W, H) / 7);
  }

  *Left   = W - LsMin (W, Key * 3 / 2 + 10);
  *Bottom = Key + 10;
}

/*
 * How the screen is given up, step by step, when it is too low: the logo's
 * height in half lines of text, the lines beside it, tight rows, narrow gaps.
 */
#define LS_STEPS  5u

/*
 * The logo and what is beside it, in the box or in one made wider for it, but
 * not over Room (pixels of the font).  Returns how high they are.
 */
LS_INLINE ls_u32
LsHeader (
  const LS_INPUT  *In,
  ls_u32          Halves,
  ls_u32          Lines,
  ls_u32          Room,
  LS_LAYOUT       *L
  )
{
  ls_u32  Scale, Cell, Height, Need, Index, InfoW, Text;

  Scale        = L->Scale;
  Cell         = LS_CELL_W * Scale;
  L->LogoW     = 0;
  L->LogoH     = 0;
  L->InfoLines = 0;
  L->InfoW     = 0;
  L->QrW       = 0;
  if ((Halves == 0) || (In->LogoW == 0) || (In->LogoH == 0)) {
    return 0;
  }

  /* Never enlarged. */
  L->LogoH = LsMin (LS_CELL_H * Scale * Halves / 2, In->LogoH);
  L->LogoW = In->LogoW * L->LogoH / In->LogoH;
  if (L->LogoW > LS_LOGO_CELLS * Cell) {
    L->LogoW = LS_LOGO_CELLS * Cell;
    L->LogoH = LsMax (In->LogoH * L->LogoW / In->LogoW, 1);
  }

  Height = L->LogoH;
  Text   = L->TextW;
  Room   = LsMin (Room, LS_HEAD_CELLS * LS_CELL_W) * Scale;
  for ( ; Lines != 0; Lines = (Lines > 2) ? 2 : 0) {
    InfoW = 0;
    for (Index = 0; Index < Lines; Index++) {
      if (Index != LS_INFO_VERSION) {
        InfoW = LsMax (InfoW, LsWidth (In, In->Info[Index]) * Scale);
      }
    }

    /* The version of a build between releases is long, and may be cut. */
    Need  = L->LogoW + LS_INFO_GAP * Cell;
    InfoW = LsMax (InfoW, LsMin (LsMin (LsWidth (In, In->Info[LS_INFO_VERSION]), LS_INFO_CELLS * LS_CELL_W) * Scale,
                                 (Room > Need) ? Room - Need : 0));
    Need += InfoW;
    if ((InfoW != 0) && (Need <= Room)) {
      L->InfoLines = Lines;
      L->InfoW     = InfoW;
      Text         = LsMax (Text, Need);
      Height       = LsMax (Height, Lines * LS_CELL_H * Scale);
      if ((Lines == LS_INFO) && (In->Qr != 0)) {
        L->QrModule = LsMax (2 * Scale, 3);
        InfoW       = (In->QrSize + 2 * LS_QR_QUIET) * L->QrModule;
        if (Need + LS_QR_GAP * Cell + InfoW <= Room) {
          L->QrW = InfoW;
          Text   = LsMax (Text, Need + LS_QR_GAP * Cell + InfoW);
          Height = LsMax (Height, InfoW);
        }
      }

      break;
    }
  }

  L->TextW = Text;
  return Height;
}

/*
 * Lay out at one scale and one step, for lines of Text pixels of the font and
 * at most Room.  Rows is how many entries are shown.  0: it does not fit.
 */
LS_INLINE int
LsTry (
  const LS_INPUT  *In,
  ls_u32          Step,
  ls_u32          Rows,
  ls_u32          Text,
  ls_u32          Room,
  LS_LAYOUT       *L
  )
{
  static const ls_u8  LogoHalves[LS_STEPS] = { 11, 7, 7, 0, 0 };
  static const ls_u8  InfoLines[LS_STEPS]  = { LS_INFO, 2, 2, 0, 0 };
  static const ls_u8  Tight[LS_STEPS]      = { 0, 0, 1, 1, 1 };
  static const ls_u8  Narrow[LS_STEPS]     = { 0, 0, 0, 0, 1 };
  ls_u32              Scale, Line, Groups, Index, Total, Margin, Y, Top, Last, Left, Bottom;
  ls_u32              Header, HeaderGap, ListGap, HintGap, Right;

  Scale       = L->Scale;
  Line        = LS_CELL_H * Scale;
  L->PadY     = (Tight[Step] ? LS_PAD_TIGHT : LS_PAD_Y) * Scale;
  L->Visible  = Rows;
  L->ArrowGap = 0;
  L->TextW    = Text * Scale;
  Header      = LsHeader (In, LogoHalves[Step], InfoLines[Step], Room, L);
  HeaderGap   = Header ? 2 * Line : 0;
  L->BoxW     = L->TextW + 2 * LS_PAD_X * Scale;
  L->BoxX     = (In->ScreenW - L->BoxW) / 2;
  L->TextX    = L->BoxX + LS_PAD_X * Scale;

  if (In->Touch) {
    /* A finger: an eleventh of the short side, less when it is tight. */
    Index   = LsMin (LsMin (In->ScreenW, In->ScreenH) / (Tight[Step] ? 15 : 11), LS_FINGER * (Scale + 1));
    L->PadY = LsMax (L->PadY, (Index > Line) ? (Index - Line) / 2 : 0);
  }

  L->RowH     = Line + 2 * L->PadY;
  L->GroupGap = Line / (Narrow[Step] ? 4 : 2);
  ListGap     = Narrow[Step] ? Line / 2 : Line;
  HintGap     = Narrow[Step] ? Line / 2 : Line * 7 / 4;
  Margin      = Tight[Step] ? 8 * Scale : Line;

  Groups = 0;
  for (Index = 1; Index < In->Count; Index++) {
    Groups += In->Items[Index].NewGroup ? 1 : 0;
  }

  if (Rows < In->Count) {
    /* The arrows that say there is more have a line of their own. */
    L->ArrowGap = Line;
    ListGap     = Line;
    HintGap     = Line + Line / 4;
  }

  Total = Header + HeaderGap + 2 * Line + ListGap + Rows * L->RowH + Groups * L->GroupGap + HintGap + Line;
  if (Total + 2 * Margin > In->ScreenH) {
    return 0;
  }

  /* A little above the middle; lower when the keyboard's key is in the way. */
  Top   = LsMax ((In->ScreenH - Total) * 9 / 20, Margin);
  Last  = In->ScreenH - Margin - Total;
  Right = L->TextX + L->TextW;
  if (In->Keyboard) {
    LsKeyboardCorner (In->ScreenW, In->ScreenH, &Left, &Bottom);
    if (Header && ((L->InfoLines ? Right : L->TextX + L->LogoW) > Left)) {
      Top = LsMax (Top, Bottom);
    }

    if ((L->BoxX + L->BoxW > Left) && (Top + Header + HeaderGap < Bottom)) {
      Top = Bottom - Header - HeaderGap;
    }

    if (Top > Last) {
      return 0;
    }
  }

  L->LogoX      = L->TextX;
  L->LogoY      = Top + (Header - L->LogoH) / 2;
  L->QrX        = Right - L->QrW;
  L->QrY        = Top + ((L->QrW != 0) ? (Header - L->QrW) / 2 : 0);
  L->InfoX      = Right - L->InfoW - ((L->QrW != 0) ? L->QrW + LS_QR_GAP * LS_CELL_W * Scale : 0);
  L->InfoY      = Top + (Header - L->InfoLines * Line) / 2;
  L->Top        = Top;
  Y             = Top + Header + HeaderGap;
  L->TitleY     = Y;
  L->CountdownY = Y + Line;
  L->ListY      = Y + 2 * Line + ListGap;
  L->HintY      = L->ListY + Rows * L->RowH + Groups * L->GroupGap + HintGap;
  L->Bottom     = L->HintY + Line;
  return 1;
}

/* 0: the screen is too small for anything. */
LS_INLINE int
LsLayout (
  const LS_INPUT  *In,
  LS_LAYOUT       *L
  )
{
  ls_u32  Scale, Step, Rows, Text, Room;

  if ((In->Count == 0) || (In->Count > LS_MAX_ITEMS)) {
    return 0;
  }

  Scale = (In->ScreenH < 900) ? 1 : (In->ScreenH < 2160) ? 2 : 3;
  for ( ; Scale != 0; Scale--) {
    /* A margin of one cell, and the bar's own around the text. */
    Room = 2 * Scale * (LS_CELL_W + LS_PAD_X);
    if (In->ScreenW < Room + LS_MIN_CELLS * LS_CELL_W * Scale) {
      continue;
    }

    Room     = (In->ScreenW - Room) / Scale;
    L->Scale = Scale;
    for (L->Short = 0; L->Short < 2; L->Short++) {
      Text = LsWidest (In, L->Short);
      if (Text > Room) {
        if ((Scale > 1) || (L->Short == 0)) {
          continue;
        }

        Text = Room;                  /* the names are cut, "..." */
      }

      for (Step = 0; Step < LS_STEPS; Step++) {
        if (LsTry (In, Step, In->Count, Text, Room, L)) {
          return 1;
        }
      }

      if (Scale > 1) {
        continue;
      }

      for (Rows = In->Count - 1; Rows != 0; Rows--) {
        if (LsTry (In, LS_STEPS - 1, Rows, Text, Room, L)) {
          return 1;
        }
      }
    }
  }

  return 0;
}

/* The first entry shown, so that Choice is among them; First is the last answer. */
LS_INLINE ls_u32
LsScroll (
  const LS_LAYOUT  *L,
  ls_u32           Count,
  ls_u32           Choice,
  ls_u32           First
  )
{
  if (Choice < First) {
    First = Choice;
  }

  if (Choice >= First + L->Visible) {
    First = Choice + 1 - L->Visible;
  }

  return LsMin (First, Count - L->Visible);
}

/* The top of entry Index, which is shown. */
LS_INLINE ls_u32
LsRowY (
  const LS_INPUT   *In,
  const LS_LAYOUT  *L,
  ls_u32           First,
  ls_u32           Index
  )
{
  ls_u32  Y, Each;

  Y = L->ListY;
  for (Each = First + 1; Each <= Index; Each++) {
    Y += L->RowH + (In->Items[Each].NewGroup ? L->GroupGap : 0);
  }

  return Y;
}

/* The entry at a point of the picture, or Count. */
LS_INLINE ls_u32
LsHit (
  const LS_INPUT   *In,
  const LS_LAYOUT  *L,
  ls_u32           First,
  ls_u32           X,
  ls_u32           Y
  )
{
  ls_u32  Index, Top;

  if ((X >= L->BoxX) && (X < L->BoxX + L->BoxW)) {
    for (Index = First; Index < First + L->Visible; Index++) {
      Top = LsRowY (In, L, First, Index);
      if ((Y >= Top) && (Y < Top + L->RowH)) {
        return Index;
      }
    }
  }

  return In->Count;
}

/* ---- painting, into a buffer of its own that is then copied ---- */

typedef struct {
  ls_u32  *Pixels;
  ls_u32  W, H;
} LS_CANVAS;

LS_INLINE void
LsFill (
  LS_CANVAS  *C,
  ls_u32     X,
  ls_u32     Y,
  ls_u32     W,
  ls_u32     H,
  ls_u32     Color
  )
{
  ls_u32  I, J;

  for (J = Y; (J < Y + H) && (J < C->H); J++) {
    for (I = X; (I < X + W) && (I < C->W); I++) {
      C->Pixels[J * C->W + I] = Color;
    }
  }
}

LS_INLINE void
LsGlyph (
  LS_CANVAS       *C,
  ls_u32          X,
  ls_u32          Y,
  ls_u32          Scale,
  const LS_GLYPH  *Glyph,
  ls_u32          Color
  )
{
  ls_u32  I, J;

  for (J = 0; J < LS_CELL_H; J++) {
    for (I = 0; I < Glyph->Width; I++) {
      if ((Glyph->Rows[J] >> (Glyph->Width - 1 - I)) & 1) {
        LsFill (C, X + I * Scale, Y + J * Scale, Scale, Scale, Color);
      }
    }
  }
}

/*
 * Text at X, Y in at most Room pixels of the screen; what does not fit ends
 * in "...".  Returns where it ends.
 */
LS_INLINE ls_u32
LsText (
  LS_CANVAS       *C,
  const LS_INPUT  *In,
  ls_u32          Scale,
  ls_u32          X,
  ls_u32          Y,
  const ls_u16    *Text,
  ls_u32          Room,
  ls_u32          Color
  )
{
  const LS_GLYPH  *Glyph;
  ls_u32          Width, End, Dots, Cut;

  if (Text == 0) {
    return X;
  }

  End  = X + Room;
  Cut  = (LsWidth (In, Text) * Scale > Room);
  Dots = 3 * LS_CELL_W * Scale;
  if (Cut) {
    End = (Room > Dots) ? End - Dots : X;
  }

  for ( ; *Text != 0; Text++) {
    if ((*Text == LS_WIDE) || (*Text == LS_NARROW)) {
      continue;
    }

    Glyph = In->Get (In->Context, *Text);
    Width = ((Glyph != 0) ? Glyph->Width : LS_CELL_W) * Scale;
    if (X + Width > End) {
      break;
    }

    if (Glyph != 0) {
      LsGlyph (C, X, Y, Scale, Glyph, Color);
    }

    X += Width;
  }

  if (Cut && (Room >= Dots)) {
    Glyph = In->Get (In->Context, '.');
    for (Cut = 0; (Cut < 3) && (Glyph != 0); Cut++, X += LS_CELL_W * Scale) {
      LsGlyph (C, X, Y, Scale, Glyph, Color);
    }
  }

  return X;
}

/*
 * An arrow, "<" or ">" without a stem, in the cell at X, Y: drawn, since not
 * every font has one, and in single pixels, so that it is smooth.
 */
LS_INLINE void
LsArrow (
  LS_CANVAS  *C,
  ls_u32     X,
  ls_u32     Y,
  ls_u32     Scale,
  ls_u32     Left,
  ls_u32     Color
  )
{
  ls_u32  J, Half, Far;

  Half = 4 * Scale;
  for (J = 0; J <= 2 * Half; J++) {
    Far = (J <= Half) ? J : 2 * Half - J;
    LsFill (C, X + Scale + (Left ? Half - Far : Far), Y + 5 * Scale + J, 2 * Scale, 1, Color);
  }
}

/* One entry into a canvas of BoxW x RowH. */
LS_INLINE void
LsPaintRow (
  LS_CANVAS        *C,
  const LS_INPUT   *In,
  const LS_LAYOUT  *L,
  ls_u32           Index,
  ls_u32           Chosen
  )
{
  const LS_ITEM  *Item;
  const ls_u16   *Note;
  ls_u16         Number[3];
  ls_u32         X, Room, NoteW, Dim, End;

  Item = &In->Items[Index];
  Note = LsNote (Item, L->Short);
  Dim  = Chosen ? LS_BAR_DIM : LS_DIM;
  X    = L->TextX - L->BoxX;
  Room = L->TextW;
  LsFill (C, 0, 0, C->W, C->H, Chosen ? LS_BAR : LS_BLACK);

  if (Index < 9) {                    /* the keys 1 to 9 */
    Number[0] = (ls_u16)('1' + Index);
    Number[1] = 0;
    LsText (C, In, L->Scale, X, L->PadY, Number, Room, Dim);
  }

  X    += LS_NUMBER * LS_CELL_W * L->Scale;
  Room -= (LS_NUMBER + LsMarkCells (Item)) * LS_CELL_W * L->Scale;
  End   = L->TextX - L->BoxX + L->TextW;
  if (Item->Mark == LS_OPENS) {
    LsArrow (C, End - LS_CELL_W * L->Scale, L->PadY, L->Scale, 0, Chosen ? LS_BAR_TEXT : LS_TEXT);
    End -= LS_MARK * LS_CELL_W * L->Scale;
  } else if (Item->Mark == LS_BACK) {
    LsArrow (C, X, L->PadY, L->Scale, 1, Chosen ? LS_BAR_TEXT : LS_TEXT);
    X += LS_MARK_BACK * LS_CELL_W * L->Scale;
  }

  NoteW = (Note != 0) ? (LsWidth (In, Note) + LS_NOTE_GAP * LS_CELL_W) * L->Scale : 0;
  if (NoteW > Room / 2) {
    NoteW = Room / 2;                 /* both are too long: half each */
  }

  X = LsText (C, In, L->Scale, X, L->PadY, LsName (Item, L->Short), Room - NoteW, Chosen ? LS_BAR_TEXT : LS_TEXT);
  if (Note != 0) {
    X += LS_NOTE_GAP * LS_CELL_W * L->Scale;
    LsText (C, In, L->Scale, X, L->PadY, Note, End - X, Dim);
  }
}

/* A line of what is beside the logo into a canvas of InfoW x a line. */
LS_INLINE void
LsPaintInfo (
  LS_CANVAS        *C,
  const LS_INPUT   *In,
  const LS_LAYOUT  *L,
  ls_u32           Index
  )
{
  ls_u32  Width;

  Width = LsMin (LsWidth (In, In->Info[Index]) * L->Scale, C->W);
  LsFill (C, 0, 0, C->W, C->H, LS_BLACK);
  LsText (C, In, L->Scale, C->W - Width, 0, In->Info[Index], Width, Index ? LS_DIM : LS_TITLE);
}

/* The QR code into a canvas of QrW x QrW: dark on light, as readers want it. */
LS_INLINE void
LsPaintQr (
  LS_CANVAS        *C,
  const LS_INPUT   *In,
  const LS_LAYOUT  *L
  )
{
  ls_u32  I, J;

  LsFill (C, 0, 0, C->W, C->H, LS_BAR);
  for (J = 0; J < In->QrSize; J++) {
    for (I = 0; I < In->QrSize; I++) {
      if ((In->Qr[J] >> (In->QrSize - 1 - I)) & 1) {
        LsFill (C, (I + LS_QR_QUIET) * L->QrModule, (J + LS_QR_QUIET) * L->QrModule, L->QrModule, L->QrModule, LS_BLACK);
      }
    }
  }
}

/* A line of text into a canvas of TextW x a line. */
LS_INLINE void
LsPaintLine (
  LS_CANVAS        *C,
  const LS_INPUT   *In,
  const LS_LAYOUT  *L,
  const ls_u16     *Text,
  ls_u32           Color
  )
{
  LsFill (C, 0, 0, C->W, C->H, LS_BLACK);
  LsText (C, In, L->Scale, 0, 0, Text, C->W, Color);
}

/*
 * The logo in the size of C, which is not larger than it: every pixel is the
 * average of the ones it stands for, by the part of each.
 */
LS_INLINE void
LsPaintLogo (
  LS_CANVAS     *C,
  const ls_u32  *Logo,
  ls_u32        Stride,
  ls_u32        W,
  ls_u32        H
  )
{
  ls_u32  X, Y, I, J, X0, X1, Y0, Y1, Part, Area, Red, Green, Blue, Pixel;

  for (Y = 0; Y < C->H; Y++) {
    Y0 = Y * H * 16 / C->H;           /* in sixteenths of a source pixel */
    Y1 = LsMax ((Y + 1) * H * 16 / C->H, Y0 + 1);
    for (X = 0; X < C->W; X++) {
      X0   = X * W * 16 / C->W;
      X1   = LsMax ((X + 1) * W * 16 / C->W, X0 + 1);
      Red  = Green = Blue = Area = 0;
      for (J = Y0 / 16; J * 16 < Y1; J++) {
        for (I = X0 / 16; I * 16 < X1; I++) {
          Part   = (LsMin (Y1, J * 16 + 16) - LsMax (Y0, J * 16)) * (LsMin (X1, I * 16 + 16) - LsMax (X0, I * 16));
          Pixel  = Logo[J * Stride + I];
          Red   += Part * ((Pixel >> 16) & 0xFF);
          Green += Part * ((Pixel >> 8) & 0xFF);
          Blue  += Part * (Pixel & 0xFF);
          Area  += Part;
        }
      }

      C->Pixels[Y * C->W + X] = ((Red / Area) << 16) | ((Green / Area) << 8) | (Blue / Area);
    }
  }
}

#endif
