/* Spot and fix (PLAN.md, mode 5): the hidden change, the listener's correction, and the score: the RMS
 * of their combined response, in dB, over log-spaced frequencies from 31.25 Hz to 16 kHz, against
 * the hidden change's own. Frequencies on a grid of sixths of an octave about 1 kHz, gains in
 * half dB, so a perfect fix is on the grid. */
#ifndef FIX_H
#define FIX_H
#include "dsp.h"

#define FIX_Q 1.41        /* both filters an octave wide: the wheel sets frequency and gain only */
#define FIX_K_MIN (-30)   /* 31.25 Hz, the lowest the correction goes */
#define FIX_K_MAX 24      /* 16 kHz */
#define FIX_HIDE_MIN (-24) /* the hidden change: 62.5 Hz to 8 kHz */
#define FIX_HIDE_MAX 18
#define FIX_GAIN_MAX 12.0
#define FIX_GAIN_STEP 0.5
#define FIX_FIXED 0.25    /* fixed: at most a quarter of the error left */

double fix_hz(int k); /* 1000 * 2^(k/6) */
/* The RMS (dB) of p's response over the scored range. */
double fix_rms(const preset_t *p);
/* hidden plus the correction (fc fix_hz(k), gain g) into both */
void fix_both(const band_t *hidden, int k, double g, preset_t *both);

#endif
