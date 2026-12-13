/* Results (results.h). */
#include "results.h"
#include "earlab.h"
#include "fix.h"
#include "history.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FIELDS 10 /* run,time,mode,level,band,gain,q,answer,correct,material */
enum { C_RUN, C_TIME, C_MODE, C_LEVEL, C_BAND, C_GAIN, C_Q, C_ANSWER, C_CORRECT, C_MATERIAL };

/* The text read: a string (the checks) or the file, a character at a time, so a history of any
 * size is read in the same few bytes. */
typedef struct {
    const char *s;
    FILE *f;
    int ahead; /* a character read and put back, or -2 */
} src_t;

static int peek(src_t *r) {
    if (r->ahead == -2) r->ahead = r->f ? getc(r->f) : *r->s ? (unsigned char)*r->s++ : EOF;
    return r->ahead;
}
static int take(src_t *r) {
    int c = peek(r);
    r->ahead = -2;
    return c;
}

/* One CSV record (RFC 4180: quoted fields, doubled quotes, line ends inside quotes) into f[], cut
 * to room bytes each. The fields' count, 0 at the end. */
static int record(src_t *r, char f[FIELDS][256], int room) {
    int n = 0;
    if (peek(r) == EOF) return 0;
    for (;;) {
        int k = 0, c;
        char *out = n < FIELDS ? f[n] : 0;
        if (peek(r) == '"') {
            for (take(r); (c = take(r)) != EOF;) {
                if (c == '"' && peek(r) != '"') break;
                if (c == '"') take(r);
                if (out && k < room - 1) out[k++] = (char)c;
            }
        }
        while ((c = peek(r)) != EOF && c != ',' && c != '\n' && c != '\r') {
            take(r);
            if (out && k < room - 1) out[k++] = (char)c;
        }
        if (out) out[k] = 0;
        ++n;
        if (c == ',') {
            take(r);
            continue;
        }
        while (peek(r) == '\r') take(r);
        if (peek(r) == '\n') take(r);
        return n;
    }
}

static level_sum_t *level_of(results_t *r, const char *mode, const char *level) {
    const drill_t *m = 0;
    const char *key = 0;
    if (!strcmp(mode, "fixit")) key = FIXIT_KEY;
    for (int i = 0; !key && i < MODE_COUNT; ++i)
        if (!strcmp(MODES[i].csv_mode, mode) && !strcmp(MODES[i].csv_level, level)) m = &MODES[i], key = m->key;
    if (!key) return 0; /* a mode this version doesn't know */
    for (int i = 0; i < r->n; ++i)
        if (!strcmp(r->level[i].key, key)) return &r->level[i];
    if (r->n == (int)(sizeof r->level / sizeof *r->level)) return 0;
    level_sum_t *l = &r->level[r->n++];
    memset(l, 0, sizeof *l);
    l->m = m, l->key = key;
    return l;
}

static void band_add(level_sum_t *l, const char *name, int right) {
    int i = 0;
    while (i < l->nbands && strcmp(l->band[i].name, name)) ++i;
    if (i == l->nbands) {
        if (l->nbands == RESULTS_BANDS) return;
        snprintf(l->band[l->nbands++].name, sizeof l->band->name, "%.23s", name);
    }
    l->band[i].n++, l->band[i].right += right;
}

/* The run being read: its level, and its staircase replayed or, for Spot and fix, the shares summed. */
typedef struct {
    level_sum_t *l;
    char run[32];
    stair_t st;
    double removed;
    int trials, right;
} reading_t;

static void run_close(reading_t *g) {
    if (!g->l || !g->trials) return;
    level_sum_t *l = g->l;
    if (l->runs >= RESULTS_RUNS) memmove(l->run, l->run + 1, sizeof *l->run * (RESULTS_RUNS - 1));
    run_sum_t *s = &l->run[l->runs < RESULTS_RUNS ? l->runs : RESULTS_RUNS - 1];
    l->runs++;
    snprintf(s->when, sizeof s->when, "%.19s", g->run);
    s->trials = g->trials, s->right = g->right;
    if (l->m) s->value = stair_threshold(&g->st), s->done = g->st.done;
    else s->value = g->removed / g->trials, s->done = STAIR_GOING;
    g->l = 0, g->trials = 0;
}

