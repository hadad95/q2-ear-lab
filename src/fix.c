/* Spot and fix the EQ change: its grid and score (fix.h). */
#include "fix.h"
#include <math.h>

#define POINTS 120 /* about 12 a third of an octave: enough for an octave-wide filter's shape */

double fix_hz(int k) { return 1000 * pow(2, k / 6.0); }

double fix_rms(const preset_t *p) {
    double f[POINTS], db[POINTS], sum = 0;
    for (int i = 0; i < POINTS; ++i) f[i] = fix_hz(FIX_K_MIN) * pow(fix_hz(FIX_K_MAX) / fix_hz(FIX_K_MIN), i / (POINTS - 1.0));
    preset_response(p, 48000, f, db, POINTS);
    for (int i = 0; i < POINTS; ++i) sum += db[i] * db[i];
    return sqrt(sum / POINTS);
}

void fix_both(const band_t *hidden, int k, double g, preset_t *both) {
    both->n = 0;
    both->b[both->n++] = *hidden;
    both->b[both->n++] = (band_t){ F_PK, fix_hz(k), g, FIX_Q };
}
