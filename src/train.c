/* A training run ($Q2_URI "train", $Q2_CONTEXT the mode's key: PLAN.md, Modes 1 to 4). Each trial
 * adds a change to B, a peak or a dip in one of the mode's bands, or a word's change (words.h), at
 * the staircase's gain; the
 * listener compares A and B with Play/Pause, picks an answer with the wheel and gives it with
 * Centre. The answer is shown with the change's curve; Centre goes on. Eight reversals end the run,
 * and its threshold is shown. Only a band the excerpt has enough energy in is asked about. */
#include "earlab.h"
#include "help.h"
#include "history.h"
#include "modes.h"
#include "run.h"
#include "sound.h"
#include "source.h"
#include "words.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define IDLE_MS (10 * 60000)
#define EXCERPT_TRIES 6 /* excerpts tried for one that reveals enough of the mode's bands */

enum { T_NOTHING, T_QUESTION, T_FEEDBACK, T_RESULT };
enum { M_RESUME, M_RESTART, M_NEXT, M_END, MENU };
static const char *const MENU_ROW[MENU] = { "Resume", "Play from the start", "Another clip", "End" };

static struct {
    const drill_t *m;
    source_t src;
    vol_t vol;
    stair_t st;
    int state, playing, b, menu, msel, dirty;
    int revealed[MODE_BANDS_MAX], nrev; /* the bands this excerpt can be asked about */
    int truth, sign, last;              /* the trial: its band, +1 peak or -1 dip; the band before */
    double gain, fc, q;                 /* the trial's: its gain, signed (a tilt's span), centre, Q */
    int sel, chosen, right;             /* the wheel's choice; the answer given, and whether right */
    int nchoice;                        /* the bands or words; No change is the one after them */
    int nochange, catches, spotted;     /* this trial is a no-change one; the run's, and how many were answered so */
    const char *choice[MODE_BANDS_MAX];
    preset_t change;
    ab_cfg_t cfg;
    double head;                        /* the run's turn-down so far (ab_match_of) */
    time_t run;
    int rest;                           /* the break reminder is up, the excerpt paused */
    char note[200], song_name[256], unsaved[160];
} ts;

/* ---- The material ------------------------------------------------------------------------------- */

static void draw(void);
/* s shown now, while loading; and again once the run's state changes, so a note given just
 * before the state moves to nothing isn't drawn over by the screen it replaces */
static void note(const char *s) {
    snprintf(ts.note, sizeof ts.note, "%s", s);
    draw();
    ts.dirty = 1;
}

/* The output failed, and again when Pod was asked for it: the run waits in its menu, to go on from there */
static void sound_lost(const char *why) {
    snprintf(ts.note, sizeof ts.note, "%s", why);
    LOG("train: %s", ts.note);
    if (ts.playing) play_stop();
    ts.playing = ts.rest = 0, ts.menu = 1, ts.msel = M_RESUME, ts.dirty = 1;
}

/* the band [lo, hi] of band (or word) i */
static void band_span(int i, double *lo, double *hi) {
    if (ts.m->kind == MODE_WORD) return word_span(ts.m->word[i], lo, hi);
    double half = pow(2, ts.m->octaves / 2);
    *lo = ts.m->fc[i] / half, *hi = ts.m->fc[i] * half;
}

static void freq_text(int i, char *out, size_t n);