static int parse(src_t *src, results_t *r) {
    static char f[FIELDS][256];
    reading_t g = { 0 };
    memset(r, 0, sizeof *r);
    for (int n; (n = record(src, f, sizeof *f));) {
        if (n < FIELDS || !strcmp(f[C_RUN], "run")) continue; /* the head, or a broken line */
        if (!strcmp(f[C_BAND], CATCH_BAND)) continue; /* a no-change trial: the staircase never saw it */
        level_sum_t *l = level_of(r, f[C_MODE], f[C_LEVEL]);
        if (!l) continue;
        if (l != g.l || strcmp(g.run, f[C_RUN])) { /* a new run */
            run_close(&g);
            g.l = l, g.removed = 0;
            snprintf(g.run, sizeof g.run, "%.31s", f[C_RUN]);
            if (l->m) stair_init(&g.st, &l->m->rules);
        }
        int right = atoi(f[C_CORRECT]) == 1;
        g.trials++, g.right += right;
        if (l->m) {
            if (!g.st.done) stair_answer(&g.st, right);
        } else { /* Spot and fix: the share removed, from the hidden change and the error left */
            band_t h = { F_PK, atof(f[C_BAND]), atof(f[C_GAIN]), FIX_Q };
            preset_t p = { 1, { h } };
            const char *left = strstr(f[C_ANSWER], ", ");
            double before = fix_rms(&p), after = left ? atof(left + 2) : before;
            double share = before > 0 ? 1 - after / before : 0;
            g.removed += share > 0 ? share : 0;
        }
        band_add(l, f[C_BAND], right);
    }
    run_close(&g);
    /* the modes' order, Spot and fix last (static: about 100 KB) */
    static results_t sorted;
    memset(&sorted, 0, sizeof sorted);
    for (int i = 0; i <= MODE_COUNT; ++i) {
        const char *key = i < MODE_COUNT ? MODES[i].key : FIXIT_KEY;
        for (int k = 0; k < r->n; ++k)
            if (!strcmp(r->level[k].key, key)) sorted.level[sorted.n++] = r->level[k];
    }
    *r = sorted;
    return r->n > 0;
}

int results_parse(const char *csv, results_t *r) {
    src_t src = { csv, 0, -2 };
    return parse(&src, r);
}

int results_read(results_t *r) {
    char path[PATH_N];
    snprintf(path, sizeof path, "%s/" HISTORY_FILE, app_dir);
    src_t src = { 0, fopen(path, "re"), -2 };
    if (!src.f) {
        memset(r, 0, sizeof *r);
        return 0;
    }
    int ok = parse(&src, r);
    fclose(src.f);
    return ok;
}

const level_sum_t *results_find(const results_t *r, const char *key) {
    for (int i = 0; key && i < r->n; ++i)
        if (!strcmp(r->level[i].key, key)) return &r->level[i];
    return 0;
}

const run_sum_t *results_best(const level_sum_t *l) {
    const run_sum_t *best = 0;
    int n = l->runs < RESULTS_RUNS ? l->runs : RESULTS_RUNS;
    for (int i = 0; i < n; ++i) {
        const run_sum_t *s = &l->run[i];
        if (s->value < 0 || (!l->m && !s->trials)) continue;
        if (!best || (l->m ? s->value <= best->value : s->value >= best->value)) best = s;
    }
    return best;
}

void results_text(const level_sum_t *l, const run_sum_t *s, char *out, int n) {
    if (!l->m) {
        snprintf(out, (size_t)n, "%.0f%%", 100 * s->value);
        return;
    }
    if (s->value < 0) {
        snprintf(out, (size_t)n, "none");
        return;
    }
    double v = round(s->value * 10) / 10;
    const char *sign = l->m->kind == MODE_BAND ? (l->m->sign > 0 ? "+" : "\xe2\x88\x92")
                       : l->m->kind == MODE_PEAKDIP ? "\xc2\xb1"
                                                    : "";
    snprintf(out, (size_t)n, "%s%s%.1f dB", s->done == STAIR_CAP ? "over " : "", sign, v);
}

static int by_share(const void *a, const void *b) {
    const band_sum_t *x = *(band_sum_t *const *)a, *y = *(band_sum_t *const *)b;
    double sx = (double)x->right / x->n, sy = (double)y->right / y->n;
    return sx < sy ? -1 : sx > sy ? 1 : y->n - x->n;
}

int results_hardest(const level_sum_t *l, const band_sum_t **out, int max) {
    int n = 0;
    for (int i = 0; i < l->nbands && n < max; ++i)
        if (l->band[i].n >= BAND_ENOUGH) out[n++] = &l->band[i];
    qsort(out, (size_t)n, sizeof *out, by_share);
    return n;
}
