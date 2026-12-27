/* Loudness as ITU-R BS.1770-4 measures it (PLAN.md, research basis 7): K-weighting, 400 ms blocks
 * every 100 ms, the absolute gate at -70 LKFS and the relative gate 10 LU under the absolutely
 * gated loudness; left and right weighted 1. So A and B can be matched, and the answer is never
 * "the louder one". */
#ifndef LOUD_H
#define LOUD_H
#include "dsp.h"

#define LOUD_SILENT (-200.0) /* the loudness of a signal with no block over the absolute gate */

/* K-weighting's two stages at rate: the high shelf (k[0]) and the high-pass (k[1]), derived from
 * their analogue prototypes, so that at 48 kHz they are the standard's own coefficients. */
void kweight(double rate, coeff_t k[2]);

typedef struct loud {
    double lufs; /* LKFS, LOUD_SILENT when nothing passes the gates */
    double peak; /* the largest sample's magnitude, 1 = full scale, after c */
} loud_t;

/* The loudness of frames of interleaved stereo s16 at rate, played through c (its bands and its
 * gain, memory from zero) when c isn't 0. */
loud_t loudness(const short *lr, int frames, double rate, const chain_t *c);

/* About how many dB louder p makes music, worked out without a song: K-weighted, over noise with
 * music's usual balance. Never more than p's largest gain. Within 1 dB of loudness() for about 95% of
 * 56 songs with 60 slider settings each. */
double loud_change(const preset_t *p, double rate);

/* How much louder a song is with an EQ than without, from the song itself as it plays: K-weighted, over about its
 * last ten seconds, starting from loud_change's guess. So the song without the EQ can be played as loud. */
typedef struct {
    double guess, dry, wet; /* the guess, a power; the song's energy without the EQ and with it */
    chain_mem_t dry_mem, wet_mem;
} fair_t;
void fair_begin(fair_t *fair);                 /* another song */
void fair_guess(fair_t *fair, double db);      /* another EQ, that makes about db of difference */
void fair_hear(fair_t *fair, const float *dry, const float *wet, int frames, double rate); /* a block, up to 1024 */
float fair_gain(const fair_t *fair);           /* for the song without it; never over 1 */

#endif
