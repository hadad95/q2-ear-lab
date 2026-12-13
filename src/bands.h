/* The band-energy check (PLAN.md, Revealing material): an excerpt's long-term third-octave levels,
 * and whether it has enough in a band for a question about that band to be fair. A band more than
 * BANDS_MARGIN dB under the excerpt's average level isn't asked about (Olive 1994: the material
 * decides most of how a listener does). */
#ifndef BANDS_H
#define BANDS_H

#define THIRDS 28           /* third-octave bands, 31.5 Hz to 16 kHz */
#define BANDS_MARGIN 20.0   /* PLAN.md's starting value, to tune by testing */

/* The k-th band's exact centre, 1000 * 2^((k - 15) / 3) Hz: k 0 is 31.5 Hz, k 15 is 1 kHz. */
double third_fc(int k);

/* The excerpt's level in each third-octave band, dB (relative: only differences matter), from the
 * mid of its frames of interleaved stereo s16 at rate. */
void bands_measure(const short *lr, int frames, double rate, double db[THIRDS]);
/* How far the band [lo, hi] Hz sits under the excerpt's average: the mean power of the third
 * octaves whose centres fall in it, against the mean over all of them, dB (+ above, - below). */
double band_level(const double db[THIRDS], double lo, double hi);
/* 1 when a change in [lo, hi] can be asked about: band_level at least -BANDS_MARGIN. */
int band_revealed(const double db[THIRDS], double lo, double hi);

#endif
