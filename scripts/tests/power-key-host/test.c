// SPDX-License-Identifier: BSD-2-Clause-Patent
/*
 * HoldPlan.h: a script of looks at the key, 100 ms apart unless it says so.
 * u up, d down, ? no answer; a digit n is a gap of n seconds without looks,
 * as when the firmware is busy at a higher level. The result is the number of
 * the look that counted, or 0.
 */
#include <stdio.h>
#include "HoldPlan.h"
#include "Rk806Key.h"

static int fails, checks;

static int run(HOLD_PLAN *p, const char *s, unsigned long long *t, int *times)
{
    int look = 0, first = 0;

    *times = 0;
    for (; *s; s++) {
        if (*s >= '1' && *s <= '9') {
            *t += 1000ull * (*s - '0');
            continue;
        }
        *t += HOLD_POLL_MS;
        look++;
        if (HoldLook(p, *s == 'u' ? HoldKeyUp : *s == 'd' ? HoldKeyDown : HoldKeyUnknown, *t)) {
            (*times)++;
            if (!first) first = look;
        }
    }
    return first;
}

static void check(const char *what, const char *s, int want, int want_times)
{
    HOLD_PLAN p = { 0 };
    unsigned long long t = 5000;
    int times, got = run(&p, s, &t, &times);

    checks++;
    if (got != want || times != want_times) {
        fails++;
        printf("FAIL %s: look %d (%d times), want %d (%d)\n", what, got, times, want, want_times);
    }
}

#define TEN "dddddddddd"

int main(void)
{
    check("nothing", "uuuuuuuuuuuuuuuuuuuu", 0, 0);
    check("a tap", "uuuduuuuudduuuuu", 0, 0);
    check("0.9 s", "uu" TEN "uuu", 0, 0);
    check("1 s", "uu" TEN "d" "uuu", 13, 1);
    check("held on: once", "uu" TEN TEN TEN TEN "uu", 13, 1);
    check("two holds", "uu" TEN "d" "u" TEN "d" "u", 13, 2);
    check("the press that switched the board on", TEN TEN TEN "uuuu", 0, 0);
    check("and the next one", TEN TEN "uu" TEN "d", 33, 1);
    check("one look up while it is still down", TEN "u" TEN TEN, 0, 0);
    check("two taps a long time apart", "uud3d3du", 0, 0);
    check("a tap before a busy time, and a short press after", "uud5dddu", 0, 0);
    check("no answer is not a press", "uu????????????????????", 0, 0);
    check("no answer in between", "uudddd??dddd?du", 14, 1);
    check("no answer never arms", "????" TEN TEN, 0, 0);

    /* The registers. */
    checks += 5;
    if (RK806_ID(0x80, 0x6A) != RK806_ID_EXPECTED) { fails++; puts("FAIL the RK806S-5 of the TaishanPi 3M"); }
    if (RK806_ID(0x00, 0x00) == RK806_ID_EXPECTED || RK806_ID(0xFF, 0xFF) == RK806_ID_EXPECTED) { fails++; puts("FAIL a dead bus"); }
    if (RK806_ID(0x80, 0x90) == RK806_ID_EXPECTED) { fails++; puts("FAIL an RK809"); }
    if (RK806_PWRON_LP_OFF_TIME(0x30) != 3 || RK806_PWRON_LP_ACT(0x40) != 1) { fails++; puts("FAIL long press fields"); }
    if (RK806_PWRON_LP_TM_SEL(0x0C) != 3 || RK806_PWRON_DB_SEL(0x03) != 3 || RK806_PWRON_ON_TIME(0x80) != 1) { fails++; puts("FAIL key fields"); }

    printf("power-key: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
