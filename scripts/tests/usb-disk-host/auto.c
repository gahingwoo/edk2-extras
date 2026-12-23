/** @file
 *
 *  docs/USB-DISK-AUTO.md: the test vectors, which come from
 *  scripts/usb-disk-auto.py and so from another implementation, every way to
 *  break a request, and when a session ends by itself.
 *
 *  Copyright (c) 2026, Jiaxing Hu <gahing@gahingwoo.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#include "AutoSession.h"

#define CHECK(e)  do { if (!(e)) { printf ("%s:%d: %s\n", __FILE__, __LINE__, #e); exit (1); } } while (0)

static UINT8  Block[USB_DISK_PLACE_SIZE];

static void
FromHex (CONST char *Hex, UINT32 Crc)
{
  UINT32  i;
  unsigned  Byte;

  memset (Block, 0, sizeof (Block));
  for (i = 0; Hex[2 * i] != 0; i++) {
    CHECK (sscanf (Hex + 2 * i, "%2x", &Byte) == 1);
    Block[i] = (UINT8)Byte;
  }

  memcpy (Block + 508, &Crc, 4);
}

static void
Reseal (void)
{
  UINT32  Crc = CalculateCrc32 (Block, 508);

  memcpy (Block + 508, &Crc, 4);
}

static void
Set32 (UINT32 At, UINT32 Value)
{
  memcpy (Block + At, &Value, 4);
}

#define REQUEST_1  "555342444155544f01000000010000000100000078000000101112131415161718191a1b1c1d1e1f"
#define REQUEST_2  "555342444155544f0100000001000000070000002c010000101112131415161718191a1b1c1d1e1f"
#define COMMAND_1  "55534244434d44000100000002000000101112131415161718191a1b1c1d1e1f"

static void
Requests (void)
{
  AUTO_REQUEST  R;
  UINT32        i;

  CHECK (CalculateCrc32 ("123456789", 9) == 0xCBF43926);

  FromHex (REQUEST_2, 0xB9D6A653);
  CHECK (AutoRequestParse (Block, &R));
  CHECK (R.Storage == AUTO_STORAGE_EMMC && R.Flags == 7 && R.Timeout == 300 && R.Token[15] == 0x1F);
  FromHex (REQUEST_1, 0xC6B39F07);
  CHECK (AutoRequestParse (Block, &R));
  CHECK (R.Flags == AUTO_REQUEST_WRITE && R.Timeout == 120 && R.Token[0] == 0x10);

  for (i = 0; i < 512 * 8; i++) {                     // one wrong bit, anywhere
    Block[i / 8] ^= 1 << (i % 8);
    CHECK (!AutoRequestParse (Block, &R));
    Block[i / 8] ^= 1 << (i % 8);
  }

  //
  // Good CRC, bad content
  //
  static CONST struct { UINT32 At, Value; } Bad[] = {
    { 8, 0 }, { 8, 3 }, { 12, 0 }, { 12, 4 }, { 12, ~0u }, { 16, 8 }, { 16, 0x80000001 }, { 16, 2 }, { 16, 6 },
    { 20, 0 }, { 20, 29 }, { 20, 601 }, { 20, ~0u }, { 40, 1 }, { 504, 0x80000000 }, { 0, 0 }
  };

  for (i = 0; i < sizeof (Bad) / sizeof (Bad[0]); i++) {
    FromHex (REQUEST_1, 0);
    Set32 (Bad[i].At, Bad[i].Value);
    Reseal ();
    CHECK (!AutoRequestParse (Block, &R));
  }

  FromHex (REQUEST_1, 0);
  memset (Block + 24, 0, 16);                         // no token
  Reseal ();
  CHECK (!AutoRequestParse (Block, &R));

  static CONST struct { UINT32 At, Value; } Good[] = {
    { 12, 2 }, { 12, 3 }, { 16, 0 }, { 16, 3 }, { 16, 4 }, { 20, 30 }, { 20, 600 }
  };

  for (i = 0; i < sizeof (Good) / sizeof (Good[0]); i++) {
    FromHex (REQUEST_1, 0);
    Set32 (Good[i].At, Good[i].Value);
    Reseal ();
    CHECK (AutoRequestParse (Block, &R));
  }

  //
  // Version 2: a person.  Not in version 1, and never the whole disk.
  //
  static CONST struct { UINT32 Version, Flags; BOOLEAN Ok; } Person[] = {
    { 1, 8, FALSE }, { 1, 9, FALSE }, { 2, 8, TRUE }, { 2, 9, TRUE }, { 2, 13, TRUE }, { 2, 11, FALSE },
    { 2, 3, TRUE }, { 2, 16, FALSE }, { 3, 1, FALSE }
  };

  for (i = 0; i < sizeof (Person) / sizeof (Person[0]); i++) {
    FromHex (REQUEST_1, 0);
    Set32 (8, Person[i].Version);
    Set32 (16, Person[i].Flags);
    Reseal ();
    CHECK (AutoRequestParse (Block, &R) == Person[i].Ok);
  }

  memset (Block, 0, sizeof (Block));                  // what is there on every board today
  CHECK (!AutoRequestParse (Block, &R));
  CHECK (strcmp (AutoRequestNote (Block), "no request at sector 56") == 0);
  memcpy (Block + 0x800, AUTO_INFO_MAGIC, 8);         // a firmware with its card, and nobody asked
  CHECK (!AutoRequestParse (Block, &R));
  CHECK (strstr (AutoRequestNote (Block), "the card at sector 60 only") != NULL);
  memcpy (Block, AUTO_REQUEST_MAGIC, 8);
  CHECK (!AutoRequestParse (Block, &R));
  CHECK (strstr (AutoRequestNote (Block), "damaged") != NULL);
  memset (Block, 0xFF, sizeof (Block));
  CHECK (!AutoRequestParse (Block, &R));
  CHECK (strstr (AutoRequestNote (Block), "something else") != NULL);
}

static void
Commands (void)
{
  UINT8   Token[16];
  UINT32  i;

  for (i = 0; i < 16; i++) {
    Token[i] = 0x10 + i;
  }

  FromHex (COMMAND_1, 0x47CC0AFE);
  CHECK (AutoCommandParse (Block, Token) == AUTO_COMMAND_MASKROM);
  Token[7] ^= 1;
  CHECK (AutoCommandParse (Block, Token) == 0);
  Token[7] ^= 1;
  for (i = 0; i < 512 * 8; i++) {
    Block[i / 8] ^= 1 << (i % 8);
    CHECK (AutoCommandParse (Block, Token) == 0);
    Block[i / 8] ^= 1 << (i % 8);
  }

  Set32 (12, 1);
  Reseal ();
  CHECK (AutoCommandParse (Block, Token) == AUTO_COMMAND_RESTART);
  Set32 (12, 3);
  Reseal ();
  CHECK (AutoCommandParse (Block, Token) == 0);
  FromHex (REQUEST_1, 0xC6B39F07);
  CHECK (AutoCommandParse (Block, Token) == 0);
}

static void
Info (void)
{
  AUTO_INFO  I;
  CHAR8      Code[8];
  UINT8      Token[16] = { 1 };
  UINT32     i;

  //
  // The card of the TaishanPi 4M in the document.
  //
  memset (&I, 0, sizeof (I));
  I.BoardId         = 0x35880001;
  I.RegionCount     = 2;
  I.Region[0].First = 34 * 512;
  I.Region[0].End   = 0x7FF * 512;
  I.Region[1].First = 0x800 * 512;
  I.Region[1].End   = 0x4800 * 512;
  strcpy (I.BoardName, "TaishanPi 4M");
  I.FitFirst = 0x100000;
  I.FitBytes = 4096;
  I.FitCrc32 = 0xC71C0011;                            // of 4096 zeros
  AutoInfoSeal (&I);
  CHECK (I.Crc32 == 0xC994709D);

  AutoCode (Token, Code);
  CHECK (strlen (Code) == 6);
  for (i = 0; i < 6; i++) {
    CHECK (Code[i] >= '0' && Code[i] <= '9');
  }
}

static void
Watch (void)
{
  AUTO_WATCH  W;
  UINT64      Left;

  AutoWatchStart (&W, 5000, 120);
  CHECK (AutoWatchCheck (&W, 5000, FALSE, FALSE, 0, &Left) == AutoGoOn && Left == 120000);
  //
  // A PC that only looks at the disk does not stop the clock.
  //
  CHECK (AutoWatchCheck (&W, 60000, TRUE, FALSE, 40, &Left) == AutoGoOn && Left == 65000);
  CHECK (AutoWatchCheck (&W, 124999, TRUE, FALSE, 90, &Left) == AutoGoOn && Left == 1);
  CHECK (AutoWatchCheck (&W, 125000, TRUE, FALSE, 91, &Left) == AutoTimeout);

  AutoWatchStart (&W, 0, 30);
  CHECK (AutoWatchCheck (&W, 29000, TRUE, TRUE, 1, &Left) == AutoGoOn && Left == 600000);
  CHECK (AutoWatchCheck (&W, 500000, TRUE, TRUE, 2, &Left) == AutoGoOn);    // works
  CHECK (AutoWatchCheck (&W, 1099999, TRUE, TRUE, 2, &Left) == AutoGoOn);   // idle
  CHECK (AutoWatchCheck (&W, 1100000, TRUE, TRUE, 2, &Left) == AutoIdle);

  CHECK (AutoIsOver (AutoIdle, AUTO_REQUEST_WRITE) && AutoIsOver (AutoTimeout, 0) && !AutoIsOver (AutoGoOn, 0));
  CHECK (!AutoIsOver (AutoIdle, AUTO_REQUEST_PERSON) && AutoIsOver (AutoTimeout, AUTO_REQUEST_PERSON));

  AutoWatchStart (&W, 0, 30);
  CHECK (AutoWatchCheck (&W, 1000, TRUE, TRUE, 1, &Left) == AutoGoOn);
  CHECK (AutoWatchCheck (&W, 400000, FALSE, TRUE, 1, &Left) == AutoGoOn && Left == 30000);  // cable out
  CHECK (AutoWatchCheck (&W, 429000, TRUE, TRUE, 1, &Left) == AutoGoOn && Left == 600000);  // and in
  CHECK (AutoWatchCheck (&W, 430000, FALSE, TRUE, 1, &Left) == AutoGoOn);
  CHECK (AutoWatchCheck (&W, 459999, FALSE, TRUE, 1, &Left) == AutoGoOn);
  CHECK (AutoWatchCheck (&W, 460000, FALSE, TRUE, 1, &Left) == AutoTimeout);
}

int
main (void)
{
  Requests ();
  Commands ();
  Info ();
  Watch ();
  printf ("auto-host: all passed\n");
  return 0;
}
