/* The program material's excerpt (PLAN.md, Program material): 20 s from a song's middle, decoded
 * once with the Q2's own FFmpeg 4.2 and resampled to 48 kHz stereo, held as s16 (3.8 MB). */
#ifndef EXCERPT_H
#define EXCERPT_H
#include "earlab.h"
#include <signal.h>
#include <stdint.h>

#define EXCERPT_S 20.0
#define EXCERPT_MIN_SONG_S (EXCERPT_S + 10) /* a shorter song can't give an excerpt clear of its ends */

typedef struct {
    short *lr;          /* frames of interleaved stereo at AB_RATE, malloc'd */
    int frames;
    double start_s, song_s; /* where in the file it starts, and the song's length (a CUE track's own) */
    char path[PATH_N];
} excerpt_t;

/* path's excerpt into e: from a random place within the song's middle half (its centre when the
 * song is shorter), EXCERPT_S long. from_s and to_s: a CUE track's part of the file, taken as the
 * song (0 and 0: the whole file; to_s 0: to its end). 1 when decoded; else 0 with why (for the log), or -1
 * when it is that place that doesn't decode to its end, such as a part of the card that can't be read: another may.
 * Gives up when *stop is set. */
int excerpt_load(const char *path, double from_s, double to_s, unsigned *seed, excerpt_t *e, volatile sig_atomic_t *stop, char *why, size_t n);
void excerpt_free(excerpt_t *e);

/* To 48 kHz stereo float, for sound of that channel layout, sample format and rate; 0 when it can't. Mono is as
 * loud in each ear as it is in the file: libswresample's own mix would play it 3 dB quieter. */
struct SwrContext *excerpt_resampler(int64_t layout, int format, int rate);

#endif