/* An excerpt that reveals enough of the mode's bands, playing; 0 when there's none. */
static int next_excerpt(void) {
    char why[200];
    int need = ts.m->kind == MODE_PEAKDIP ? 1 : 2;
    if (ts.playing) play_stop(), ts.playing = 0;
    for (int tries = 0; tries < EXCERPT_TRIES && !run_quit; ++tries) {
        if (!source_next(&ts.src, &run_quit, note, why, sizeof why)) return note(why), 0;
        char skipped[200] = "";
        ts.nrev = 0;
        for (int i = 0; i < ts.m->n; ++i) {
            double lo, hi;
            band_span(i, &lo, &hi);
            if (band_revealed(ts.src.thirds, lo, hi)) {
                ts.revealed[ts.nrev++] = i;
            } else { /* by its band: Peak or dip?'s choices are Peak and Dip, not its bands */
                char name[32];
                size_t k = strlen(skipped);
                if (ts.m->kind == MODE_WORD) snprintf(name, sizeof name, "%s", ts.choice[i]);
                else freq_text(i, name, sizeof name);
                snprintf(skipped + k, sizeof skipped - k, "%s%s (%.0f dB)", k ? ", " : "", name,
                         band_level(ts.src.thirds, lo, hi));
            }
        }
        if (*skipped) LOG("train: %s: not asking about %s: under the excerpt's average by more than %.0f dB", ts.src.ex.path,
                          skipped, BANDS_MARGIN);
        if (ts.nrev >= need) {
            snprintf(ts.song_name, sizeof ts.song_name, "%s", ts.src.name);
            return 1;
        }
        LOG("train: skipped %s: only %d of the %d bands can be asked about", ts.src.ex.path, ts.nrev, ts.m->n);
    }
    if (!run_quit) note("No excerpt has enough in these bands: try other music, or pink noise");
    return 0;
}

/* ---- Trials ------------------------------------------------------------------------------------- */

static void new_trial(void) {
    ab_match_t match;
    /* a revealed band at random, not the last one twice running when there's a choice */
    int k = -1;
    ts.nochange = catch_next(&ts.src.seed, ts.st.trials + ts.catches, ts.nochange);
    if (!ts.nochange) {
        do k = ts.revealed[rand_next(&ts.src.seed) % (unsigned)ts.nrev];
        while (ts.nrev > 1 && k == ts.last);
        ts.last = k;
    }
    ts.truth = k;
    if (ts.nochange) {
        ts.sign = 0, ts.gain = 0, ts.fc = 0, ts.q = 0;
        ts.change = (preset_t){ .n = 0 };
    } else if (ts.m->kind == MODE_WORD) {
        const word_t *w = &WORD[ts.m->word[k]];
        ts.sign = w->sign, ts.gain = w->sign * ts.st.level, ts.fc = w->fc, ts.q = w->q;
        word_change(ts.m->word[k], ts.st.level, &ts.change);
    } else {
        ts.sign = ts.m->sign ? ts.m->sign : rand_next(&ts.src.seed) & 1 ? 1 : -1;
        ts.gain = ts.sign * ts.st.level, ts.fc = ts.m->fc[k], ts.q = ts.m->q;
        ts.change = (preset_t){ 1, { { F_PK, ts.fc, ts.gain, ts.q } } };
    }
    long long t0 = mono_ms();
    ts.cfg = ab_config(ts.src.ex.lr, ts.src.loop, &ts.change, &ts.src.flat, ts.head, &match);
    ts.head = match.head_db;
    if (ts.nochange)
        LOG("train: trial %d: no change; gains A %.2f dB, B %.2f dB (%lld ms)", ts.st.trials + ts.catches + 1, match.a_db,
            match.b_db, mono_ms() - t0);
    else
        LOG("train: trial %d: %s%s%.0f Hz %+.1f dB Q %.2f; gains A %.2f dB, B %.2f dB (%lld ms)", ts.st.trials + ts.catches + 1,
            ts.m->kind == MODE_WORD ? ts.choice[k] : "", ts.m->kind == MODE_WORD ? ": " : "", ts.fc, ts.gain, ts.q,
            match.a_db, match.b_db, mono_ms() - t0);
    ts.b = 0, ts.state = T_QUESTION;
    ts.sel = ts.m->kind == MODE_BAND ? ts.nchoice / 2 : 0;
    if (ts.playing) play_side(0), play_config(&ts.cfg);
    else if (play_start(ts.src.ex.lr, ts.src.loop, &ts.cfg)) ts.playing = 1;
    else if (ts.st.trials + ts.catches) sound_lost(*play_error() ? play_error() : "The output didn't open");
    else note(*play_error() ? play_error() : "The output didn't open"), ts.state = T_NOTHING; /* nothing to go on with */
    if (ts.playing && break_due()) ts.rest = 1, play_pause(1);
    ts.dirty = 1;
}

