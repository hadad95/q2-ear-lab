/* Spot and fix ($Q2_URI "fixit", PLAN.md mode 5). B holds a hidden peak or dip, an octave wide, plus the
 * listener's own filter. The wheel moves between Frequency, Gain and Check; Centre on Frequency or
 * Gain edits it, the wheel then setting it (faster turns in bigger steps) until Centre or Return;
 * Play/Pause switches A and B, so the listener makes B sound like A. Check scores what's
 * left (fix.h) and shows the hidden change; Centre gives the next. Every attempt goes in the
 * history. Nothing is exported: the correction undoes a change the app made up. */
#include "bands.h"
#include "earlab.h"
#include "fix.h"
#include "history.h"
#include "modes.h"
#include "run.h"
#include "sound.h"
#include "source.h"
#include "words.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define IDLE_MS (10 * 60000)
#define EXCERPT_TRIES 6
/* a fast turn: this many steps within FAST_MS, each step then FAST_FREQ (a half octave) or
 * FAST_GAIN (2 dB) of the fine ones */
#define FAST_STEPS 4
#define FAST_MS 250
#define FAST_FREQ 3
#define FAST_GAIN 4

enum { F_NOTHING, F_ADJUST, F_SCORED, F_RESULT };
enum { FOCUS_FREQ, FOCUS_GAIN, FOCUS_CHECK };
enum { M_RESUME, M_RESTART, M_NEXT, M_END, MENU };
static const char *const MENU_ROW[MENU] = { "Resume", "Play from the start", "Another clip", "End" };
static const double GAINS[] = { 6, 9, 12 }; /* the hidden change's size, either way */

static struct {
    source_t src;
    vol_t vol;
    int state, playing, b, menu, msel, dirty, focus, editing; /* the box chosen; whether the wheel sets it */
    long long steps[FAST_STEPS];                              /* when the last few steps came */
    int revealed[FIX_HIDE_MAX - FIX_HIDE_MIN + 1], nrev; /* the grid's steps the excerpt reveals */
    band_t hidden;
    int hk, last;           /* the hidden change's step; the one before */
    int k;                  /* the correction: its step and gain */
    double g;
    int stale;              /* the correction changed: B to configure again */
    double before, after;   /* the error, without and with the correction */
    preset_t both;
    ab_cfg_t cfg;
    double head;
    time_t run;
    int tries, fixed;       /* this run's attempts, and those fixed */
    double removed;         /* the sum of their fractions of the error removed */
    int rest;               /* the break reminder is up, the excerpt paused */
    char note[200], song_name[256], unsaved[160];
} fs;

static void draw(void);
static void note(const char *s) {
    snprintf(fs.note, sizeof fs.note, "%s", s);
    draw();
}

/* ---- The excerpt and the trials ---------------------------------------------------------------- */

static int next_excerpt(void) {
    char why[200];
    if (fs.playing) play_stop(), fs.playing = 0;
    for (int tries = 0; tries < EXCERPT_TRIES && !run_quit; ++tries) {
        if (!source_next(&fs.src, &run_quit, note, why, sizeof why)) return note(why), 0;
        fs.nrev = 0;
        for (int k = FIX_HIDE_MIN; k <= FIX_HIDE_MAX; ++k) /* the octave about each step */
            if (band_revealed(fs.src.thirds, fix_hz(k) / sqrt(2), fix_hz(k) * sqrt(2))) fs.revealed[fs.nrev++] = k;
        if (fs.nrev >= 2) {
            snprintf(fs.song_name, sizeof fs.song_name, "%s", fs.src.name);
            return 1;
        }
        LOG("fixit: skipped %s: too little of it is in the bands asked about", fs.src.ex.path);
    }
    if (!run_quit) note("No excerpt has enough in these bands: try other music, or pink noise");
    return 0;
}

