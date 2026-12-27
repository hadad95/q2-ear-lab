/* The A/B check ($Q2_URI "listen", PLAN.md phase 1) and Hear a graph (the same, $Q2_CONTEXT
 * "graph": PLAN.md mode 6, practice with no score): an excerpt of the material chosen on the page,
 * looped, played flat (A) or through a curve (B), matched in loudness; Play/Pause switches at the
 * same place, the wheel picks the curve, < and > set the volume, Return opens the menu. The A/B
 * check's first curve is no change at all, so a click at the switch would be heard alone. */
#include "earlab.h"
#include "run.h"
#include "sound.h"
#include "source.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define IDLE_MS (10 * 60000) /* untouched this long, the run leaves (it has the sound, so Q2 Pod's
                              * own two-minute close doesn't apply) */

typedef struct {
    const char *name;
    preset_t p;
} shape_t;

static const shape_t CHECKS[] = {
    { "No change (B = A)", { .n = 0 } },
    { "Peak +6 dB at 1 kHz", { 1, { { F_PK, 1000, 6, 1.41 } } } },
    { "Dip \xe2\x88\x92" "6 dB at 1 kHz", { 1, { { F_PK, 1000, -6, 1.41 } } } },
    { "Peak +12 dB at 125 Hz", { 1, { { F_PK, 125, 12, 1.41 } } } },
    { "Peak +12 dB at 8 kHz", { 1, { { F_PK, 8000, 12, 1.41 } } } },
    { "Bass shelf +6 dB", { 1, { { F_LSC, 200, 6, 0.7 } } } },
    { "Treble shelf \xe2\x88\x92" "6 dB", { 1, { { F_HSC, 4000, -6, 0.7 } } } },
};
/* Hear a graph's shapes: the plan's five, each a starting value to be checked by ear */
static const shape_t SHAPES[] = {
    { "V-shape",
      { 3, { { F_LSC, 100, 6, 0.7 }, { F_PK, 1000, -3, 0.7 }, { F_HSC, 8000, 6, 0.7 } } } },
    { "U-shape", { 2, { { F_LSC, 250, 4, 0.5 }, { F_HSC, 3000, 4, 0.5 } } } },
    { "Bass shelf, +6 dB", { 1, { { F_LSC, 105, 6, 0.7 } } } },
    { "Peak at 8 kHz, +6 dB", { 1, { { F_PK, 8000, 6, 2 } } } },
    { "Downward tilt, \xe2\x88\x92" "6 dB", { 2, { { F_HSC, 1000, -3, 0.5 }, { F_LSC, 1000, 3, 0.5 } } } },
};
#define CHECKS_N ((int)(sizeof CHECKS / sizeof *CHECKS))
#define SHAPES_N ((int)(sizeof SHAPES / sizeof *SHAPES))
static const shape_t *TEST = CHECKS;
static int TESTS = CHECKS_N;
static const char *title = "A/B check", *who = "listen";
/* the footer: what the wheel picks, by name */
static const char *wheel = "Wheel: EQ \xc2\xb7 Play/Pause: A or B \xc2\xb7 Return: menu";

enum { M_RESUME, M_RESTART, M_NEXT, M_END, MENU };
static const char *const MENU_ROW[MENU] = { "Resume", "Play from the start", "Another clip", "End" };

static struct {
    source_t src;
    vol_t vol;
    int playing, b, test, menu, sel, dirty;
    ab_cfg_t cfg;
    ab_match_t match;
    double head; /* the run's turn-down so far: only grows, so A's level stays put */
    int rest;    /* the break reminder is up, the excerpt paused */
    char note[160];
} ls;

/* ---- Drawing ------------------------------------------------------------------------------------ */

/* the side playing, as training shows it */
static void pill(int x, int on, const char *s) {
    int w = 90, h = 24, y = 126;
    fill(x, y, w, h, on ? ACCENT : SEL);
    text_at(x + (w - text_w(s, 15)) / 2, y + 4, s, 15, on ? ON_ACCENT : HINT);
}

/* The curve as a scroll box from y, as Find the peak's band: the wheel's, so always chosen, with the
 * up and down arrows; the wheel wraps round from the last curve to the first. As wide as the
 * longest name needs, so it keeps its width as the wheel turns, and no narrower than Find the
 * peak's. The y under it. */
