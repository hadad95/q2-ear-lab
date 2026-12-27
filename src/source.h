/* A run's material, an excerpt at a time (PLAN.md, Program material): from the material chosen on
 * the page, decoded, looped, and measured once: its loudness and its third-octave levels. */
#ifndef SOURCE_H
#define SOURCE_H
#include "bands.h"
#include "excerpt.h"
#include "loud.h"

#define SOURCE_SONGS 8 /* songs picked at a time; the next excerpt takes the next */
#define QUIET_LUFS (-45) /* an excerpt quieter than this is skipped: it can't reveal anything */
#define NOISE_DB (-16)   /* pink noise's RMS, dBFS */

typedef struct {
    material_t mat;
    excerpt_t ex;
    int loop;                 /* frames in the loop (ab_loop) */
    loud_t flat;              /* its loudness and peak, flat */
    double thirds[THIRDS];    /* its third-octave levels */
    char name[256];           /* the song's name, or "Pink noise" */
    char paths[SOURCE_SONGS][PATH_N];
    int npaths, next;
    char last[PATH_N];        /* MAT_LAST's song, "" when none was playing or paused */
    char last_title[256];
    place_t last_at;          /* its place in the file: a CUE track's part of the album's */
    unsigned seed;
} source_t;

/* Ready to load from the material on the card. Before the sound is taken: taking it stops Pod's
 * queue, and the last song played is read from the player's state. */
void source_init(source_t *s);
/* The next excerpt that decodes and isn't too quiet; 1 when there is one, else 0 with why (for
 * the screen). note shows what it's doing; stop ends it. */
int source_next(source_t *s, volatile sig_atomic_t *stop, void (*note)(const char *), char *why, size_t n);
void source_free(source_t *s);

#endif
