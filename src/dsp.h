/* Adapted from q2-attune v1.2.1 (src/dsp.h). */
/* The filters: bands as biquads, computed as Q2 Pod computes them (q2-pod patch/peq.c, the RBJ
 * cookbook), their response for the curves, and the chain a player runs them through; and Tuning's
 * sliders as bands, and bands as Equalizer APO text for Q2 Pod's EQ, so what Tuning plays is what
 * Apply plays. */
#ifndef DSP_H
#define DSP_H
#include <stddef.h>

enum { F_PK, F_LSC, F_HSC };
typedef struct {
    int type;              /* F_ */
    double fc, gain, q;    /* Hz, dB, Q */
} band_t;

#define BANDS_MAX 24 /* a calibration's 8 filters and the sliders' 13 (Q2 Pod takes 30); a trial's change is one or two */
typedef struct {
    int n;
    band_t b[BANDS_MAX];
} preset_t;

typedef struct {
    double b0, b1, b2, a1, a2; /* normalized by a0 */
} coeff_t;

/* A band's coefficients at rate, as q2-pod's peq_compile: identity for 0 dB or a centre at or
 * above Nyquist. LSC and HSC take the frequency as given (APO's centre form). */
coeff_t band_coeff(const band_t *b, double rate);
/* The preset's response at f, dB, as the biquads at rate give it. */
double preset_db(const preset_t *p, double f, double rate);
/* preset_db at each of n frequencies into db, the coefficients worked out once: for a sweep. */
void preset_response(const preset_t *p, double rate, const double *f, double *db, int n);

/* Q2 Pod's Auto preamp for the preset at rate, dB (<= 0): minus the largest response peak over
 * its sweep (q2-pod peq_auto: 1024 log-spaced points from 1 Hz to Nyquist, and the centres),
 * never a boost, at most -60. */
double preset_auto_preamp(const preset_t *p, double rate);
/* The preset as Equalizer APO text, one "Filter N: ON PK Fc <Hz> Hz Gain <dB> dB Q <q>" a band,
 * no Preamp line (Auto). An empty preset gets one OFF band, so the text is never without a
 * filter. Its length, or 0 when it doesn't fit in n. */
size_t preset_text(const preset_t *p, char *out, size_t n);

/* ---- Tuning's sliders, in steps: a step is always the same dB ------------------------------ */

#define SLIDERS 10
#define SLIDER_BANDS 4
#define SLIDER_END 40 /* each goes from -40 to 40 */
typedef struct {
    int type;           /* F_ */
    double fc, q, step; /* step: the dB one step adds */
} slider_band_t;
typedef struct {
    const char *key;       /* in a profile's sliders.txt */
    const char *name;      /* on screen, */
    const char *low, *high; /* and what each end does */
    slider_band_t band[SLIDER_BANDS]; /* the filters it moves; fc 0 past the last */
} slider_t;
extern const slider_t SLIDER[SLIDERS];

/* Tuning's bands appended to p. A slider at 0 adds none, unless keep: the preview's
 * chain keeps every band in its place, so a slider crossing 0 keeps its band's memory. */
void tuning_bands(const double v[SLIDERS], preset_t *p, int keep);
/* v as a slider's whole step, -SLIDER_END to SLIDER_END. */
double slider_clamp(double v);

/* ---- The chain: float, stereo, a block at a time ------------------------------------------ */

typedef struct {
    int n;
    float g;              /* a gain after the bands, linear */
    coeff_t c[BANDS_MAX];
} chain_t;
typedef struct {
    float z[BANDS_MAX][2][2]; /* each band's two delays, per channel */
} chain_mem_t;

/* p's bands at rate, then gain_db. */
void chain_make(const preset_t *p, double rate, double gain_db, chain_t *c);
/* The same as Q2 Pod's EQ plays them on a song at the rate song, which it doesn't resample: a filter near the top
 * of the range isn't the same at 48 and at 96 kHz. */
void chain_make_for(const preset_t *p, double rate, double song, double gain_db, chain_t *c);
/* |H|^2 of n biquads in a row at f */
double power_all(const coeff_t *k, int n, double f, double rate);
/* lr, frames of interleaved left and right, filtered in place. */
void chain_run(const chain_t *c, chain_mem_t *m, float *lr, int frames);
/* As chain_run, from the chain from to the chain to over the block (4096 frames at most): both
 * run on the same input, to's memory starting as from's (so both should have their bands in the
 * same places: a band at 0 dB is a place kept), and the output fades from one to the other, so
 * a change doesn't click. m is to's memory after it. Not reentrant: the output thread's. */
void chain_fade(const chain_t *from, const chain_t *to, chain_mem_t *m, float *lr, int frames);

#endif
