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

static void note(const char *what) { load_page(ts.m->title, what); }

/* why there is nothing to play, for draw */
static void nothing(const char *why) {
    snprintf(ts.note, sizeof ts.note, "%s", why);
    ts.state = T_NOTHING, ts.dirty = 1;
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
        if (!source_next(&ts.src, &run_quit, note, why, sizeof why)) return nothing(why), 0;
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
    if (!run_quit) source_free(&ts.src), nothing("This music has too little sound in these ranges. Try other songs or pink noise");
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
    else if (ts.st.trials + ts.catches) sound_lost(*play_error() ? play_error() : "The sound couldn't start");
    else nothing(*play_error() ? play_error() : "The sound couldn't start"); /* nothing to go on with */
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
    *ts.unsaved = 0;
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

/* A question's page and its feedback's are one: the graph, flat until the answer, then A and B, and under
 * them the answers or, once one is given, what it was. */
enum { GRAPH_H = 106, SIDES_Y = 144, PART_Y = 182, PART_H = 107 };

/* The answers, No change under them on its own; the wheel's is outlined. Words in opposite pairs are two
 * pairs a row, each the boost, an arrow and the cut. */
static void choice_card(int i, int x, int y, int w, int h) {
    int px = (h > 45 ? 20 : h > 26 ? 16 : 15) | BOLD;
    char fit[40];
    card(x, y, w, h, h < 36 ? 9 : 14, i == ts.sel);
    text_mid(x + w / 2, y + h / 2, MIDDLE, text_fit(i == ts.nchoice ? CATCH_LABEL : ts.choice[i], px, w - 8, fit, sizeof fit), px, TEXT);
}

static int paired(void) {
    if (ts.m->kind != MODE_WORD || ts.nchoice % 4) return 0;
    for (int i = 0; i < ts.nchoice; i += 2) {
        const word_t *a = &WORD[ts.m->word[i]], *b = &WORD[ts.m->word[i + 1]];
        if (a->type != b->type || a->fc != b->fc || a->sign != -b->sign) return 0;
    }
    return 1;
}

static void choices(void) {
    int n = ts.nchoice, pairs = n > 4 && paired(), cols = n <= 2 ? n : n == 4 ? 2 : pairs ? 4 : 3;
    int rows = (n + cols - 1) / cols + 1, gap = rows > 3 ? 3 : 6, h = (PART_H - gap * (rows - 1)) / rows;
    int arrow = pairs ? 20 : gap, w = pairs ? (WIDE - 2 * arrow - gap) / 4 : (WIDE - gap * (cols - 1)) / cols;
    for (int i = 0; i < n; ++i) {
        int col = i % cols, x = EDGE + col * w + (pairs ? (col + 1) / 2 * arrow + col / 2 * gap : col * gap), y = PART_Y + i / cols * (h + gap);
        choice_card(i, x, y, w, h);
        if (pairs && col % 2) text_mid(x - arrow / 2, y + h / 2, MIDDLE, "\xe2\x86\x94", 15, TEXT);
    }
    choice_card(n, EDGE, PART_Y + (rows - 1) * (h + gap), WIDE, h);
}

static void freq_text(int i, char *out, size_t n);

/* Find the peak's and the dip's: the band the wheel is on, and where it is among them; it wraps round
 * through No change */
static void band_card(void) {
    char name[40];
    bar_t bar = { 0, ts.nchoice - 1, 0, 0 };
    int none = ts.sel == ts.nchoice;
    if (none) snprintf(name, sizeof name, "%s", CATCH_LABEL);
    else freq_text(ts.sel, name, sizeof name), bar.zero = bar.v = ts.sel;
    card(EDGE, PART_Y, WIDE, PART_H, 18, 1);
    text_mid(VIEW_W / 2, PART_Y + 31, MIDDLE, name, 31 | BOLD, TEXT);
    spin_arrows(VIEW_W - EDGE - 22, PART_Y + PART_H / 2, 18, TEXT);
    value_bar(EDGE + 50, PART_Y + 63, WIDE - 100, 6, none ? 0 : 10, &bar); /* its knob clear of the arrows */
    text_mid(VIEW_W / 2, PART_Y + 89, MIDDLE, ts.m->level, 15, TEXT);
}

/* band i as words: "2 kHz", "125 Hz", "Mid (1000 Hz)" */
static void freq_text(int i, char *out, size_t n) {
    const char *l = ts.m->label[i];
    size_t len = strlen(l);
    if (len && l[len - 1] == 'k') snprintf(out, n, "%.*s kHz", (int)len - 1, l);
    else if (isdigit((unsigned char)l[0])) snprintf(out, n, "%s Hz", l);
    else {
        char hz[24];
        hz_text(ts.m->fc[i], hz, sizeof hz);
        snprintf(out, n, "%s (%s)", l, hz);
    }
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

/* The answer given, as the choices name it */
static void answer_text(char *out, size_t n) {
    if (ts.chosen == ts.nchoice) snprintf(out, n, "%s", CATCH_LABEL);
    else if (ts.m->kind == MODE_BAND) freq_text(ts.chosen, out, n);
    else snprintf(out, n, "%s", ts.choice[ts.chosen]);
}

static void draw_trial(void) {
    char line[320], what[96], given[48];
    int asking = ts.state == T_QUESTION;
    /* a shelf has no peak to mark, nor has no change */
    int marked = !asking && ts.m->kind != MODE_WORD && !ts.nochange;
    snprintf(line, sizeof line, "Progress %d of %d", ts.st.reversals, STAIR_REV_END);
    int room = WIDE - 32 - text_w(line, 14) - 12;
    page_title(ts.m->title, 0);
    card(EDGE, CARDS_TOP, WIDE, GRAPH_H, 14, 0);
    text_mid(VIEW_W - TEXT_X, 48, RIGHT, line, 14, TEXT);
    snprintf(line, sizeof line, "Trial %d \xc2\xb7 %s", ts.st.trials + ts.catches + asking, ts.song_name);
    text_mid(TEXT_X, 48, LEFT, text_fit(line, 14, room, what, sizeof what), 14, TEXT);
    graph(EDGE + 12, 58, WIDE - 24, 79, asking ? &(preset_t){ .n = 0 } : &ts.change, 0, AB_RATE, asking, &ts.fc, &ts.gain, marked);
    side_cards(SIDES_Y, 34, ts.b);
    if (asking) {
        if (ts.m->kind == MODE_BAND) band_card();
        else choices();
    } else {
        change_text(what, sizeof what);
        text_mid(VIEW_W / 2, PART_Y + 24, MIDDLE, ts.right ? "Right" : "Not quite", 26 | BOLD, TEXT);
        if (ts.nochange) snprintf(line, sizeof line, "No change: B was the same as A");
        else if (ts.right) snprintf(line, sizeof line, "%c%s", toupper((unsigned char)what[0]), what + 1);
        else snprintf(line, sizeof line, "It was %s", what);
        text_mid(VIEW_W / 2, PART_Y + 55, MIDDLE, text_fit(line, 16, WIDE, what, sizeof what), 16, TEXT);
        if (!ts.right) {
            answer_text(given, sizeof given);
            snprintf(line, sizeof line, "You said: %s", given);
            text_mid(VIEW_W / 2, PART_Y + 79, MIDDLE, line, 16, TEXT);
        }
    }
    text_mid(VIEW_W / 2, HINT_LINE, MIDDLE,
             *ts.unsaved ? text_fit(ts.unsaved, 14, 285, line, sizeof line)
             : asking    ? "Centre: answer \xc2\xb7 Play/Pause: A or B"
                         : "Centre: next \xc2\xb7 Play/Pause: A or B", *ts.unsaved ? 14 : HINT_PX, TEXT);
}

static void draw_result(void) {
    char line[320], th[24], played[320];
    double t = stair_threshold(&ts.st);
    int done = ts.st.done, words = ts.m->kind == MODE_WORD, y = 174;
    page_title(ts.m->title, 0);
    text_mid(VIEW_W / 2, 70, MIDDLE, ts.m->level, 17, TEXT);
    if (t < 0) {
        text_mid(VIEW_W / 2, 104, MIDDLE, "No score", 31 | BOLD, TEXT);
        text_mid(VIEW_W / 2, 138, MIDDLE, "There weren't enough answers", 17, TEXT);
    } else {
        db_text(round(t * 10) / 10 * (ts.m->sign ? ts.m->sign : 1), th, sizeof th);
        if (ts.m->kind == MODE_PEAKDIP) snprintf(th, sizeof th, "\xc2\xb1%.1f dB", round(t * 10) / 10);
        if (words) snprintf(th, sizeof th, "%.1f dB", round(t * 10) / 10); /* boosts and cuts */
        snprintf(line, sizeof line, done == STAIR_FLOOR ? "%s or less" : done == STAIR_CAP ? "Over %s" : "%s", th);
        text_mid(VIEW_W / 2, 104, MIDDLE, line, 31 | BOLD, TEXT);
        snprintf(line, sizeof line, done == STAIR_FLOOR ? "You heard even the smallest change, %s"
                                    : done == STAIR_CAP ? "Changes of %s were still too small to hear"
                                                        : "You heard changes down to %s", th);
        text_mid(VIEW_W / 2, 138, MIDDLE, line, 17, TEXT);
    }
    int n = snprintf(line, sizeof line, "%d trial%s", ts.st.trials, ts.st.trials == 1 ? "" : "s");
    if (ts.st.trials_late)
        snprintf(line + n, sizeof line - (size_t)n, " \xc2\xb7 %d%% right once it settled", (int)lround(100.0 * ts.st.right_late / ts.st.trials_late));
    const char *why = t < 0               ? "" /* no score to say anything of */
                      : done == STAIR_FLOOR   ? words ? "You heard them all: try more words" : "You heard them all: try a finer level"
                      : done == STAIR_CAP   ? words ? "Try fewer words" : "Try pink noise or fewer bands"
                      : done == STAIR_LONG  ? "Stopped at the trial limit"
                      : done == STAIR_GOING ? "You ended early, so this score is rough"
                                            : "";
    text_mid(VIEW_W / 2, y, MIDDLE, line, 17, TEXT);
    if (*why) text_mid(VIEW_W / 2, y += 22, MIDDLE, why, 17, TEXT);
    if (ts.catches) {
        snprintf(line, sizeof line, "You spotted %d of %d no-change trials", ts.spotted, ts.catches);
        text_mid(VIEW_W / 2, y += 22, MIDDLE, line, 17, TEXT);
        if (ts.catches >= 2 && 2 * ts.spotted < ts.catches)
            text_mid(VIEW_W / 2, y += 22, MIDDLE, "Hear no difference? Answer No change", 17, TEXT);
    }
    snprintf(line, sizeof line, "Played: %s", ts.song_name);
    text_mid(VIEW_W / 2, y + 22, MIDDLE, text_fit(line, 17, WIDE - 32, played, sizeof played), 17, TEXT);
    key_line("run again", "leave");
}

static void draw(void) {
    fill(0, 0, VIEW_W, VIEW_H, BG);
    if (ts.menu) {
        menu_draw(ts.m->title, !ts.playing, ts.playing ? ts.song_name : ts.note, MENU_ROW, MENU, ts.msel, &ts.vol);
    } else if (ts.state == T_RESULT) {
        draw_result();
    } else if (ts.state == T_NOTHING) {
        fail_page(ts.m->title, "Can't play", ts.note, ts.st.trials ? SEE_RESULT : "Leave");
    } else {
        draw_trial();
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
        if (ts.st.done) end_run("ended"); /* the run's last answer is given: no more questions */
        else if (next_excerpt()) new_trial(); /* the trial asked again, on the new excerpt */
        ts.dirty = 1;
        break;
    case M_END: ts.menu = 0, end_run("ended early"); break;
    }
}

/* Nothing to play: the answers there were still have their result to show */
static void leave_nothing(void) {
    if (ts.st.trials) end_run("ended early");
    else run_quit = 1;
}

static void centre(void) {
    if (ts.menu) return menu_pick();
    if (ts.state == T_QUESTION) return answer();
    if (ts.state == T_NOTHING) return leave_nothing();
    if (ts.state == T_FEEDBACK) {
        if (ts.st.done) end_run("ended");
        else new_trial();
    } else if (ts.state == T_RESULT && (ts.src.ex.lr || next_excerpt())) {
        run_start();
    }
}

static void input(const event_t *e) {
    if (vol_event(&ts.vol, e)) {
        ts.dirty = 1;
    } else if (ts.rest) { /* the break reminder: Centre goes on, Return leaves */
        if (e->kind == 'k' && e->act == 'u' && e->a == KEY_CENTRE) ts.rest = 0, play_pause(0), ts.dirty = 1;
        if (e->kind == 'k' && e->act == 'u' && e->a == KEY_RETURN) run_quit = 1;
    } else if (e->kind == 'w') {
        int n = wheel_steps(e->a);
        if (!n) return;
        if (ts.menu) {
            int s = ts.msel + n;
            ts.msel = s < 0 ? 0 : s >= MENU ? MENU - 1 : s, ts.dirty = 1;
        } else if (ts.state == T_QUESTION) {
            ts.sel = choice_step(ts.m, ts.sel, n, ts.nchoice), ts.dirty = 1;
        }
    } else if (e->kind == 'k' && e->act == 'u') { /* on the release, as Q2 Pod asks */
        switch (e->a) {
        case KEY_PLAY:
            if (ts.playing && !ts.menu && (ts.state == T_QUESTION || ts.state == T_FEEDBACK))
                ts.b = !ts.b, play_side(ts.b), ts.dirty = 1;
            break;
        case KEY_CENTRE: centre(); break;
        case KEY_RETURN:
            if (ts.state == T_QUESTION || ts.state == T_FEEDBACK) menu_open(!ts.menu);
            else if (ts.state == T_NOTHING) leave_nothing();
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
    if (!sound) nothing("Q2 Pod didn't hand over the sound. Update Q2 Pod");
    else if (help_first(help_key(ts.m)) && next_excerpt()) run_start(), vol_init(&ts.vol);
    run_drain(&ts.vol);
    ts.dirty = 1;
    long long last = mono_ms();
    while (!run_quit) {
        event_t e;
        int boxed = vol_boxed(&ts.vol);
        if (ts.dirty || boxed) draw();
        if (screen_wait(boxed ? 100 : 1000, &e)) input(&e), last = mono_ms();
        if (ts.playing && out_watch("train", &ts.vol)) ts.dirty = 1;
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
