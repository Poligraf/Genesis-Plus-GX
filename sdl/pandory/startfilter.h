/* Pandory DX cabinet Start keys (1 and 2), frame by frame. Pure: the clock is the frames it is stepped with.
 * C port of the tested reference in the Pandory DX porting playbook (Appendix B), without the coin: a Mega Drive
 * pad's Start is a real button.
 *
 *  - 1 and 2 pressed together open and close the menu (a cabinet may have no Select). So that the first of the two
 *    does nothing in the game, a press is held back PDX_HOLDBACK frames (100 ms at 60 Hz); if the chord comes
 *    meanwhile, pdx_start_cancel() drops it.
 *  - A tap shorter than that still reaches the game: Start is given for at least PDX_PULSE frames.
 */
#ifndef PDX_STARTFILTER_H
#define PDX_STARTFILTER_H

#define PDX_HOLDBACK 6 /* frames a press is held back */
#define PDX_PULSE    5 /* the shortest Start the game gets (a quick tap) */

typedef struct { int age; int was; int blocked; } pdx_start_t;

static inline void pdx_start_init(pdx_start_t *s) { s->age = -1; s->was = 0; s->blocked = 0; }

/* `down`: the key as it is this frame. Returns whether the game gets Start this frame. */
static inline int pdx_start_step(pdx_start_t *s, int down)
{
  const int pressed = down && !s->was;
  int age, out;
  s->was = down;
  if (s->blocked) { s->blocked = down; return 0; } /* after a chord or the menu: nothing until the key is let go */
  if (s->age < 0)
  {
    if (!pressed) return 0;
    s->age = 0;
  }
  age = s->age++;
  if (age < PDX_HOLDBACK) return 0;
  out = down || age < PDX_HOLDBACK + PDX_PULSE;
  if (!out) s->age = -1; /* done: the next press starts again */
  return out;
}

/* The chord came (or the menu is open): what was pressed comes to nothing, and nothing more until let go. */
static inline void pdx_start_cancel(pdx_start_t *s) { s->age = -1; s->blocked = 1; }

/* Is this key-down the second of a 1+2 chord? (`other`: the other Start key is held now) */
static inline int pdx_chord_down(int is_start_key, int repeat, int other, int *latched)
{
  if (!is_start_key || repeat || *latched || !other) return 0;
  *latched = 1; /* once, until both are let go */
  return 1;
}
static inline void pdx_chord_release(int one_held, int two_held, int *latched)
{
  if (!one_held && !two_held) *latched = 0;
}

#endif