/* B again: the hidden change plus the correction, matched in loudness */
static void configure(void) {
    ab_match_t m;
    long long t0 = mono_ms();
    fix_both(&fs.hidden, fs.k, fs.g, &fs.both);
    fs.cfg = ab_config(fs.src.ex.lr, fs.src.loop, &fs.both, &fs.src.flat, fs.head, &m);
    fs.head = m.head_db, fs.stale = 0;
    LOG("fixit: correction %.0f Hz %+.1f dB; gains A %.2f dB, B %.2f dB (%lld ms)", fix_hz(fs.k), fs.g, m.a_db, m.b_db,
        mono_ms() - t0);
    if (fs.playing) play_config(&fs.cfg);
}

static void new_trial(void) {
    int k;
    do k = fs.revealed[rand_next(&fs.src.seed) % (unsigned)fs.nrev];
    while (fs.nrev > 1 && k == fs.last);
    double g = GAINS[rand_next(&fs.src.seed) % 3] * (rand_next(&fs.src.seed) & 1 ? 1 : -1);
    fs.hk = fs.last = k;
    fs.hidden = (band_t){ F_PK, fix_hz(k), g, FIX_Q };
    fs.k = 0, fs.g = 0, fs.focus = FOCUS_FREQ, fs.editing = 1, fs.b = 1; /* on B: the change is what's to hear */
    LOG("fixit: attempt %d: hidden %.0f Hz %+.1f dB", fs.tries + 1, fs.hidden.fc, g);
    configure();
    fs.state = F_ADJUST;
    if (fs.playing) play_side(fs.b);
    else if (play_start(fs.src.ex.lr, fs.src.loop, &fs.cfg)) fs.playing = 1, play_side(fs.b);
    else note(*play_error() ? play_error() : "The output didn't open"), fs.state = F_NOTHING;
    if (fs.playing && break_due()) fs.rest = 1, play_pause(1);
    fs.dirty = 1;
}

static void check(void) {
    char ans[64], band[16];
    preset_t hidden = { 1, { fs.hidden } };
    fs.before = fix_rms(&hidden), fs.after = fix_rms(&fs.both);
    double removed = 1 - fs.after / fs.before;
    int fixed = fs.after <= FIX_FIXED * fs.before;
    fs.tries++, fs.fixed += fixed, fs.removed += removed > 0 ? removed : 0;
    LOG("fixit: hidden %.0f Hz %+.1f dB, correction %.0f Hz %+.1f dB: %.2f dB RMS left of %.2f (%.0f%% removed)",
        fs.hidden.fc, fs.hidden.gain, fix_hz(fs.k), fs.g, fs.after, fs.before, 100 * removed);
    snprintf(band, sizeof band, "%.6g", fs.hidden.fc);
    snprintf(ans, sizeof ans, "%.6g Hz %+.1f dB, %.2f dB left", fix_hz(fs.k), fs.g, fs.after);
    trial_rec_t t = { fs.run, time(0), "fixit", "octave", band, fs.hidden.gain, FIX_Q, ans, fixed, fs.src.ex.path };
    if (!history_add(&t)) snprintf(fs.unsaved, sizeof fs.unsaved, "Not saved in the history: %s", write_error());
    fs.state = F_SCORED, fs.dirty = 1;
}

static void run_start(void) {
    fs.run = time(0), fs.last = 0x7fff, fs.head = 0, fs.tries = fs.fixed = 0, fs.removed = 0;
    new_trial();
}

static void end_run(const char *how) {
    LOG("fixit: %s after %d attempts: %d fixed, %.0f%% removed on average", how, fs.tries, fs.fixed,
        fs.tries ? 100 * fs.removed / fs.tries : 0);
    fs.state = F_RESULT, fs.dirty = 1;
    if (fs.playing) play_stop(), fs.playing = 0; /* silent on the result; a rerun starts it again */
}

/* ---- Drawing ------------------------------------------------------------------------------------ */

static void pill(int x, int y, int w, int on, const char *s) {
    fill(x, y, w, 24, on ? ACCENT : SEL);
    text_at(x + (w - text_w(s, 15)) / 2, y + 4, s, 15, on ? ON_ACCENT : HINT);
}