static void answer(void) {
    char ans[32], band[32];
    int none = ts.sel == ts.nchoice;
    ts.chosen = ts.sel;
    if (ts.nochange) {
        ts.right = none, ts.catches++, ts.spotted += none;
    } else {
        ts.right = !none && (ts.m->kind == MODE_PEAKDIP ? (ts.sel == 0) == (ts.sign > 0) : ts.sel == ts.truth);
        stair_answer(&ts.st, ts.right);
    }
    if (none) snprintf(ans, sizeof ans, CATCH_BAND);
    else if (ts.m->kind == MODE_PEAKDIP) snprintf(ans, sizeof ans, "%s", ts.sel ? "dip" : "peak");
    else if (ts.m->kind == MODE_WORD) snprintf(ans, sizeof ans, "%s", ts.choice[ts.sel]);
    else snprintf(ans, sizeof ans, "%.6g", ts.m->fc[ts.sel]);
    if (ts.nochange) snprintf(band, sizeof band, CATCH_BAND);
    else if (ts.m->kind == MODE_WORD) snprintf(band, sizeof band, "%s", ts.choice[ts.truth]);
    else snprintf(band, sizeof band, "%.6g", ts.fc);
    trial_rec_t t = { ts.run, time(0), ts.m->csv_mode, ts.m->csv_level, band, ts.gain, ts.q, ans, ts.right, ts.src.ex.path };
    if (!history_add(&t)) snprintf(ts.unsaved, sizeof ts.unsaved, "Not saved in the history: %s", write_error());
    ts.state = T_FEEDBACK, ts.dirty = 1;
}

static void result_log(const char *how) {
    double th = stair_threshold(&ts.st);
    LOG("train: %s, %s: %s after %d trials, %d reversals: threshold %.2f dB, %d of %d right after the big steps; "
        "%d of %d no-change trials answered no change", ts.m->title, ts.m->level, how, ts.st.trials, ts.st.reversals, th,
        ts.st.right_late, ts.st.trials_late, ts.spotted, ts.catches);
}

static void run_start(void) {
    stair_init(&ts.st, &ts.m->rules);
    ts.run = time(0), ts.last = -1, ts.head = 0;
    ts.nochange = ts.catches = ts.spotted = 0;
    new_trial();
}

/* ---- Drawing ------------------------------------------------------------------------------------ */

static void pill(int x, int on, const char *s) {
    int w = 90, h = 24, y = 126;
    fill(x, y, w, h, on ? ACCENT : SEL);
    text_at(x + (w - text_w(s, 15)) / 2, y + 4, s, 15, on ? ON_ACCENT : HINT);
}

/* choice i's chip (No change when i is ts.nchoice), lit as chosen or as the answer */
static void chip(int i, int x, int y, int w, int h, int px) {
    int truth = ts.nochange                  ? i == ts.nchoice
                : i == ts.nchoice            ? 0
                : ts.m->kind == MODE_PEAKDIP ? (i == 0) == (ts.sign > 0)
                                             : i == ts.truth;
    pix bg = BOX, ink = TEXT;
    if (ts.state == T_QUESTION && i == ts.sel) bg = ACCENT, ink = ON_ACCENT;
    if (ts.state == T_FEEDBACK && truth) bg = ACCENT, ink = ON_ACCENT;
    if (ts.state == T_FEEDBACK && i == ts.chosen && !ts.right) fill(x - 2, y - 2, w + 4, h + 4, TEXT), ink = TEXT;
    fill(x, y, w, h, bg);
    char fit[32];
    text_fit(i == ts.nchoice ? CATCH_LABEL : ts.choice[i], px, w - 2, fit, sizeof fit);
    text_at(x + (w - text_w(fit, px)) / 2, y + (h - px) / 2 - 1, fit, px, ink);
}

