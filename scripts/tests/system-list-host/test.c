/*
 * ListScreen.h on the host: for every size of screen, language, number of
 * entries and logo the parts are on the screen, do not touch each other or
 * the on-screen keyboard's key, and start at one left edge; and what is
 * painted stays in its canvas.
 *
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../../ExtrasPkg/Library/SystemListLib/ListScreen.h"

static unsigned  Checks, Failed;
static char      Where[160];

static void
check (int Right, const char *What, int Line)
{
  Checks++;
  if (!Right && (Failed++ < 20)) {
    printf ("test.c:%d: %s: %s\n", Line, Where, What);
  }
}

#define CHECK(x)  check (!!(x), #x, __LINE__)

/* A box for every character: narrow ones, and wide ones from U+2E80 on. */
static const LS_GLYPH *
get (void *Context, ls_u16 Char)
{
  static LS_GLYPH  G;

  (void)Context;
  G.Width = (Char >= 0x2E80) ? 16 : 8;
  for (int I = 0; I < 19; I++) {
    G.Rows[I] = (Char == ' ') ? 0 : (ls_u16)((G.Width == 16) ? 0x7FFE : 0x7E);
  }

  return &G;
}

static int
apart (ls_u32 X0, ls_u32 Y0, ls_u32 W0, ls_u32 H0, ls_u32 X1, ls_u32 Y1, ls_u32 W1, ls_u32 H1)
{
  return !W0 || !W1 || X0 + W0 <= X1 || X1 + W1 <= X0 || Y0 + H0 <= Y1 || Y1 + H1 <= Y0;
}

/* The key of OnScreenKeyboardDxe, ToggleLayout.h. */
static void
key (ls_u32 W, ls_u32 H, ls_u32 *Left, ls_u32 *Bottom)
{
  ls_u32  Rows = W / 60, High;

  Rows = (4 * (Rows > 4 ? Rows : 4) < H / 15) ? 4 * (Rows > 4 ? Rows : 4) : H / 15;
  High = ((Rows > 20) ? Rows : 20) * 4 / 5;
  High = (High > 24) ? High : 24;
  if ((W < H ? W : H) < 600) {
    High = (High > (W < H ? W : H) / 7) ? High : (W < H ? W : H) / 7;
  }

  *Left   = W - High * 3 / 2 - 2;
  *Bottom = High + 2;
}

#define EN  0
#define ZH  1

static const ls_u16  *Texts[2][11] = {
  { u"Choose the system to start", u"Windows 11 (eMMC) starts in 30 s", u"^v Choose    Enter Start    Esc Setup",
    u"default", u"no graphics driver, once", u"no graphics driver", u"Setup",
    u"Connect this board's disks to a computer (USB)", u"Connect disks to a computer",
    u"Windows 11 (eMMC)", u"via U-Boot  default" },
  { u"\xFFF1选择要启动的系统\xFFF0", u"Windows 11 (eMMC) \xFFF1将在\xFFF0 30 \xFFF1秒后启动\xFFF0",
    u"^v \xFFF1选择\xFFF0    Enter \xFFF1启动\xFFF0    Esc \xFFF1设置\xFFF0",
    u"\xFFF1默认\xFFF0", u"\xFFF1不使用显卡驱动，仅一次\xFFF0", u"\xFFF1不使用显卡驱动\xFFF0", u"\xFFF1设置\xFFF0",
    u"\xFFF1把板子的存储连接到电脑（\xFFF0USB\xFFF1）\xFFF0", u"\xFFF1把存储连接到电脑\xFFF0",
    u"Windows 11 (eMMC)", u"\xFFF1通过\xFFF0 U-Boot  \xFFF1默认\xFFF0" }
};

static ls_u32  Qr[29];