static int curve_box(int y) {
    int px = 20, widest = 0;
    for (int i = 0; i < TESTS; ++i)
        if (text_w(TEST[i].name, px) > widest) widest = text_w(TEST[i].name, px);
    int bw = widest + 36 + 32, bh = 44;
    bw = bw < 180 ? 180 : bw > VIEW_W - 40 ? VIEW_W - 40 : bw;
    int bx = (VIEW_W - bw) / 2, room = bw - 36;
    char fit[96];
    fill(bx, y, bw, bh, ACCENT);
    text_fit(TEST[ls.test].name, px, room - 8, fit, sizeof fit);
    text_at(bx + (room - text_w(fit, px)) / 2, y + (bh - px) / 2 - 1, fit, px, ON_ACCENT);
    spin_arrows(bx + bw - 18, y + bh / 2, 14, ON_ACCENT);
    return y + bh;
}

static void draw(void) {
    char line[200], a[24], b[24];
    fill(0, 0, VIEW_W, VIEW_H, BG);
    header(title, ls.playing || ls.menu ? ls.src.name : "", 0);
    if (ls.menu && !ls.playing) {
        lost_draw(ls.note, MENU_ROW, MENU, ls.sel, &ls.vol);
    } else if (!ls.playing) {
        note_draw(150, ls.note);
        footer("Return: leave");
    } else {
        curve(&TEST[ls.test].p, AB_RATE, !ls.b, 0, 0, 0);
        pill(VIEW_W / 2 - 96, !ls.b, "A  Flat");
        pill(VIEW_W / 2 + 6, ls.b, "B  EQ");
        int below = curve_box(168);
        db_text(round(ls.match.a_db * 10) / 10, a, sizeof a), db_text(round(ls.match.b_db * 10) / 10, b, sizeof b);
        snprintf(line, sizeof line, "Matched in loudness: A %s, B %s", a, b);
        centred(below + 12, line, 15, DIM, 320);
        if (ls.menu) menu_draw(MENU_ROW, MENU, ls.sel, &ls.vol);
        footer(ls.menu ? "Centre: choose \xc2\xb7 Return: resume" : wheel);
    }
    if (ls.rest) break_draw();
    vol_draw(&ls.vol);
    screen_show();
    ls.dirty = 0;
}

/* s shown now, while loading; and again once the run's state changes, so a note given just
 * before the state moves to nothing isn't drawn over by the screen it replaces */
static void note(const char *s) {
    snprintf(ls.note, sizeof ls.note, "%s", s);
    draw();
    ls.dirty = 1;
}

/* ---- Playing ------------------------------------------------------------------------------------ */

static void set_test(int t) {
    long long t0 = mono_ms();
    ls.test = (t % TESTS + TESTS) % TESTS;
    ls.cfg = ab_config(ls.src.ex.lr, ls.src.loop, &TEST[ls.test].p, &ls.src.flat, ls.head, &ls.match);
    ls.head = ls.match.head_db;
    LOG("%s: %s: A %.1f LUFS, B %.1f LUFS; gains A %.2f dB, B %.2f dB (%lld ms)",
        who, TEST[ls.test].name, ls.match.a_lufs, ls.match.b_lufs, ls.match.a_db, ls.match.b_db, mono_ms() - t0);
    if (ls.playing) play_config(&ls.cfg);
    ls.dirty = 1;
}

/* Another excerpt, playing on A; 0 when there's none to play. */
static int start_excerpt(void) {
    char why[160];
    if (ls.playing) play_stop(), ls.playing = 0;
    if (!source_next(&ls.src, &run_quit, note, why, sizeof why)) {
        note(why);
        return 0;
    }
    ls.b = 0;
    set_test(ls.test);
    if (!play_start(ls.src.ex.lr, ls.src.loop, &ls.cfg)) {
        snprintf(why, sizeof why, "%s", *play_error() ? play_error() : "Can't play: the output didn't open");
        note(why);
        return 0;
    }
    ls.playing = 1;
    return 1;
}

/* ---- Input -------------------------------------------------------------------------------------- */

/* The output failed, and again when Pod was asked for it: the run waits in its menu, to go on from there */
static void sound_lost(const char *why) {
    snprintf(ls.note, sizeof ls.note, "%s", why);
    LOG("listen: %s", ls.note);
    if (ls.playing) play_stop();
    ls.playing = ls.rest = 0, ls.menu = 1, ls.sel = M_RESUME, ls.dirty = 1;
}

