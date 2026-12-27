/* Levitt's transformed up-down staircase (PLAN.md, research basis 6): two right answers in a row
 * make the next trial harder, one wrong makes it easier, so the level converges on the point
 * where the listener is right 70.7% of the time. Here the level is the change's gain, in dB of
 * magnitude: larger is easier. Bigger steps until the first two reversals, smaller after; a run
 * ends at eight reversals, and its threshold is the mean of the last six. */
#ifndef STAIR_H
#define STAIR_H

#define STAIR_REV_END 8   /* reversals that end a run */
#define STAIR_REV_MEAN 6  /* the last this many make the threshold */
#define STAIR_REV_BIG 2   /* reversals taken at the big step */
#define STAIR_TRIALS_MAX 80
#define STAIR_STUCK 3     /* moves blocked at the floor (or the cap) in a row that end a run */
#define STAIR_TARGET 70.7 /* percent: where 2-down/1-up converges */

typedef struct {
    double start, floor, cap; /* dB: where it starts, the hardest, the easiest */
    double big, small;        /* steps, dB */
} stair_rules_t;

enum { STAIR_GOING, STAIR_CONVERGED, STAIR_FLOOR, STAIR_CAP, STAIR_LONG };

typedef struct {
    stair_rules_t r;
    double level;            /* the next trial's gain */
    int right_run;           /* right answers in a row at this level (0 or 1) */
    int dir;                 /* the last move: -1 harder, +1 easier, 0 none yet */
    int reversals;
    double rev[STAIR_TRIALS_MAX]; /* the level at each reversal */
    int trials, right;
    int trials_late, right_late; /* after the big steps: the part that tracks the threshold */
    int stuck;               /* moves blocked at the floor (-) or the cap (+) in a row */
    int done;                /* STAIR_ */
} stair_t;

void stair_init(stair_t *s, const stair_rules_t *r);
/* The answer to the trial at s->level: moves the level, and may end the run (s->done). */
void stair_answer(stair_t *s, int right);
/* The threshold, dB: the mean of the last STAIR_REV_MEAN reversals (all of them when fewer, at
 * least 2); -1 when there aren't 2. A run that ended at the floor or the cap: that. */
double stair_threshold(const stair_t *s);

#endif