static void
fill (LS_INPUT *In, LS_ITEM *Items, int Language, ls_u32 Systems, const ls_u16 *Name)
{
  const ls_u16  **T = Texts[Language];
  ls_u32        I;

  memset (Items, 0, LS_MAX_ITEMS * sizeof (*Items));
  for (I = 0; I < Systems; I++) {
    Items[I].Name = (Name != 0) ? Name : T[9];
    Items[I].Note = (I == 0) ? T[3] : (I == 1) ? T[10] : 0;
  }

  Items[I].Name      = T[9];
  Items[I].Note      = T[4];
  Items[I].ShortNote = T[5];
  Items[I].NewGroup  = 1;
  Items[I].Mark      = LS_OPENS;
  Items[I + 1].Name  = T[6];
  Items[I + 1].Mark  = LS_BACK;
  Items[I + 2].Name      = T[7];
  Items[I + 2].ShortName = T[8];
  Items[I + 2].Mark      = LS_OPENS;
  In->Title     = T[0];
  In->Countdown = T[1];
  In->Hint      = T[2];
  In->Items     = Items;
  In->Count     = Systems + 3;
}

static void
places (const LS_INPUT *In, const LS_LAYOUT *L)
{
  ls_u32  Left, Bottom, KW, First, Index, Y, Line = LS_CELL_H * L->Scale;

  CHECK ((L->Scale >= 1) && (L->Scale <= 3));
  CHECK ((L->BoxX + L->BoxW <= In->ScreenW) && (L->Bottom <= In->ScreenH));
  CHECK (abs ((int)(2 * L->BoxX + L->BoxW) - (int)In->ScreenW) <= 1);
  CHECK ((L->TextX > L->BoxX) && (L->TextX + L->TextW < L->BoxX + L->BoxW));
  CHECK (L->TitleY >= L->Top);
  if (L->LogoW) {
    CHECK (L->LogoX == L->TextX);
    CHECK ((L->LogoW <= In->LogoW) && (L->LogoH <= In->LogoH));
    CHECK (abs ((int)(L->LogoW * In->LogoH / L->LogoH) - (int)In->LogoW) <= (int)(In->LogoH / L->LogoH) + (int)In->LogoW / 20 + 1);
    CHECK ((L->LogoY >= L->Top) && (L->LogoY + L->LogoH + 2 * Line <= L->TitleY));
  } else {
    CHECK (!L->InfoLines && !L->QrW);
  }

  if (L->InfoLines) {
    CHECK ((L->InfoY >= L->Top) && (L->InfoY + L->InfoLines * Line <= L->TitleY - 2 * Line));
    CHECK (L->InfoX >= L->LogoX + L->LogoW + 4 * 8 * L->Scale);
    CHECK (L->InfoX + L->InfoW <= L->TextX + L->TextW);
  }

  if (L->QrW) {
    CHECK (L->QrX >= L->InfoX + L->InfoW + 8 * L->Scale);
    CHECK (L->QrX + L->QrW == L->TextX + L->TextW);
    CHECK ((L->QrY >= L->Top) && (L->QrY + L->QrW + 2 * Line <= L->TitleY));
    CHECK ((L->QrModule >= 3) && (L->QrW == (In->QrSize + 8) * L->QrModule));
  }

  if (In->Keyboard) {
    key (In->ScreenW, In->ScreenH, &Left, &Bottom);
    KW = In->ScreenW - Left;
    CHECK (apart (Left, 2, KW, Bottom - 2, L->LogoX, L->LogoY, L->LogoW, L->LogoH));
    CHECK (apart (Left, 2, KW, Bottom - 2, L->InfoX, L->InfoY, L->InfoLines ? L->InfoW : 0, L->InfoLines * Line));
    CHECK (apart (Left, 2, KW, Bottom - 2, L->QrX, L->QrY, L->QrW, L->QrW));
    CHECK (apart (Left, 2, KW, Bottom - 2, L->BoxX, L->TitleY, L->BoxW, L->Bottom - L->TitleY));
  }

  CHECK (L->CountdownY == L->TitleY + Line);
  CHECK (L->ListY >= L->CountdownY + Line + Line / 2 - 1);
  CHECK ((L->Visible >= 1) && (L->Visible <= In->Count));
  First = 0;
  for (Index = 0; Index < In->Count; Index++) {
    First = LsScroll (L, In->Count, Index, First);
    CHECK ((Index >= First) && (Index < First + L->Visible) && (First + L->Visible <= In->Count));
    Y = LsRowY (In, L, First, Index);
    CHECK ((Y >= L->ListY) && (Y + L->RowH + L->ArrowGap <= L->HintY));
    CHECK (LsHit (In, L, First, L->TextX, Y) == Index);
    CHECK (LsHit (In, L, First, L->BoxX + L->BoxW - 1, Y + L->RowH - 1) == Index);
    CHECK (LsHit (In, L, First, L->BoxX + L->BoxW, Y) == In->Count);
  }

  CHECK (LsHit (In, L, First, L->TextX, L->TitleY) == In->Count);
  CHECK (LsHit (In, L, First, L->TextX, L->HintY) == In->Count);
}

