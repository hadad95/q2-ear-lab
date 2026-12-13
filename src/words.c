/* The word table (words.h). Attune's: tilt HSC/LSC 1 kHz Q 0.5, rumble LSC 60 Hz Q 0.7, body PK
 * 120 Hz Q 1, warmth PK 300 Hz Q 1 (+ warmer), presence PK 2 kHz Q 1, edge PK 4 kHz Q 1.4,
 * sibilance PK 7 kHz Q 3 (a cut only there), air HSC 10 kHz Q 0.7. EQ Trainer's own: boxy, a peak
 * at 500 Hz (the 300-600 Hz "box"); nasal, a narrower peak at 1 kHz; sibilant, Attune's sibilance
 * band boosted. */
#include "words.h"
#include <math.h>
#include <stdio.h>

const word_t WORD[WORDS] = {
    [W_BRIGHTER] = { "brighter", W_TILT, 1000, 0.5, 1 },
    [W_DARKER] = { "darker", W_TILT, 1000, 0.5, -1 },
    [W_MORE_RUMBLE] = { "more rumble", F_LSC, 60, 0.7, 1 },
    [W_LESS_RUMBLE] = { "less rumble", F_LSC, 60, 0.7, -1 },
    [W_FULLER] = { "fuller", F_PK, 120, 1.0, 1 },
    [W_THINNER] = { "thinner", F_PK, 120, 1.0, -1 },
    [W_WARMER] = { "warmer", F_PK, 300, 1.0, 1 },
    [W_CLEARER] = { "clearer", F_PK, 300, 1.0, -1 },
    [W_MORE_PRESENCE] = { "more presence", F_PK, 2000, 1.0, 1 },
    [W_LESS_PRESENCE] = { "less presence", F_PK, 2000, 1.0, -1 },
    [W_EDGIER] = { "edgier", F_PK, 4000, 1.4, 1 },
    [W_SMOOTHER] = { "smoother", F_PK, 4000, 1.4, -1 },
    [W_SIBILANT] = { "sibilant", F_PK, 7000, 3.0, 1 },
    [W_LESS_SIBILANT] = { "less sibilant", F_PK, 7000, 3.0, -1 },
    [W_MORE_AIR] = { "more air", F_HSC, 10000, 0.7, 1 },
    [W_LESS_AIR] = { "less air", F_HSC, 10000, 0.7, -1 },
    [W_BOXY] = { "boxy", F_PK, 500, 1.4, 1 },
    [W_NASAL] = { "nasal", F_PK, 1000, 2.0, 1 },
};

void word_change(int w, double level, preset_t *p) {
    const word_t *d = &WORD[w];
    double g = d->sign * level;
    p->n = 0;
    if (d->type == W_TILT) {
        p->b[p->n++] = (band_t){ F_HSC, d->fc, g / 2, d->q };
        p->b[p->n++] = (band_t){ F_LSC, d->fc, -g / 2, d->q };
    } else {
        p->b[p->n++] = (band_t){ d->type, d->fc, g, d->q };
    }
}

void word_span(int w, double *lo, double *hi) {
    const word_t *d = &WORD[w];
    /* a peak's -3 dB width in octaves from its Q, at least an octave: a narrow peak still moves
     * the octave about it, and a third's level is too uncertain to rest on */
    double bw = fmax(1, 2 / log(2) * asinh(1 / (2 * d->q)));
    *lo = 20, *hi = 20000;
    if (d->type == F_PK) *lo = d->fc / pow(2, bw / 2), *hi = d->fc * pow(2, bw / 2);
    else if (d->type == F_LSC) *hi = d->fc;
    else if (d->type == F_HSC) *lo = d->fc;
}

void hz_text(double fc, char *out, size_t n) {
    if (fc >= 1000) snprintf(out, n, "%.3g kHz", fc / 1000);
    else snprintf(out, n, "%.0f Hz", fc);
}

void word_text(int w, double level, char *out, size_t n) {
    const word_t *d = &WORD[w];
    char f[24], g[24];
    hz_text(d->fc, f, sizeof f);
    snprintf(g, sizeof g, "%s%.1f dB", d->sign > 0 ? "+" : "\xe2\x88\x92", level); /* as ui.c's db_text */
    const char *what = d->type == W_TILT ? "a tilt about"
                       : d->type == F_LSC ? "a bass shelf below"
                       : d->type == F_HSC ? "a treble shelf from"
                       : d->sign > 0      ? "a peak at"
                                          : "a dip at";
    snprintf(out, n, "%s %s, %s", what, f, g);
}