/* The choices from y, in one row of chips; the words in rows of three (or two, for four); No
 * change under them, on its own. The y under them. */
static int paired(void) { /* the words come in opposite pairs, one after the other */
    if (ts.m->kind != MODE_WORD || ts.nchoice % 2) return 0;
    for (int i = 0; i < ts.nchoice; i += 2) {
        const word_t *a = &WORD[ts.m->word[i]], *b = &WORD[ts.m->word[i + 1]];
        if (a->type != b->type || a->fc != b->fc || a->sign != -b->sign) return 0;
    }
    return 1;
}

static int pairs(int y) { /* two pairs a row, each the boost, an arrow, the cut, apart from the other pair */
    int n = ts.nchoice, x0 = 22, x1 = VIEW_W - 22, between = 14, arrow_w = 16, h = 30, gap = 6;
    int group = (x1 - x0 - between) / 2, w = (group - arrow_w) / 2;
    const char *ar = "\xe2\x86\x94";
    for (int i = 0; i < n; i += 2) {
        int g = i / 2 % 2, gx = x0 + g * (group + between), row = y + i / 4 * (h + gap);
        chip(i, gx, row, w, h, 15);
        chip(i + 1, gx + group - w, row, w, h, 15);
        text_at(gx + group / 2 - text_w(ar, 15) / 2, row + (h - 15) / 2 - 1, ar, 15, DIM);
    }
    y += (n + 3) / 4 * (h + gap);
    chip(n, (VIEW_W - 150) / 2, y, 150, 24, 15);
    return y + 24 + 4;
}

static int chips(int y) {
    if (paired()) return pairs(y);
    int n = ts.nchoice, cols = ts.m->kind != MODE_WORD ? n : n == 4 ? 2 : 3;
    int x0 = 22, x1 = VIEW_W - 22, gap = 4, w = (x1 - x0 - gap * (cols - 1)) / cols, h = cols < n ? 24 : 30;
    for (int i = 0; i < n; ++i) chip(i, x0 + i % cols * (w + gap), y + i / cols * (h + gap), w, h, cols > 7 ? 13 : 15);
    y += (n + cols - 1) / cols * (h + gap);
    chip(n, (VIEW_W - 150) / 2, y, 150, 24, 15);
    return y + 24 + gap;
}

static void freq_text(int i, char *out, size_t n);

/* a triangle w wide, pointing up (or down), its top at y */
/* The bands as a scroll box from y, for Find the peak and the dip: the wheel's stop in a box with
 * up and down arrows, wrapping round from the last stop (No change) to the first band. On the
 * feedback the box stays on the answer given, lit if right, outlined if not; the line under it
 * names the true one. The y under it. */
static int dial(int y) {
    int at = ts.state == T_QUESTION ? ts.sel : ts.chosen, cx = VIEW_W / 2;
    int bw = 180, bh = 44, bx = cx - bw / 2, aw = 14, ax = bx + bw - 18; /* the arrows' centre */
    char name[40], fit[40];
    if (at == ts.nchoice) snprintf(name, sizeof name, "%s", CATCH_LABEL);
    else freq_text(at, name, sizeof name);
    pix bg = ACCENT, ink = ON_ACCENT;
    if (ts.state == T_FEEDBACK && !ts.right) fill(bx - 2, y - 2, bw + 4, bh + 4, TEXT), bg = BOX, ink = TEXT;
    fill(bx, y, bw, bh, bg);
    int tw = ts.state == T_QUESTION ? bw - 36 : bw; /* the text's room, left of the arrows while they show */
    text_fit(name, 22, tw - 8, fit, sizeof fit);
    text_at(bx + (tw - text_w(fit, 22)) / 2, y + (bh - 22) / 2 - 1, fit, 22, ink);
    if (ts.state == T_QUESTION) spin_arrows(ax, y + bh / 2, aw, ink);
    return y + bh + 8;
}

