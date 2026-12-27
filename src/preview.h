/* Adapted from q2-attune v1.2.1 (src/sound.h). */
/* What Tuning and Calibrate play, on the shared output (output.h) once sound_take has the sound:
 * a whole song, decoded as it plays, through the sliders' filters; or Calibrate's tones. */
#ifndef PREVIEW_H
#define PREVIEW_H
#include "calib.h"
#include "dsp.h"

#define PREVIEW_RATE 48000

/* The song at path played from start_s (seconds into the file), and again from there at end_s
 * (0: its end), through the chain. 1 when it plays. */
int preview_start(const char *path, double start_s, double end_s);
/* Calibrate's signals (calib.h's tones_t, filled on the output thread), no filters. 1 when it
 * plays. preview_stop stops it. */
int tones_start(tones_t *t);
void preview_stop(void);              /* faded out first */
void preview_chain(const chain_t *c); /* faded in over the next block */
void preview_pause(int on);           /* faded out and in; the song waits */
/* Not empty when the preview stopped on an error (the song couldn't be decoded, the output
 * failed). */
const char *preview_error(void);

#endif
