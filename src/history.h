/* The history (PLAN.md, Results): app_dir/history.csv, one row per trial, for a computer to read:
 * run (its start), time, mode, level, band (Hz, or Name the change's word), gain (dB), q, answer,
 * correct (1 or 0), material.
 * RFC 4180: a field holding a comma, a quote or a line end is quoted, its quotes doubled. */
#ifndef HISTORY_H
#define HISTORY_H
#include <time.h>

#define HISTORY_FILE "history.csv"
#define HISTORY_HEAD "run,time,mode,level,band,gain,q,answer,correct,material\n"

typedef struct {
    time_t run, time;
    const char *mode, *level;  /* "peakdip", "band-peak"; "octave", "3", "third-mid" */
    const char *band;          /* the change asked about: "1000" (Hz), or the word: "warmer" */
    double gain, q;            /* its gain in dB (signed; a tilt's span) and Q */
    const char *answer;        /* as chosen: "1000", "peak", "boxy" */
    int correct;
    const char *material;      /* the song's path, or "pink noise" */
} trial_rec_t;

/* The row appended, the head first when the file is new. 1 when written. */
int history_add(const trial_rec_t *t);
/* A row's text into out (the checks read it); its length, 0 when it doesn't fit. */
int history_row(const trial_rec_t *t, char *out, int n);

#endif
