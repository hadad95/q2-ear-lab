/* The program material's excerpt (PLAN.md, Program material): 20 s from a song's middle, decoded
 * once with the Q2's own FFmpeg 4.2 and resampled to 48 kHz stereo, held as s16 (3.8 MB). */
#ifndef EXCERPT_H
#define EXCERPT_H
#include "eqtrainer.h"
#include <signal.h>

#define EXCERPT_S 20.0
#define EXCERPT_MIN_SONG_S (EXCERPT_S + 10) /* a shorter song can't give an excerpt clear of its ends */

typedef struct {
    short *lr;          /* frames of interleaved stereo at AB_RATE, malloc'd */
    int frames;
    double start_s, song_s; /* where in the song it starts, and the song's length */
    char path[PATH_N];
} excerpt_t;

/* path's excerpt into e: from a random place within the song's middle half (its centre when the
 * song is shorter), EXCERPT_S long. 1 when decoded; else 0 with why (for the log). Gives up when
 * *stop is set. */
int excerpt_load(const char *path, unsigned *seed, excerpt_t *e, volatile sig_atomic_t *stop, char *why, size_t n);
void excerpt_free(excerpt_t *e);

#endif
