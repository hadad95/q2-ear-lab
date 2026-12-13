/* EQ Trainer's word table (PLAN.md, mode 4: Name the change): each word a change and its filter.
 * It starts from Attune's sliders (q2-attune src/dsp.c, SLIDER), both ends of each, with Attune's
 * filter for each, so a word both apps use means the same change; then adds words Attune has no
 * slider for: boxy, nasal, and sibilant (a boost). Every filter is a starting value, to be checked
 * by ear. */
#ifndef WORDS_H
#define WORDS_H
#include "dsp.h"
#include <stddef.h>

enum {
    W_BRIGHTER, W_DARKER, W_MORE_RUMBLE, W_LESS_RUMBLE, W_FULLER, W_THINNER, W_WARMER, W_CLEARER,
    W_MORE_PRESENCE, W_LESS_PRESENCE, W_EDGIER, W_SMOOTHER, W_SIBILANT, W_LESS_SIBILANT, W_MORE_AIR,
    W_LESS_AIR, W_BOXY, W_NASAL, WORDS
};

#define W_TILT 3 /* type: Attune's tilt, a high shelf up and a low shelf down at fc */

typedef struct {
    const char *word;  /* "warmer" */
    int type;          /* F_PK, F_LSC, F_HSC or W_TILT */
    double fc, q;
    int sign;          /* +1 a boost (brighter: the treble up), -1 a cut */
} word_t;

extern const word_t WORD[WORDS];

/* Word w's change at the staircase's level (dB, > 0): its filters into p. A tilt's level is the
 * difference between its ends, half of it on each shelf. */
void word_change(int w, double level, preset_t *p);
/* The range [lo, hi] Hz word w changes, for the band-energy check: a peak's octave-wide (or wider)
 * band, a shelf's side of fc; a tilt's the whole range. */
void word_span(int w, double *lo, double *hi);
/* Word w's change as words: "a peak at 300 Hz, +6.0 dB", "a treble shelf from 10 kHz, -4.5 dB",
 * "a tilt about 1 kHz, +6.0 dB". */
void word_text(int w, double level, char *out, size_t n);
/* fc as words: "300 Hz", "1.25 kHz" */
void hz_text(double fc, char *out, size_t n);

#endif
