/* The training modes and their levels (PLAN.md, Modes), as one table: what the page lists and what
 * a run asks. A run fixes the choices, the Q and the bands; its staircase moves the gain. */
#ifndef MODES_H
#define MODES_H
#include "stair.h"

#define MODE_BANDS_MAX 10
enum { MODE_PEAKDIP, MODE_BAND, MODE_WORD };

typedef struct {
    const char *key;      /* the screen row's context, and the run's name in the log */
    const char *title;    /* "Peak or dip?", "Which band: peaks", "Name the change" */
    const char *level;    /* "octave bands": the page's row and the result's line */
    const char *csv_mode, *csv_level; /* history.csv's mode and level */
    int kind;             /* MODE_ */
    int sign;             /* +1: peaks only; -1: dips only; 0: a peak or a dip at random, or a word's own */
    int n;                /* the bands a change can be in, or the words */
    double fc[MODE_BANDS_MAX];
    const char *label[MODE_BANDS_MAX];
    double q, octaves;    /* each change's Q, and its band's width for the band-energy check */
    stair_rules_t rules;
    int word[MODE_BANDS_MAX]; /* MODE_WORD: the words (words.h), fc, label, q and octaves unused */
} drill_t;

/* mode 5's name: it has no staircase, so no place in MODES */
#define FIXIT_TITLE "Spot and fix the EQ change"

extern const drill_t MODES[];
extern const int MODE_COUNT;
const drill_t *mode_find(const char *key); /* 0 when there's none */
/* The answer's choices: the bands' labels, the words, or Peak and Dip; how many. */
int mode_choices(const drill_t *m, const char **label);

/* No-change trials (PLAN.md, phase 7): now and then B is A, to catch guessing. "No change" is an
 * answer on every trial; on a real one it counts as wrong. A no-change trial doesn't move the
 * staircase, and goes in the history with the band CATCH_BAND and gain 0. */
#define CATCH_EVERY 8 /* about one trial in this many */
#define CATCH_BAND "none"
#define CATCH_LABEL "No change"
/* 1 when the next trial is a no-change one: never the first (done: trials so far), never two in
 * a row (last: the last one was). */
int catch_next(unsigned *seed, int done, int last);
/* The wheel's choice after n steps from sel, among nchoice answers and No change (the last stop):
 * Find the peak's and the dip's box wraps round, the others' buttons stop at the ends. */
int choice_step(const drill_t *m, int sel, int n, int nchoice);

#endif
