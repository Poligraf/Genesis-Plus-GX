/* Unit test for the Start filter. Build: gcc -std=c99 -I.. start_test.c && ./a.out  -> "start keys ok" */
#include <stdio.h>
#include "startfilter.h"

static int fails;
#define CHECK(c, msg) do { if (!(c)) { printf("FAIL: %s (line %d)\n", msg, __LINE__); fails++; } } while (0)

/* press for `len` frames, then release for 40; returns frames in which the game saw Start, and the first such frame */
static void press(int len, int *count, int *first)
{
  pdx_start_t s; int f; *count = 0; *first = -1;
  pdx_start_init(&s);
  for (f = 0; f < len + 40; f++)
  {
    int o = pdx_start_step(&s, f < len);
    if (o) { (*count)++; if (*first < 0) *first = f; }
  }
}

int main(void)
{
  int len, c, first;
  pdx_start_t s;

  /* every press length from 1 to 30 frames: Start arrives, never before the hold-back, at least PDX_PULSE long */
  for (len = 1; len <= 30; len++)
  {
    press(len, &c, &first);
    CHECK(first == PDX_HOLDBACK, "Start begins exactly after the hold-back");
    CHECK(c >= PDX_PULSE, "a quick tap still gives a full pulse");
    if (len > PDX_HOLDBACK + PDX_PULSE) CHECK(c == len - PDX_HOLDBACK, "a long press is followed to its end");
  }

  /* chord: both keys cancelled 3 frames apart -> nothing for either key, even while held */
  {
    pdx_start_t a, b; int f, seen = 0, latched = 0, chords = 0;
    pdx_start_init(&a); pdx_start_init(&b);
    for (f = 0; f < 60; f++)
    {
      int d1 = f >= 0 && f < 30, d2 = f >= 3 && f < 30;
      if (f == 3) { if (pdx_chord_down(1, 0, d1, &latched)) { pdx_start_cancel(&a); pdx_start_cancel(&b); chords++; } }
      seen += pdx_start_step(&a, d1);
      seen += pdx_start_step(&b, d2);
      pdx_chord_release(d1, d2, &latched);
    }
    CHECK(chords == 1, "the chord is seen once");
    CHECK(seen == 0, "a chord gives the game no Start at all");
    /* presses work again afterwards */
    for (f = 0; f < 40; f++) seen += pdx_start_step(&a, f < 20);
    CHECK(seen > 0, "Start works again after a chord");
  }

  /* a key held through a cancel stays dead until let go */
  pdx_start_init(&s);
  { int f, seen = 0;
    for (f = 0; f < 5; f++) pdx_start_step(&s, 1);
    pdx_start_cancel(&s);
    for (f = 0; f < 30; f++) seen += pdx_start_step(&s, 1);
    CHECK(seen == 0, "held key stays dead after cancel");
    pdx_start_step(&s, 0);
    for (f = 0; f < 20; f++) seen += pdx_start_step(&s, 1);
    CHECK(seen > 0, "key works again once let go");
  }

  /* a second chord key pressed in the same frame as the cancel cannot start anything */
  pdx_start_init(&s);
  { int seen = 0, f;
    pdx_start_cancel(&s);
    for (f = 0; f < 30; f++) seen += pdx_start_step(&s, 1);
    CHECK(seen == 0, "cancel blocks unconditionally");
  }

  if (!fails) printf("start keys ok\n");
  return fails != 0;
}
