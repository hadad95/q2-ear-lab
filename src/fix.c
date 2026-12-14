/* Spot and fix the EQ change: its grid and score (fix.h). */
#include "fix.h"
#include <stdlib.h>
#include <string.h>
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

void fix_ctl_start(fix_ctl_t *c) { memset(c, 0, sizeof *c), c->focus = FOCUS_FREQ; }

/* Whether the wheel is turning fast: FIX_FAST_STEPS steps, this one's n among them, within
 * FIX_FAST_MS. */
static int fast(fix_ctl_t *c, int n, long long now) {
    for (int i = 0; i < abs(n) && i < FIX_FAST_STEPS; ++i) {
        memmove(c->steps, c->steps + 1, sizeof c->steps - sizeof *c->steps);
        c->steps[FIX_FAST_STEPS - 1] = now;
    }
    return c->steps[0] && now - c->steps[0] <= FIX_FAST_MS;
}

int fix_ctl_wheel(fix_ctl_t *c, int n, long long now) {
    if (!c->editing) {
        int f = c->focus + n;
        c->focus = f < FOCUS_FREQ ? FOCUS_FREQ : f > FOCUS_CHECK ? FOCUS_CHECK : f;
        return 0;
    }
    int big = fast(c, n, now);
    if (c->focus == FOCUS_FREQ) {
        int k = c->k + n * (big ? FIX_FAST_FREQ : 1);
        k = k < FIX_K_MIN ? FIX_K_MIN : k > FIX_K_MAX ? FIX_K_MAX : k;
        if (k == c->k) return 0;
        c->k = k;
        return 1;
    }
    double g = c->g + n * (big ? FIX_FAST_GAIN : 1) * FIX_GAIN_STEP;
    g = g < -FIX_GAIN_MAX ? -FIX_GAIN_MAX : g > FIX_GAIN_MAX ? FIX_GAIN_MAX : g;
    if (g == c->g) return 0;
    c->g = g;
    return 1;
}

int fix_ctl_centre(fix_ctl_t *c) {
    if (c->focus == FOCUS_CHECK) return 1;
    c->editing = !c->editing;
    memset(c->steps, 0, sizeof c->steps); /* a new edit starts slow */
    return 0;
}

int fix_ctl_return(fix_ctl_t *c) {
    if (!c->editing) return 0;
    c->editing = 0;
    memset(c->steps, 0, sizeof c->steps);
    return 1;
}