static void menu_open(int open) {
    if (!open && !ls.playing && !(ls.playing = play_again(ls.src.ex.lr, ls.src.loop, &ls.cfg, ls.b, &ls.vol, ls.note, sizeof ls.note))) {
        ls.dirty = 1;
        return;
    }
    ls.menu = open, ls.sel = 0, ls.dirty = 1;
    if (ls.playing) play_pause(open);
}

static void menu_pick(void) {
    switch (ls.sel) {
    case M_RESUME: menu_open(0); break;
    case M_RESTART: play_restart(), menu_open(0); break;
    case M_NEXT:
        ls.menu = 0, ls.dirty = 1;
        if (!start_excerpt() && ls.src.ex.lr) sound_lost(*play_error() ? play_error() : "The output didn't open");
        break;
    case M_END: run_quit = 1; break;
    }
}

static void input(const event_t *e) {
    if (vol_event(&ls.vol, e)) {
        ls.dirty = 1;
    } else if (ls.rest) { /* the break reminder: Centre goes on, Return leaves */
        if (e->kind == 'k' && e->act == 'u' && e->a == KEY_CENTRE) ls.rest = 0, play_pause(0), ls.dirty = 1;
        if (e->kind == 'k' && e->act == 'u' && e->a == KEY_RETURN) run_quit = 1;
    } else if (e->kind == 'w') {
        int n = wheel_steps(e->a);
        if (!n) return;
        if (ls.menu) {
            int s = ls.sel + n;
            ls.sel = s < 0 ? 0 : s >= MENU ? MENU - 1 : s, ls.dirty = 1;
        } else if (ls.playing)
            set_test(ls.test + n);
    } else if (e->kind == 'k' && e->act == 'u') { /* on the release, as Q2 Pod asks */
        switch (e->a) {
        case KEY_PLAY:
            if (ls.playing && !ls.menu) ls.b = !ls.b, play_side(ls.b), ls.dirty = 1;
            break;
        case KEY_CENTRE:
            if (ls.menu) menu_pick();
            break;
        case KEY_RETURN:
            if (!ls.playing && !ls.menu) run_quit = 1;
            else menu_open(!ls.menu);
            break;
        case KEY_PREV: vol_step(&ls.vol, -1), ls.dirty = 1; break;
        case KEY_NEXT: vol_step(&ls.vol, 1), ls.dirty = 1; break;
        }
    }
}

/* ---- The run ------------------------------------------------------------------------------------ */

int listen_main(int argc, char **argv) {
    int sound;
    memset(&ls, 0, sizeof ls);
    ls.vol.level = -1;
    const char *ctx = getenv("Q2_CONTEXT");
    if (ctx && !strcmp(ctx, "graph")) TEST = SHAPES, TESTS = SHAPES_N, title = "Hear a graph", who = "graph",
        wheel = "Wheel: curve \xc2\xb7 Play/Pause: A or B \xc2\xb7 Return: menu";
    source_init(&ls.src); /* before the sound is taken */
    if (!run_begin(who, argc, argv, &sound)) return 1;
    if (!sound) note("Q2 Pod kept the sound: update Q2 Pod");
    else if (help_first(who) && start_excerpt()) vol_init(&ls.vol);
    run_drain(&ls.vol);
    ls.dirty = 1;
    long long last = mono_ms();
    while (!run_quit) {
        event_t e;
        int boxed = vol_boxed(&ls.vol);
        if (ls.dirty || boxed) draw();
        if (screen_wait(boxed ? 100 : 1000, &e)) input(&e), last = mono_ms();
        if (ls.playing && out_watch(who)) ls.dirty = 1;
        if (ls.playing && !ls.menu && !ls.rest) { /* no trials here: the reminder comes when it's due */
            break_tick();
            if (break_due()) ls.rest = 1, play_pause(1), ls.dirty = 1;
        }
        if (ls.playing && *play_error()) sound_lost(play_error());
        if (mono_ms() - last > IDLE_MS) LOG("%s: idle, leaving", who), run_quit = 1;
    }
    if (ls.playing) play_stop();
    source_free(&ls.src);
    run_end(who);
    return 0;
}