/* Paint every part (the sanitizer sees a write outside of a canvas). */
static void
paint (const LS_INPUT *In, const LS_LAYOUT *L)
{
  LS_CANVAS  C;
  ls_u32     *Logo, I, Cut, X, Lit, Cell = LS_CELL_W * L->Scale;

  C.Pixels = malloc (L->BoxW * L->RowH * 4);
  C.W      = L->BoxW;
  C.H      = L->RowH;
  for (I = 0; I < In->Count; I++) {
    LsPaintRow (&C, In, L, I, I == 1);
    CHECK (C.Pixels[0] == ((I == 1) ? LS_BAR : LS_BLACK));
    /* nothing right of the text's edge */
    for (Cut = 0; Cut < C.H; Cut++) {
      if (C.Pixels[Cut * C.W + L->TextX - L->BoxX + L->TextW] != C.Pixels[0]) {
        break;
      }
    }

    CHECK (Cut == C.H);

    /* the arrow is there, whole, and the text ends before it */
    if (In->Items[I].Mark != 0) {
      X   = L->TextX - L->BoxX + ((In->Items[I].Mark == LS_OPENS) ? L->TextW - Cell : LS_NUMBER * Cell);
      Lit = 0;
      for (Cut = 0; Cut < C.W * C.H; Cut++) {
        if (C.Pixels[Cut] != C.Pixels[0]) {
          Lit += (Cut % C.W >= X) && (Cut % C.W < X + Cell);
          CHECK ((Cut % C.W < X - Cell) || (Cut % C.W >= X) || (In->Items[I].Mark == LS_BACK));
        }
      }

      CHECK (Lit == (8 * L->Scale + 1) * 2 * L->Scale);
    }
  }

  free (C.Pixels);
  C.W      = L->TextW;
  C.H      = LS_CELL_H * L->Scale;
  C.Pixels = malloc (C.W * C.H * 4);
  LsPaintLine (&C, In, L, In->Hint, LS_DIM);
  free (C.Pixels);
  if (L->InfoLines) {
    C.W      = L->InfoW;
    C.Pixels = malloc (C.W * C.H * 4);
    for (I = 0; I < L->InfoLines; I++) {
      LsPaintInfo (&C, In, L, I);
    }

    free (C.Pixels);
  }

  if (L->QrW) {
    C.W = C.H = L->QrW;
    C.Pixels  = malloc (C.W * C.H * 4);
    LsPaintQr (&C, In, L);
    CHECK ((C.Pixels[0] == LS_BAR) && (C.Pixels[4 * L->QrModule * (C.W + 1)] == LS_BLACK));
    free (C.Pixels);
  }

  if (L->LogoW) {
    Logo = malloc (In->LogoW * In->LogoH * 4);
    for (I = 0; I < In->LogoW * In->LogoH; I++) {
      Logo[I] = 0x4080C0;
    }

    C.W      = L->LogoW;
    C.H      = L->LogoH;
    C.Pixels = malloc (C.W * C.H * 4);
    LsPaintLogo (&C, Logo, In->LogoW, In->LogoW, In->LogoH);
    for (I = 0; (I < C.W * C.H) && (C.Pixels[I] == 0x4080C0); I++) {
    }

    CHECK (I == C.W * C.H);
    free (C.Pixels);
    free (Logo);
  }
}