/* a field: its name small over its value. The chosen one outlined in the accent; the one being
 * edited filled with it, with the scroll box's arrows at its right. Check, chosen, is filled: Centre
 * does it at once. */
static void field(int x, int w, int on, int editing, const char *name, const char *value) {
    int y = 160, h = 44, room = editing ? w - 18 : w, solid = editing || (on && !strcmp(value, "Check"));
    fill(x, y, w, h, solid || on ? ACCENT : BOX);
    if (on && !solid) fill(x + 2, y + 2, w - 4, h - 4, BOX);
    text_at(x + (room - text_w(name, 14)) / 2, y + 3, name, 14, solid ? ON_ACCENT : HINT);
    text_at(x + (room - text_w(value, 17)) / 2, y + 21, value, 17, solid ? ON_ACCENT : TEXT);
    if (editing) spin_arrows(x + w - 13, y + h / 2, 10, ON_ACCENT);
}

static void draw_result(void) {
    char line[320];
    header("Result", FIXIT_TITLE, 1);
    if (!fs.tries) {
        centred(92, "No attempts", 28, TEXT, 320);
    } else {
        snprintf(line, sizeof line, "%.0f%%", 100 * fs.removed / fs.tries);
        centred(86, line, 34, TEXT, 320);
        centred(136, "of the error removed, on average", 15, HINT, 330);
        snprintf(line, sizeof line, "%d attempt%s \xc2\xb7 %d fixed (three quarters or more removed)", fs.tries,
                 fs.tries == 1 ? "" : "s", fs.fixed);
        centred(166, line, 15, DIM, 340);
    }
    snprintf(line, sizeof line, "Played: %s", fs.song_name);
    centred(214, line, 15, DIM, 330);
    footer("Centre: run again \xc2\xb7 Return: leave");
}

static void draw(void) {
    char line[320], f[24], g[24];
    fill(0, 0, VIEW_W, VIEW_H, BG);
    if (fs.state == F_RESULT) {
        draw_result();
    } else if (fs.state == F_NOTHING) {
        header(FIXIT_TITLE, "", 0);
        note_draw(150, fs.note);
        footer("Return: leave");
    } else {
        snprintf(line, sizeof line, "attempt %d \xc2\xb7 make B sound like A", fs.tries + (fs.state == F_ADJUST));
        header(FIXIT_TITLE, line, 0);
        double cf = fix_hz(fs.k), cg = fs.g;
        if (fs.state == F_SCORED) { /* the hidden change grey, what's left of it in the accent */
            preset_t hidden = { 1, { fs.hidden } };
            curve(&hidden, 1, 0, 0, 0);
            curve_over(&fs.both, 0);
        } else {
            preset_t mine = { 1, { { F_PK, cf, cg, FIX_Q } } };
            curve(&mine, 0, &cf, &cg, 1);
        }
        pill(VIEW_W / 2 - 96, 126, 90, !fs.b, "A  Flat");
        pill(VIEW_W / 2 + 6, 126, 90, fs.b, "B  EQ");
        hz_text(cf, f, sizeof f), db_text(cg, g, sizeof g);
        int w = 104, x0 = (VIEW_W - 3 * w - 8) / 2, adj = fs.state == F_ADJUST && !fs.menu;
        field(x0, w, adj && fs.focus == FOCUS_FREQ, adj && fs.editing && fs.focus == FOCUS_FREQ, "Frequency", f);
        field(x0 + w + 4, w, adj && fs.focus == FOCUS_GAIN, adj && fs.editing && fs.focus == FOCUS_GAIN, "Gain", g);
        field(x0 + 2 * (w + 4), w, adj && fs.focus == FOCUS_CHECK, 0, fs.state == F_SCORED ? "Score" : "When it's right",
              fs.state == F_SCORED ? "" : "Check");
        if (fs.state == F_SCORED) {
            double removed = 1 - fs.after / fs.before;
            snprintf(line, sizeof line, removed >= 0 ? "%.0f%%" : "Worse", 100 * removed);
            text_at(x0 + 2 * (w + 4) + (w - text_w(line, 17)) / 2, 181, line, 17, TEXT);
            hz_text(fs.hidden.fc, f, sizeof f), db_text(fs.hidden.gain, g, sizeof g);
            snprintf(line, sizeof line, "It was a %s at %s, %s", fs.hidden.gain > 0 ? "peak" : "dip", f, g);
            centred(214, line, 15, TEXT, 340);
            snprintf(line, sizeof line, "%.1f dB RMS left of %.1f%s", fs.after, fs.before,
                     fs.after <= FIX_FIXED * fs.before ? ": fixed" : "");
            if (*fs.unsaved) snprintf(line, sizeof line, "%s", fs.unsaved);
            if (!fs.menu) centred(238, line, 15, DIM, 330);
        } else if (!fs.menu) {
            snprintf(line, sizeof line, "%s", fs.song_name);
            centred(238, line, 15, DIM, 330);
        }
        if (fs.menu) menu_draw(MENU_ROW, MENU, fs.msel, &fs.vol);
        footer(fs.menu                     ? "Centre: choose \xc2\xb7 Return: resume"
               : fs.state == F_SCORED      ? "Centre: next \xc2\xb7 Play/Pause: A or B"
               : fs.focus == FOCUS_CHECK   ? "Centre: check \xc2\xb7 Wheel: choose"
               : !fs.editing               ? "Centre: change it \xc2\xb7 Wheel: choose"
               : fs.focus == FOCUS_FREQ    ? "Wheel: frequency \xc2\xb7 Centre: done"
                                           : "Wheel: gain \xc2\xb7 Centre: done");
    }
    if (fs.rest) break_draw();
    vol_draw(&fs.vol);
    screen_show();
    fs.dirty = 0;
}