/* band i as words: "2 kHz", "125 Hz", "Mid (1000 Hz)" */
static void freq_text(int i, char *out, size_t n) {
    const char *l = ts.m->label[i];
    size_t len = strlen(l);
    if (len && l[len - 1] == 'k') snprintf(out, n, "%.*s kHz", (int)len - 1, l);
    else if (isdigit((unsigned char)l[0])) snprintf(out, n, "%s Hz", l);
    else snprintf(out, n, "%s (%.0f Hz)", l, ts.m->fc[i]);
}

/* the trial's change as words: "a peak at 2 kHz, +9.0 dB"; a word's, "warmer: a peak at 300 Hz, +6.0 dB" */
static void change_text(char *out, size_t n) {
    char f[32], g[24];
    if (ts.nochange) {
        snprintf(out, n, "no change");
        return;
    }
    if (ts.m->kind == MODE_WORD) {
        char what[80];
        word_text(ts.m->word[ts.truth], fabs(ts.gain), what, sizeof what);
        snprintf(out, n, "%s: %s", ts.choice[ts.truth], what);
        return;
    }
    freq_text(ts.truth, f, sizeof f), db_text(ts.gain, g, sizeof g);
    snprintf(out, n, "%s at %s, %s", ts.sign > 0 ? "a peak" : "a dip", f, g);
}

static void draw_result(void) {
    char line[320], th[24];
    double t = stair_threshold(&ts.st);
    snprintf(line, sizeof line, "%s \xc2\xb7 %s", ts.m->title, ts.m->level);
    header("Result", line, 1);
    if (t < 0) {
        centred(92, "No threshold", 28, TEXT, 320);
        centred(136, "Too few answers to tell", 15, HINT, 320);
    } else {
        db_text(round(t * 10) / 10 * (ts.m->sign ? ts.m->sign : 1), th, sizeof th);
        if (ts.m->kind == MODE_PEAKDIP) snprintf(th, sizeof th, "\xc2\xb1%.1f dB", round(t * 10) / 10);
        if (ts.m->kind == MODE_WORD) snprintf(th, sizeof th, "%.1f dB", round(t * 10) / 10); /* boosts and cuts */
        const char *head = ts.st.done == STAIR_FLOOR ? "%s or less" : ts.st.done == STAIR_CAP ? "Over %s" : "%s";
        snprintf(line, sizeof line, head, th);
        centred(86, line, 34, TEXT, 320);
        const char *say = ts.st.done == STAIR_FLOOR ? "You heard even the smallest change, %s"
                          : ts.st.done == STAIR_CAP ? "Changes of %s were still too small to hear"
                                                    : "You heard changes down to %s";
        snprintf(line, sizeof line, say, th);
        centred(136, line, 15, HINT, 330);
    }
    if (ts.st.trials_late)
        snprintf(line, sizeof line, "%d trials \xc2\xb7 %d%% right once it settled", ts.st.trials,
                 (int)lround(100.0 * ts.st.right_late / ts.st.trials_late));
    else
        snprintf(line, sizeof line, "%d trials", ts.st.trials);
    centred(166, line, 15, DIM, 330);
    const char *why = ts.st.done == STAIR_FLOOR   ? ts.m->kind == MODE_WORD ? "You heard the smallest change: try more words"
                                                                            : "You heard the smallest change: try a finer level"
                      : ts.st.done == STAIR_CAP   ? ts.m->kind == MODE_WORD ? "Missed even the biggest change: try fewer words"
                                                                            : "Missed even the biggest change: try pink noise or fewer bands"
                      : ts.st.done == STAIR_LONG  ? "Stopped at the trial limit"
                      : ts.st.done == STAIR_GOING ? "Ended early: the score is a rough one"
                                                  : "";
    if (*why) centred(190, why, 15, DIM, 330);
    snprintf(line, sizeof line, "Played: %s", ts.song_name);
    centred(214, line, 15, DIM, 330);
    if (ts.catches) {
        snprintf(line, sizeof line, "No-change trials: spotted %d of %d", ts.spotted, ts.catches);
        centred(238, line, 15, TEXT, 330);
        if (ts.catches >= 2 && 2 * ts.spotted < ts.catches)
            centred(262, "When you hear no difference, answer No change", 15, HINT, 330);
    }
    footer("Centre: run again \xc2\xb7 Return: leave");
}

