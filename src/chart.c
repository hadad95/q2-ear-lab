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

#define RUNS_SHOWN 30
#define PLOT_X (EDGE + 42)
#define PLOT_W (WIDE - 58)
#define PLOT_Y 66
#define PLOT_H 112
#define PANEL_H 156

static results_t res;

static void fact(int x, const char *name, const char *value) {
    text_mid(x, 206, MIDDLE, name, 14, TEXT);
    text_mid(x, 227, MIDDLE, value, 16 | BOLD, TEXT);
}

static void draw(const level_sum_t *l) {
    char text[64];
    fill(0, 0, VIEW_W, VIEW_H, BG);
    if (!l) {
        fail_page("Progress", "No runs to show yet", "Finish a run to see it here", "Leave");
        screen_show();
        return;
    }
    page_title(l->m ? l->m->title : FIXIT_TITLE, 0);
    card(EDGE, CARDS_TOP, WIDE, PANEL_H, 14, 0);
    text_mid(TEXT_X, 49, LEFT, l->m ? l->m->level : "How much you fixed", 14, TEXT);
    text_mid(VIEW_W - TEXT_X, 49, RIGHT, l->m ? "Lower is better" : "Higher is better", 14, TEXT);
    /* a drill's gains from its floor (better, at the bottom) to its cap; Spot and fix 0-100% */
    double lo = l->m ? l->m->rules.floor : 0, hi = l->m ? l->m->rules.cap : 1, step = l->m ? 3 : 0.25;
    for (double grid = step * ceil(lo / step); grid <= hi + 1e-9; grid += step) {
        int y = PLOT_Y + PLOT_H - (int)lround((grid - lo) / (hi - lo) * PLOT_H);
        line_over(PLOT_X, y, PLOT_W, 1, CARD_LINE);
        if (l->m) snprintf(text, sizeof text, "%.0f dB", grid);
        else snprintf(text, sizeof text, "%.0f%%", 100 * grid);
        text_mid(PLOT_X - 6, y, RIGHT, text, 13, TEXT);
    }
    int n = l->runs < RESULTS_RUNS ? l->runs : RESULTS_RUNS, from = n > RUNS_SHOWN ? n - RUNS_SHOWN : 0, shown = n - from;
    float path[PLOT_W + 1], dot_x[RUNS_SHOWN], dot_y[RUNS_SHOWN];
    int dots = 0;
    for (int i = from; i < n; ++i) { /* a run ended too early for a score has its place, and no dot */
        double value = l->run[i].value;
        if (value < 0) continue;
        dot_x[dots] = shown > 1 ? (float)((PLOT_W - 12) * (i - from) / (shown - 1) + 6) : PLOT_W / 2;
        dot_y[dots++] = (float)(PLOT_Y + PLOT_H - (fmin(fmax(value, lo), hi) - lo) / (hi - lo) * PLOT_H);
    }
    if (dots > 1) {
        int first = (int)dot_x[0], last = (int)dot_x[dots - 1];
        for (int x = first, k = 0; x <= last; ++x) {
            while (k < dots - 2 && (float)x > dot_x[k + 1]) ++k;
            path[x] = dot_y[k] + (dot_y[k + 1] - dot_y[k]) * ((float)x - dot_x[k]) / (dot_x[k + 1] - dot_x[k]);
        }
        trace(PLOT_X + first, path + first, last - first + 1, 1.25f, CARD_ACCENT, 255);
    }
    for (int i = 0; i < dots; ++i) knob_at((float)PLOT_X + dot_x[i] + 0.5f, dot_y[i] + 0.5f, 3.5f);
    const run_sum_t *best = results_best(l);
    snprintf(text, sizeof text, "%d", l->runs);
    fact(VIEW_W / 6 + 8, "Runs", text);
    results_text(l, &l->run[n - 1], text, sizeof text);
    fact(VIEW_W / 2, "Last", text);
    if (best) results_text(l, best, text, sizeof text);
    fact(VIEW_W * 5 / 6 - 8, "Best", best ? text : "none");
    option_card(248, 44, 1, "Leave", 0);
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