/* ---- Input -------------------------------------------------------------------------------------- */

static void menu_open(int open) {
    fs.menu = open, fs.msel = 0, fs.dirty = 1;
    if (fs.playing) play_pause(open);
}

static void menu_pick(void) {
    switch (fs.msel) {
    case M_RESUME: menu_open(0); break;
    case M_RESTART: play_restart(), menu_open(0); break;
    case M_NEXT:
        menu_open(0);
        if (next_excerpt()) {
            if (fs.state == F_ADJUST) { /* the same hidden change, on the new excerpt */
                configure();
                if (play_start(fs.src.ex.lr, fs.src.loop, &fs.cfg)) fs.playing = 1, play_side(fs.b);
            } else
                new_trial();
        } else
            fs.state = F_NOTHING;
        break;
    case M_END: menu_open(0), end_run("ended"); break;
    }
}

static void centre(void) {
    if (fs.menu) return menu_pick();
    if (fs.state == F_ADJUST) {
        if (fs.focus == FOCUS_CHECK) check();
        else fs.editing = !fs.editing, memset(fs.steps, 0, sizeof fs.steps), fs.dirty = 1;
    } else if (fs.state == F_SCORED) {
        new_trial();
    } else if (fs.state == F_RESULT && fs.src.ex.lr) {
        run_start();
    }
}

/* Whether the wheel is turning fast: FAST_STEPS steps, this one's n among them, within FAST_MS. */
static int fast(int n, long long now) {
    for (int i = 0; i < abs(n) && i < FAST_STEPS; ++i) {
        memmove(fs.steps, fs.steps + 1, sizeof fs.steps - sizeof *fs.steps);
        fs.steps[FAST_STEPS - 1] = now;
    }
    return fs.steps[0] && now - fs.steps[0] <= FAST_MS;
}

