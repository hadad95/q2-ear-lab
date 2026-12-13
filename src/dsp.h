/* Adapted from q2-attune v1.2.0 (src/dsp.h). */
/* The filters: bands as biquads, computed as Q2 Pod computes them (q2-pod patch/peq.c, the RBJ
 * cookbook), their response for the curves, and the chain the B side plays through. */
#ifndef DSP_H
#define DSP_H

enum { F_PK, F_LSC, F_HSC };
typedef struct {
    int type;              /* F_ */
    double fc, gain, q;    /* Hz, dB, Q */
} band_t;

#define BANDS_MAX 8 /* a trial's change: a band or two (a tilt is a shelf pair) */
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
/* lr, frames of interleaved left and right, filtered in place. */
void chain_run(const chain_t *c, chain_mem_t *m, float *lr, int frames);
/* As chain_run, from the chain from to the chain to over the block (4096 frames at most): both
 * run on the same input, to's memory starting as from's (so both should have their bands in the
 * same places: a band at 0 dB is a place kept), and the output fades from one to the other, so
 * a change doesn't click. m is to's memory after it. Not reentrant: the output thread's. */
void chain_fade(const chain_t *from, const chain_t *to, chain_mem_t *m, float *lr, int frames);

#endif
