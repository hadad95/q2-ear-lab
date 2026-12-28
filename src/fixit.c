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

enum { F_NOTHING, F_ADJUST, F_SCORED, F_RESULT };
enum { M_RESUME, M_RESTART, M_NEXT, M_END, MENU };
static const char *const MENU_ROW[MENU] = { "Resume", "Play from the start", "Another clip", "End" };
static const double GAINS[] = { 6, 9, 12 }; /* the hidden change's size, either way */

static struct {
    source_t src;
    vol_t vol;
    int state, playing, b, menu, msel, dirty;
    fix_ctl_t ctl; /* the boxes, and the correction they set */
    int revealed[FIX_HIDE_MAX - FIX_HIDE_MIN + 1], nrev; /* the grid's steps the excerpt reveals */
    band_t hidden;
    int hk, last;           /* the hidden change's step; the one before */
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

static void note(const char *what) { load_page(FIXIT_TITLE, what); }

/* why there is nothing to play, for draw */
static void nothing(const char *why) {
    snprintf(fs.note, sizeof fs.note, "%s", why);
    fs.state = F_NOTHING, fs.dirty = 1;
}

/* The output failed, and again when Pod was asked for it: the run waits in its menu, to go on from there */
static void sound_lost(const char *why) {
    snprintf(fs.note, sizeof fs.note, "%s", why);
    LOG("fixit: %s", fs.note);
    if (fs.playing) play_stop();
    fs.playing = fs.rest = 0, fs.menu = 1, fs.msel = M_RESUME, fs.dirty = 1;
}

/* ---- The excerpt and the trials ---------------------------------------------------------------- */

static int next_excerpt(void) {
    char why[200];
    if (fs.playing) play_stop(), fs.playing = 0;
    for (int tries = 0; tries < EXCERPT_TRIES && !run_quit; ++tries) {
        if (!source_next(&fs.src, &run_quit, note, why, sizeof why)) return nothing(why), 0;
        fs.nrev = 0;
        for (int k = FIX_HIDE_MIN; k <= FIX_HIDE_MAX; ++k) /* the octave about each step */
            if (band_revealed(fs.src.thirds, fix_hz(k) / sqrt(2), fix_hz(k) * sqrt(2))) fs.revealed[fs.nrev++] = k;
        if (fs.nrev >= 2) {
            snprintf(fs.song_name, sizeof fs.song_name, "%s", fs.src.name);
            return 1;
        }
        LOG("fixit: skipped %s: too little of it is in the bands asked about", fs.src.ex.path);
    }
    if (!run_quit) source_free(&fs.src), nothing("This music has too little sound in these ranges. Try other songs or pink noise");
    return 0;
}

/* 1 when the excerpt has enough sound where the hidden change is */
static int hidden_revealed(void) {
    for (int i = 0; i < fs.nrev; ++i)
        if (fs.revealed[i] == fs.hk) return 1;
    return 0;
}

/* B again: the hidden change plus the correction, matched in loudness */
static void configure(void) {
    ab_match_t m;
    long long t0 = mono_ms();
    fix_both(&fs.hidden, fs.ctl.k, fs.ctl.g, &fs.both);
    fs.cfg = ab_config(fs.src.ex.lr, fs.src.loop, &fs.both, &fs.src.flat, fs.head, &m);
    fs.head = m.head_db, fs.stale = 0;
    LOG("fixit: correction %.0f Hz %+.1f dB; gains A %.2f dB, B %.2f dB (%lld ms)", fix_hz(fs.ctl.k), fs.ctl.g, m.a_db, m.b_db,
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
    fix_ctl_start(&fs.ctl), fs.b = 1; /* on B: the change is what's to hear */
    LOG("fixit: attempt %d: hidden %.0f Hz %+.1f dB", fs.tries + 1, fs.hidden.fc, g);
    configure();
    fs.state = F_ADJUST;
    if (fs.playing) play_side(fs.b);
    else if (play_start(fs.src.ex.lr, fs.src.loop, &fs.cfg)) fs.playing = 1, play_side(fs.b);
    else if (fs.tries) sound_lost(*play_error() ? play_error() : "The sound couldn't start");
    else nothing(*play_error() ? play_error() : "The sound couldn't start"); /* nothing to go on with */
    if (fs.playing && break_due()) fs.rest = 1, play_pause(1);
    fs.dirty = 1;
}

static void check(void) {
    char ans[64], band[16];
    if (fs.stale) configure(); /* Check came with the wheel's last steps: the score is of what they set */
    preset_t hidden = { 1, { fs.hidden } };
    fs.before = fix_rms(&hidden), fs.after = fix_rms(&fs.both);
    double removed = 1 - fs.after / fs.before;
    int fixed = fs.after <= FIX_FIXED * fs.before;
    fs.tries++, fs.fixed += fixed, fs.removed += removed > 0 ? removed : 0;
    LOG("fixit: hidden %.0f Hz %+.1f dB, correction %.0f Hz %+.1f dB: %.2f dB RMS left of %.2f (%.0f%% removed)",
        fs.hidden.fc, fs.hidden.gain, fix_hz(fs.ctl.k), fs.ctl.g, fs.after, fs.before, 100 * removed);
    snprintf(band, sizeof band, "%.6g", fs.hidden.fc);
    snprintf(ans, sizeof ans, "%.6g Hz %+.1f dB, %.2f dB left", fix_hz(fs.ctl.k), fs.ctl.g, fs.after);
    trial_rec_t t = { fs.run, time(0), "fixit", "octave", band, fs.hidden.gain, FIX_Q, ans, fixed, fs.src.ex.path };
    *fs.unsaved = 0;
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

/* As a training question's page: the graph, A and B, and under them the correction or what it did */
enum { GRAPH_H = 106, SIDES_Y = 144, PART_Y = 182 };

/* Frequency or Gain: outlined when chosen, and filled, with arrows, while the wheel sets it */
static void field(int focus, const char *name, const char *value) {
    enum { W = (WIDE - 6) / 2, H = 56 };
    int x = focus == FOCUS_GAIN ? EDGE + WIDE - W : EDGE, on = fs.ctl.focus == focus, editing = on && fs.ctl.editing;
    pix ink = editing ? ON_ACCENT : TEXT;
    card(x, PART_Y, W, H, 14, on);
    if (editing) round_rect((float)x, PART_Y, W, H, 14, ACCENT);
    text_mid(x + 16, PART_Y + 17, LEFT, name, 14, ink);
    text_mid(x + 16, PART_Y + 38, LEFT, value, 20 | BOLD, ink);
    if (editing) spin_arrows(x + W - 22, PART_Y + H / 2, 14, ink);
}

static void draw_adjust(const char *freq, const char *gain) {
    field(FOCUS_FREQ, "Frequency", freq);
    field(FOCUS_GAIN, "Gain", gain);
    card(EDGE, PART_Y + 62, WIDE, 44, 14, fs.ctl.focus == FOCUS_CHECK);
    text_mid(VIEW_W / 2, PART_Y + 84, MIDDLE, "Check", 18 | BOLD, TEXT);
}

static void draw_scored(const char *freq, const char *gain) {
    char line[96], was_freq[24], was_gain[24];
    double removed = 1 - fs.after / fs.before;
    snprintf(line, sizeof line, removed >= 0 ? "%.0f%% removed" : "Worse than before", 100 * removed);
    text_mid(VIEW_W / 2, PART_Y + 19, MIDDLE, line, 26 | BOLD, TEXT);
    hz_text(fs.hidden.fc, was_freq, sizeof was_freq), db_text(fs.hidden.gain, was_gain, sizeof was_gain);
    snprintf(line, sizeof line, "It was a %s at %s, %s", fs.hidden.gain > 0 ? "peak" : "dip", was_freq, was_gain);
    text_mid(VIEW_W / 2, PART_Y + 49, MIDDLE, line, 16, TEXT);
    snprintf(line, sizeof line, "You set %s, %s", freq, gain);
    text_mid(VIEW_W / 2, PART_Y + 70, MIDDLE, line, 16, TEXT);
    snprintf(line, sizeof line, "%.1f dB off at first, %.1f dB now%s", fs.before, fs.after, fs.after <= FIX_FIXED * fs.before ? ": fixed" : "");
    text_mid(VIEW_W / 2, PART_Y + 92, MIDDLE, line, 14, TEXT);
}

static void draw_attempt(void) {
    char line[320], fit[320], freq[24], gain[24];
    int scored = fs.state == F_SCORED;
    double hz = fix_hz(fs.ctl.k), db = fs.ctl.g;
    preset_t mine = { 1, { { F_PK, hz, db, FIX_Q } } }, hidden = { 1, { fs.hidden } };
    const char *aim = scored ? "Thick line: what's left" : "Make B sound like A";
    page_title(FIXIT_TITLE, 0);
    card(EDGE, CARDS_TOP, WIDE, GRAPH_H, 14, 0);
    text_mid(VIEW_W - TEXT_X, 48, RIGHT, aim, 14, TEXT);
    snprintf(line, sizeof line, "Try %d \xc2\xb7 %s", fs.tries + !scored, fs.song_name);
    text_mid(TEXT_X, 48, LEFT, text_fit(line, 14, WIDE - 32 - text_w(aim, 14) - 12, fit, sizeof fit), 14, TEXT);
    /* the correction; or what is left with it, and thin behind it the hidden change */
    graph(EDGE + 12, 58, WIDE - 24, 79, scored ? &fs.both : &mine, scored ? &hidden : 0, AB_RATE, 0, &hz, &db, !scored);
    side_cards(SIDES_Y, 34, fs.b);
    hz_text(hz, freq, sizeof freq), db_text(db, gain, sizeof gain);
    if (scored) draw_scored(freq, gain);
    else draw_adjust(freq, gain);
    text_mid(VIEW_W / 2, HINT_LINE, MIDDLE,
             *fs.unsaved                     ? text_fit(fs.unsaved, 14, 285, line, sizeof line)
             : scored                        ? "Centre: next \xc2\xb7 Play/Pause: A or B"
             : fs.ctl.editing                ? "Wheel: set it \xc2\xb7 Centre: done"
             : fs.ctl.focus == FOCUS_CHECK   ? "Centre: check \xc2\xb7 Play/Pause: A or B"
                                             : "Centre: change it \xc2\xb7 Play/Pause: A or B", *fs.unsaved ? 14 : HINT_PX, TEXT);
}

static void draw_result(void) {
    char line[320], fit[320];
    page_title(FIXIT_TITLE, 0);
    if (!fs.tries) {
        text_mid(VIEW_W / 2, 104, MIDDLE, "No tries", 31 | BOLD, TEXT);
    } else {
        snprintf(line, sizeof line, "%.0f%%", 100 * fs.removed / fs.tries);
        text_mid(VIEW_W / 2, 104, MIDDLE, line, 31 | BOLD, TEXT);
        text_mid(VIEW_W / 2, 138, MIDDLE, "of the change removed, on average", 17, TEXT);
        snprintf(line, sizeof line, "%d %s \xc2\xb7 %d fixed", fs.tries, fs.tries == 1 ? "try" : "tries", fs.fixed);
        text_mid(VIEW_W / 2, 174, MIDDLE, line, 17, TEXT);
        text_mid(VIEW_W / 2, 196, MIDDLE, "It counts as fixed once 75% is gone", 17, TEXT);
    }
    snprintf(line, sizeof line, "Played: %s", fs.song_name);
    text_mid(VIEW_W / 2, 218, MIDDLE, text_fit(line, 17, WIDE - 32, fit, sizeof fit), 17, TEXT);
    key_line("run again", "leave");
}

static void draw(void) {
    fill(0, 0, VIEW_W, VIEW_H, BG);
    if (fs.menu) menu_draw(FIXIT_TITLE, !fs.playing, fs.playing ? fs.song_name : fs.note, MENU_ROW, MENU, fs.msel, &fs.vol);
    else if (fs.state == F_RESULT) draw_result();
    else if (fs.state == F_NOTHING) fail_page(FIXIT_TITLE, "Can't play", fs.note, fs.tries ? SEE_RESULT : "Leave");
    else draw_attempt();
    if (fs.rest) break_draw();
    vol_draw(&fs.vol);
    screen_show();
    fs.dirty = 0;
}

/* ---- Input -------------------------------------------------------------------------------------- */

static void menu_open(int open) {
    if (!open && !fs.playing && !(fs.playing = play_again(fs.src.ex.lr, fs.src.loop, &fs.cfg, fs.b, &fs.vol, fs.note, sizeof fs.note))) {
        fs.dirty = 1;
        return;
    }
    fs.menu = open, fs.msel = 0, fs.dirty = 1;
    if (fs.playing) play_pause(open);
}

static void menu_pick(void) {
    switch (fs.msel) {
    case M_RESUME: menu_open(0); break;
    case M_RESTART: play_restart(), menu_open(0); break;
    case M_NEXT:
        fs.menu = 0;
        if (next_excerpt()) {
            if (fs.state == F_ADJUST && hidden_revealed()) { /* the same hidden change, on the new excerpt */
                configure();
                if (play_start(fs.src.ex.lr, fs.src.loop, &fs.cfg)) fs.playing = 1, play_side(fs.b);
                else sound_lost(*play_error() ? play_error() : "The sound couldn't start");
            } else
                new_trial();
        }
        fs.dirty = 1; /* the new song's name, or why there's none */
        break;
    case M_END: fs.menu = 0, end_run("ended"); break;
    }
}

/* Nothing to play: the tries there were still have their result to show */
static void leave_nothing(void) {
    if (fs.tries) end_run("ended");
    else run_quit = 1;
}

static void centre(void) {
    if (fs.menu) return menu_pick();
    if (fs.state == F_NOTHING) {
        leave_nothing();
    } else if (fs.state == F_ADJUST) {
        if (fix_ctl_centre(&fs.ctl)) check();
        fs.dirty = 1;
    } else if (fs.state == F_SCORED) {
        new_trial();
    } else if (fs.state == F_RESULT && (fs.src.ex.lr || next_excerpt())) {
        run_start();
    }
}

static void wheel(int n) {
    if (fs.menu) {
        int s = fs.msel + n;
        fs.msel = s < 0 ? 0 : s >= MENU ? MENU - 1 : s, fs.dirty = 1;
    } else if (fs.state == F_ADJUST) {
        if (fix_ctl_wheel(&fs.ctl, n, mono_ms())) fs.stale = 1;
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
            if (fs.state == F_ADJUST && !fs.menu && fix_ctl_return(&fs.ctl)) fs.dirty = 1; /* done editing */
            else if (fs.state == F_ADJUST || fs.state == F_SCORED) menu_open(!fs.menu);
            else if (fs.state == F_NOTHING) leave_nothing();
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
    if (!sound) nothing("Q2 Pod didn't hand over the sound. Update Q2 Pod");
    else if (help_first("fixit") && next_excerpt()) run_start(), vol_init(&fs.vol);
    run_drain(&fs.vol);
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
        if (fs.playing && out_watch("fixit", &fs.vol)) fs.dirty = 1;
        if (fs.playing && !fs.menu && !fs.rest) break_tick();
        if (fs.playing && *play_error()) sound_lost(play_error());
        if (mono_ms() - last > IDLE_MS) LOG("fixit: idle, leaving"), run_quit = 1;
    }
    if (fs.state == F_ADJUST || fs.state == F_SCORED) end_run("left");
    if (fs.playing) play_stop();
    source_free(&fs.src);
    run_end("fixit");
    return 0;
}