static void wheel(int n) {
    if (fs.menu) {
        int s = fs.msel + n;
        fs.msel = s < 0 ? 0 : s >= MENU ? MENU - 1 : s, fs.dirty = 1;
    } else if (fs.state == F_ADJUST && !fs.editing) {
        int f = fs.focus + n;
        fs.focus = f < FOCUS_FREQ ? FOCUS_FREQ : f > FOCUS_CHECK ? FOCUS_CHECK : f, fs.dirty = 1;
    } else if (fs.state == F_ADJUST) {
        int big = fast(n, mono_ms());
        if (fs.focus == FOCUS_FREQ) {
            int k = fs.k + n * (big ? FAST_FREQ : 1);
            k = k < FIX_K_MIN ? FIX_K_MIN : k > FIX_K_MAX ? FIX_K_MAX : k;
            if (k != fs.k) fs.k = k, fs.stale = 1;
        } else {
            double g = fs.g + n * (big ? FAST_GAIN : 1) * FIX_GAIN_STEP;
            g = g < -FIX_GAIN_MAX ? -FIX_GAIN_MAX : g > FIX_GAIN_MAX ? FIX_GAIN_MAX : g;
            if (g != fs.g) fs.g = g, fs.stale = 1;
        }
        fs.dirty = 1;
    }
}

static void input(const event_t *e) {
    if (vol_event(&fs.vol, e)) {
        fs.dirty = 1;
    } else if (fs.rest) { /* the break reminder: Centre goes on, Return leaves */
        if (e->kind == 'k' && e->act == 'u' && e->a == KEY_CENTRE) fs.rest = 0, play_pause(0), fs.dirty = 1;
        if (e->kind == 'k' && e->act == 'u' && e->a == KEY_RETURN) run_quit = 1;
    } else if (e->kind == 'w') {
        int n = wheel_steps(e->a);
        if (n) wheel(n);
    } else if (e->kind == 'k' && e->act == 'u') {
        switch (e->a) {
        case KEY_PLAY:
            if (fs.playing && !fs.menu && (fs.state == F_ADJUST || fs.state == F_SCORED))
                fs.b = !fs.b, play_side(fs.b), fs.dirty = 1;
            break;
        case KEY_CENTRE: centre(); break;
        case KEY_RETURN:
            if (fs.state == F_ADJUST && fs.editing && !fs.menu) fs.editing = 0, fs.dirty = 1; /* done editing */
            else if (fs.state == F_ADJUST || fs.state == F_SCORED) menu_open(!fs.menu);
            else run_quit = 1;
            break;
        case KEY_PREV: vol_step(&fs.vol, -1), fs.dirty = 1; break;
        case KEY_NEXT: vol_step(&fs.vol, 1), fs.dirty = 1; break;
        }
    }
}

/* ---- The run ------------------------------------------------------------------------------------ */

int fixit_main(int argc, char **argv) {
    int sound;
    memset(&fs, 0, sizeof fs);
    fs.vol.level = -1;
    source_init(&fs.src); /* before the sound is taken */
    if (!run_begin("fixit", argc, argv, &sound)) return 1;
    if (!sound) note("Q2 Pod kept the sound: update Q2 Pod");
    else if (help_first("fixit") && next_excerpt()) run_start(), vol_init(&fs.vol);
    for (event_t e; screen_wait(0, &e);)
        if (e.kind == 'v') input(&e);
    fs.dirty = 1;
    long long last = mono_ms();
    while (!run_quit) {
        event_t e;
        int boxed = vol_boxed(&fs.vol);
        if (fs.dirty || boxed) draw();
        if (screen_wait(boxed ? 100 : 1000, &e)) {
            input(&e), last = mono_ms();
            /* every event already waiting before B is configured again: a fast wheel's ticks
             * make one change, not one each (configuring takes a tenth of a second or more) */
            while (screen_wait(0, &e)) input(&e);
            if (fs.stale && fs.state == F_ADJUST) draw(), configure();
        }
        if (fs.playing) out_watch("fixit");
        if (fs.playing && !fs.menu && !fs.rest) break_tick();
        if (fs.playing && *play_error()) fs.playing = 0, play_stop(), fs.state = F_NOTHING, note(play_error());
        if (mono_ms() - last > IDLE_MS) LOG("fixit: idle, leaving"), run_quit = 1;
    }
    if (fs.state == F_ADJUST || fs.state == F_SCORED) end_run("left");
    if (fs.playing) play_stop();
    source_free(&fs.src);
    run_end("fixit");
    return 0;
}
