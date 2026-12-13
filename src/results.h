/* Results (PLAN.md, Results): history.csv read back. A run's threshold is not stored: its answers
 * are replayed through its mode's staircase (stair.c is deterministic), so the trials stay the one
 * record. Spot and fix runs score the share of the error removed. Per band (or word): how often right,
 * which shows the hardest after enough trials. */
#ifndef RESULTS_H
#define RESULTS_H
#include "modes.h"

#define RESULTS_RUNS 60   /* a level's latest runs kept */
#define RESULTS_BANDS 32
#define BAND_ENOUGH 8     /* trials of a band before it's ranked */
#define FIXIT_KEY "fixit"

typedef struct {
    char when[20];        /* the run's start, as history.csv has it: 2026-12-13T14:05:00 */
    double value;         /* the threshold in dB (magnitude), or, for Spot and fix, the share removed (0-1); < 0 none */
    int trials, right, done; /* done: STAIR_ (Spot and fix: STAIR_GOING) */
} run_sum_t;

typedef struct {
    char name[24];
    int n, right;
} band_sum_t;

typedef struct {
    const drill_t *m;     /* 0 for Spot and fix */
    const char *key;      /* the drill's key, or FIXIT_KEY */
    int runs;             /* all of them; the latest RESULTS_RUNS in run[], oldest first */
    run_sum_t run[RESULTS_RUNS];
    int nbands;
    band_sum_t band[RESULTS_BANDS];
} level_sum_t;

typedef struct {
    int n;
    level_sum_t level[24];
} results_t;

/* history.csv read into r: the levels in the modes' order, Spot and fix last, only those with runs.
 * 0 when there's no history. */
int results_read(results_t *r);
/* the same from text (the checks) */
int results_parse(const char *csv, results_t *r);
const level_sum_t *results_find(const results_t *r, const char *key);
/* The best run (lowest threshold, or most removed); 0 when none has a value. */
const run_sum_t *results_best(const level_sum_t *l);
/* A run's value as text: "+4.5 dB", "-6.0 dB", "4.5 dB", "82%", "none" */
void results_text(const level_sum_t *l, const run_sum_t *s, char *out, int n);
/* A level's bands, hardest first (lowest share right), those with BAND_ENOUGH trials; how many. */
int results_hardest(const level_sum_t *l, const band_sum_t **out, int max);

#endif