static void draw(void) {
    char line[320];
    fill(0, 0, VIEW_W, VIEW_H, BG);
    if (ts.state == T_RESULT) {
        draw_result();
    } else if (ts.state == T_NOTHING) {
        header(ts.m->title, ts.m->level, 0);
        note_draw(150, ts.note);
        footer("Return: leave");
    } else if (ts.menu && !ts.playing) {
        header(ts.m->title, ts.song_name, 0);
        lost_draw(ts.note, MENU_ROW, MENU, ts.msel, &ts.vol);
    } else {
        header(ts.m->title, ts.song_name, 0); /* the song where every run shows it */
        double f = ts.fc, db = ts.gain;
        if (ts.state == T_FEEDBACK) /* a shelf's has no peak to mark, nor has no change */
            curve(&ts.change, AB_RATE, 0, &f, &db, ts.m->kind != MODE_WORD && !ts.nochange);
        else curve(&(preset_t){ .n = 0 }, AB_RATE, 1, 0, 0, 0); /* the change hidden till the answer */
        pill(VIEW_W / 2 - 96, !ts.b, "A  Flat");
        pill(VIEW_W / 2 + 6, ts.b, "B  EQ");
        int below = ts.m->kind == MODE_BAND ? dial(168) : chips(ts.m->kind == MODE_WORD ? 160 : 164);
        int status = below + 4; /* under the feedback, when there's room above the footer */
        if (ts.state == T_FEEDBACK && !ts.menu) {
            char what[96];
            change_text(what, sizeof what);
            if (ts.nochange) snprintf(line, sizeof line, ts.right ? "Right: no change" : "It was no change: B was the same as A");
            else snprintf(line, sizeof line, ts.right ? "Right: %s" : "It was %s", what);
            centred(below + 4, line, 15, TEXT, 340);
            status = below + 28 + 15 < HINT_Y - 2 ? below + 28 : -1;
        }
        snprintf(line, sizeof line, "Trial %d \xc2\xb7 Progress %d of %d", ts.st.trials + ts.catches + (ts.state == T_QUESTION),
                 ts.st.reversals, STAIR_REV_END);
        if (*ts.unsaved) snprintf(line, sizeof line, "%s", ts.unsaved);
        if (!ts.menu && status >= 0) centred(status, line, 15, DIM, 330);
        if (ts.menu) menu_draw(MENU_ROW, MENU, ts.msel, &ts.vol);
        footer(ts.menu                   ? "Centre: choose \xc2\xb7 Return: resume"
               : ts.state == T_QUESTION ? "Wheel, Centre: answer \xc2\xb7 Play/Pause: A or B"
                                        : "Centre: next \xc2\xb7 Play/Pause: A or B");
    }
    if (ts.rest) break_draw();
    vol_draw(&ts.vol);
    screen_show();
    ts.dirty = 0;
}

/* ---- Input -------------------------------------------------------------------------------------- */

static void menu_open(int open) {
    if (!open && !ts.playing && !(ts.playing = play_again(ts.src.ex.lr, ts.src.loop, &ts.cfg, ts.b, &ts.vol, ts.note, sizeof ts.note))) {
        ts.dirty = 1;
        return;
    }
    ts.menu = open, ts.msel = 0, ts.dirty = 1;
    if (ts.playing) play_pause(open);
}

static void end_run(const char *how) {
    result_log(how);
    ts.state = T_RESULT, ts.dirty = 1;
    if (ts.playing) play_stop(), ts.playing = 0; /* silent on the result; a rerun starts it again */
}

static void menu_pick(void) {
    switch (ts.msel) {
    case M_RESUME: menu_open(0); break;
    case M_RESTART: play_restart(), menu_open(0); break;
    case M_NEXT:
        ts.menu = 0;
        if (next_excerpt()) new_trial(); /* the trial asked again, on the new excerpt */
        else ts.state = T_NOTHING;
        ts.dirty = 1;
        break;
    case M_END: ts.menu = 0, end_run("ended early"); break;
    }
}

