/* The staircase (stair.h). */
#include "stair.h"
#include <string.h>

void stair_init(stair_t *s, const stair_rules_t *r) {
    memset(s, 0, sizeof *s);
    s->r = *r, s->level = r->start;
}

void stair_answer(stair_t *s, int right) {
    if (s->done) return;
    ++s->trials, s->right += right;
    if (s->reversals >= STAIR_REV_BIG) ++s->trials_late, s->right_late += right;
    int move = 0;
    if (!right) s->right_run = 0, move = 1;
    else if (++s->right_run == 2) s->right_run = 0, move = -1;
    if (move) {
        if (s->dir && move != s->dir) s->rev[s->reversals++] = s->level;
        s->dir = move;
        double step = s->reversals < STAIR_REV_BIG ? s->r.big : s->r.small, to = s->level + move * step;
        if (to < s->r.floor) to = s->r.floor;
        if (to > s->r.cap) to = s->r.cap;
        /* a move that can't go anywhere: right at the floor, or wrong at the cap */
        s->stuck = to == s->level ? s->stuck + move : 0;
        s->level = to;
    }
    if (s->reversals >= STAIR_REV_END) s->done = STAIR_CONVERGED;
    else if (s->stuck <= -STAIR_STUCK) s->done = STAIR_FLOOR;
    else if (s->stuck >= STAIR_STUCK) s->done = STAIR_CAP;
    else if (s->trials >= STAIR_TRIALS_MAX) s->done = STAIR_LONG;
}

double stair_threshold(const stair_t *s) {
    /* stopped at an end: the threshold is there or past it, whatever the way there turned at */
    if (s->done == STAIR_FLOOR) return s->r.floor;
    if (s->done == STAIR_CAP) return s->r.cap;
    if (s->reversals < 2) return -1;
    int n = s->reversals < STAIR_REV_MEAN ? s->reversals : STAIR_REV_MEAN;
    double sum = 0;
    for (int i = s->reversals - n; i < s->reversals; ++i) sum += s->rev[i];
    return sum / n;
}
