/* Adapted from q2-attune v1.2.1 (src/sound.h). */
/* What Tuning and Calibrate play, on the shared output (output.h) once sound_take has the sound:
 * a whole song, decoded as it plays, through the sliders' filters; or Calibrate's tones. */
#ifndef PREVIEW_H
#define PREVIEW_H
#include "calib.h"
#include "dsp.h"
#include "earlab.h"

#define PREVIEW_RATE 48000

/* The song at path through the chain, from at.at_s to its end, then round and round from its start
 * (at: earlab.h, a CUE track's part of its file); a place outside the song is its start. 1 when it plays. */
int preview_start(const char *path, place_t at);
/* Calibrate's signals (calib.h's tones_t, filled on the output thread), no filters. 1 when it
 * plays. preview_stop stops it. */
int tones_start(tones_t *signals);
void preview_stop(void);              /* faded out first */
/* The EQ, faded in over the next block; louder: about how many dB louder than the song alone it is */
void preview_chain(const chain_t *chain, double louder);
/* The song without it, faded as well and as loud: louder or quieter would sound better or worse for that alone */
void preview_bypass(int on);
void preview_pause(int on);           /* faded out and in; the song waits */
int preview_rate(void);               /* the song's own rate, 0 until its first sound is decoded */
/* Not empty when the preview stopped on an error (the song couldn't be decoded, the output
 * failed). */
const char *preview_error(void);

#endif