static void centre(void) {
    if (ts.menu) return menu_pick();
    if (ts.state == T_QUESTION) return answer();
    if (ts.state == T_FEEDBACK) {
        if (ts.st.done) end_run("ended");
        else new_trial();
    } else if (ts.state == T_RESULT && ts.src.ex.lr) {
        run_start();
    }
}

static void input(const event_t *e) {
    if (vol_event(&ts.vol, e)) {
        ts.dirty = 1;
    } else if (e->kind == 'w') {
        int n = wheel_steps(e->a);
        if (!n) return;
        if (ts.menu) {
            int s = ts.msel + n;
            ts.msel = s < 0 ? 0 : s >= MENU ? MENU - 1 : s, ts.dirty = 1;
        } else if (ts.state == T_QUESTION) {
            ts.sel = choice_step(ts.m, ts.sel, n, ts.nchoice), ts.dirty = 1;
        }
    } else if (ts.rest) { /* the break reminder: Centre goes on, Return leaves */
        if (e->kind == 'k' && e->act == 'u' && e->a == KEY_CENTRE) ts.rest = 0, play_pause(0), ts.dirty = 1;
        if (e->kind == 'k' && e->act == 'u' && e->a == KEY_RETURN) run_quit = 1;
    } else if (e->kind == 'k' && e->act == 'u') { /* on the release, as Q2 Pod asks */
        switch (e->a) {
        case KEY_PLAY:
            if (ts.playing && !ts.menu && (ts.state == T_QUESTION || ts.state == T_FEEDBACK))
                ts.b = !ts.b, play_side(ts.b), ts.dirty = 1;
            break;
        case KEY_CENTRE: centre(); break;
        case KEY_RETURN:
            if (ts.state == T_QUESTION || ts.state == T_FEEDBACK) menu_open(!ts.menu);
            else run_quit = 1;
            break;
        case KEY_PREV: vol_step(&ts.vol, -1), ts.dirty = 1; break;
        case KEY_NEXT: vol_step(&ts.vol, 1), ts.dirty = 1; break;
        }
    }
}

/* ---- The run ------------------------------------------------------------------------------------ */

int train_main(int argc, char **argv) {
    int sound;
    const char *key = getenv("Q2_CONTEXT");
    memset(&ts, 0, sizeof ts);
    ts.vol.level = -1;
    if (!(ts.m = mode_find(key))) {
        LOG("train: no mode \"%s\"", key ? key : "");
        return 0;
    }
    source_init(&ts.src); /* before the sound is taken */
    if (!run_begin("train", argc, argv, &sound)) return 1;
    ts.nchoice = mode_choices(ts.m, ts.choice);
    LOG("train: %s, %s", ts.m->title, ts.m->level);
    if (!sound) note("Q2 Pod kept the sound: update Q2 Pod");
    else if (help_first(help_key(ts.m)) && next_excerpt()) run_start(), vol_init(&ts.vol);
    run_drain(&ts.vol);
    ts.dirty = 1;
    long long last = mono_ms();
    while (!run_quit) {
        event_t e;
        int boxed = vol_boxed(&ts.vol);
        if (ts.dirty || boxed) draw();
        if (screen_wait(boxed ? 100 : 1000, &e)) input(&e), last = mono_ms();
        if (ts.playing && out_watch("train")) ts.dirty = 1;
        if (ts.playing && !ts.menu && !ts.rest) break_tick();
        if (ts.playing && *play_error()) sound_lost(play_error());
        if (mono_ms() - last > IDLE_MS) LOG("train: idle, leaving"), run_quit = 1;
    }
    if (ts.state == T_QUESTION || ts.state == T_FEEDBACK) result_log("left");
    if (ts.playing) play_stop();
    source_free(&ts.src);
    run_end("train");
    return 0;
}
