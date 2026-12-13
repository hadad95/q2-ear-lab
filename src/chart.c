/* Progress ($Q2_URI "chart", $Q2_CONTEXT a level's key, or "fixit"): a level's runs from the
 * history, oldest on the left, as a line: the threshold in dB (lower is better: the axis runs
 * from the mode's easiest gain at the top to its hardest at the bottom), or, for Spot and fix, the share of
 * the error removed (higher is better). A silent screen: the music plays on. Return leaves. */
#include "earlab.h"
#include "results.h"
#include "run.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RUNS_SHOWN 30
#define X0 52
#define X1 (VIEW_W - 24)
#define Y0 70
#define Y1 250

static results_t res;

static int y_of(double v, double lo, double hi) { /* lo at the bottom */
    if (v < lo) v = lo;
    if (v > hi) v = hi;
    return Y1 - (int)lround((v - lo) / (hi - lo) * (Y1 - Y0));
}

static void line(int x0, int y0, int x1, int y1, pix c) { /* two pixels thick */
    int n = abs(x1 - x0) > abs(y1 - y0) ? abs(x1 - x0) : abs(y1 - y0);
    for (int i = 0; i <= n; ++i) {
        int x = x0 + (n ? (x1 - x0) * i / n : 0), y = y0 + (n ? (y1 - y0) * i / n : 0);
        fill(x, y, 2, 2, c);
    }
}

static void draw(const level_sum_t *l) {
    char t[64], v[32];
    fill(0, 0, VIEW_W, VIEW_H, BG);
    if (!l) {
        header("Progress", "", 0);
        centred(150, "No runs to show yet", 15, HINT, 320);
        footer("Return: leave");
        screen_show();
        return;
    }
    snprintf(t, sizeof t, "%s", l->m ? l->m->level : "How much you fixed");
    header(l->m ? l->m->title : FIXIT_TITLE, t, 0);
    /* the axis: a drill's gains from its floor (better, at the bottom) to its cap; Spot and fix 0-100% */
    double lo = l->m ? l->m->rules.floor : 0, hi = l->m ? l->m->rules.cap : 1, step = l->m ? 3 : 0.25;
    for (double g = lo; g <= hi + 1e-9; g += step) {
        int y = y_of(g, lo, hi);
        fill(X0, y, X1 - X0, 1, g == lo ? AXIS : GRID);
        if (l->m) snprintf(v, sizeof v, "%.0f", g);
        else snprintf(v, sizeof v, "%.0f%%", 100 * g);
        text_at(X0 - 6 - text_w(v, 14), y - 8, v, 14, DIM);
    }
    text_at(X0, Y0 - 20, l->m ? "dB: lower is better" : "higher is better", 14, DIM);
    int n = l->runs < RESULTS_RUNS ? l->runs : RESULTS_RUNS, from = n > RUNS_SHOWN ? n - RUNS_SHOWN : 0, shown = n - from;
    int px = -1, py = -1;
    for (int i = from; i < n; ++i) {
        const run_sum_t *s = &l->run[i];
        int x = shown > 1 ? X0 + 6 + (X1 - X0 - 12) * (i - from) / (shown - 1) : (X0 + X1) / 2;
        if (s->value < 0) { /* no threshold: a mark on the axis's easy end */
            fill(x - 1, Y0 - 2, 3, 3, DIM);
            continue;
        }
        int y = y_of(s->value, lo, hi);
        if (px >= 0) line(px, py, x, y, ACCENT);
        fill(x - 3, y - 3, 7, 7, s->done == STAIR_CONVERGED || !l->m ? TEXT : HINT);
        px = x, py = y;
    }
    const run_sum_t *b = results_best(l), *last = &l->run[n - 1];
    char best[32], now[32];
    results_text(l, last, now, sizeof now);
    if (b) results_text(l, b, best, sizeof best);
    snprintf(t, sizeof t, "%d run%s \xc2\xb7 last %s%s%s", l->runs, l->runs == 1 ? "" : "s", now, b ? " \xc2\xb7 best " : "",
             b ? best : "");
    centred(Y1 + 12, t, 15, HINT, 340);
    footer("Return: leave");
    screen_show();
}

int chart_main(int argc, char **argv) {
    const char *key = getenv("Q2_CONTEXT");
    if (!run_begin("chart", argc, argv, 0)) return 1;
    results_read(&res);
    const level_sum_t *l = results_find(&res, key);
    LOG("chart: %s: %d runs", key ? key : "", l ? l->runs : 0);
    draw(l);
    long long last = mono_ms();
    while (!run_quit) {
        event_t e;
        if (screen_wait(1000, &e)) {
            last = mono_ms();
            if (e.kind == 'k' && e.act == 'u' && (e.a == KEY_RETURN || e.a == KEY_CENTRE)) run_quit = 1;
        }
        if (mono_ms() - last > 2 * 60000) run_quit = 1; /* Q2 Pod's own close, as a page's */
    }
    run_end("chart");
    return 0;
}