int
main (void)
{
  static const ls_u32  Screens[][2] = {
    { 640, 480 }, { 480, 640 }, { 800, 480 }, { 480, 800 }, { 800, 600 }, { 600, 800 }, { 1024, 600 }, { 1024, 768 },
    { 1280, 720 }, { 720, 1280 }, { 1280, 800 }, { 800, 1280 }, { 1366, 768 }, { 1920, 1080 }, { 1080, 1920 },
    { 1200, 1920 }, { 2560, 1440 }, { 1440, 2560 }, { 3440, 1440 }, { 3840, 2160 }, { 2160, 3840 }, { 4096, 2160 }
  };
  static const ls_u32  Logos[][2] = { { 0, 0 }, { 436, 302 }, { 400, 116 }, { 193, 58 }, { 460, 54 }, { 182, 208 }, { 1, 1 } };
  static const ls_u32  Counts[]   = { 1, 2, 3, 9, 13 };
  static const ls_u16  Long[]     = u"UEFI a very long name of a boot option that no screen has the room for, 0123456789";
  LS_ITEM    Items[LS_MAX_ITEMS];
  LS_INPUT   In;
  LS_LAYOUT  L;
  unsigned   S, G, N, Language, Flags;

  memset (Qr, 0xFF, sizeof (Qr));
  for (S = 0; S < sizeof (Screens) / sizeof (Screens[0]); S++) {
    for (G = 0; G < sizeof (Logos) / sizeof (Logos[0]); G++) {
      for (N = 0; N < sizeof (Counts) / sizeof (Counts[0]); N++) {
        for (Flags = 0; Flags < 32; Flags++) {
          Language = Flags & 1;
          memset (&In, 0, sizeof (In));
          fill (&In, Items, Language, Counts[N], (Flags & 8) ? Long : 0);
          In.ScreenW  = Screens[S][0];
          In.ScreenH  = Screens[S][1];
          In.LogoW    = Logos[G][0];
          In.LogoH    = Logos[G][1];
          In.Touch    = Flags & 2;
          In.Keyboard = Flags & 4;
          In.Info[0]  = u"TaishanPi 4M";
          In.Info[1]  = (N & 1) ? u"v1.1-tspi4m.1-86-gc4bccbf7-dirty" : u"0.7.0";
          In.Info[2]  = u"github.com/gahingwoo/";
          In.Info[3]  = u"edk2-rk3576";
          In.Qr       = (Flags & 16) ? Qr : 0;
          In.QrSize   = 29;
          In.Get      = get;
          snprintf (Where, sizeof (Where), "%ux%u, %s, %u systems, logo %ux%u, flags %u",
                    In.ScreenW, In.ScreenH, Language ? "zh" : "en", Counts[N], In.LogoW, In.LogoH, Flags);
          if (!LsLayout (&In, &L)) {
            CHECK (!"a layout");
            continue;
          }

          places (&In, &L);
          if (!(Flags & 6)) {
            paint (&In, &L);
          }

          /* No line of a list there is on a board is cut on the TaishanPi's panel. */
          if (!(Flags & 8) && (In.ScreenW == 800) && (In.ScreenH == 1280)) {
            CHECK ((L.Scale == 2) && (LsWidest (&In, L.Short) * L.Scale <= L.TextW));
          }

          /* What the owner asked for. */
          if (!(Flags & 8) && (Counts[N] <= 3) && (G == 1)) {
            CHECK (L.Visible == In.Count);
            CHECK (L.LogoW != 0);
            CHECK (L.InfoLines >= 2);
            if (((In.ScreenH == 1080) || (In.ScreenH == 1440)) && (In.ScreenW >= 1920)) {
              CHECK ((L.Scale == 2) && (L.InfoLines == 4) && (!In.Qr || L.QrW));
              CHECK ((L.LogoH >= 5 * 38) && (L.LogoH <= 6 * 38));
            }

            if ((In.ScreenH == 2160) && (In.ScreenW >= 3840)) {
              CHECK (L.Scale == 3);
            }
          }
        }
      }
    }
  }

  strcpy (Where, "no room");
  In.ScreenW = 200;
  CHECK (!LsLayout (&In, &L));
  In.ScreenW = 640;
  In.ScreenH = 100;
  CHECK (!LsLayout (&In, &L));

  printf ("%u checks, %u failed\n", Checks, Failed);
  return Failed != 0;
}
