/* Adapted from q2-attune v1.2.1 (src/calibrate.c). */
/* Calibrate: the full-screen listening test Q2 Pod runs for the page's Calibrate row ($Q2_URI
 * "calibrate"). It pauses Pod's music and takes the sound, and plays nothing
 * until asked: on the first screen Play/Pause (or the row) plays the 1 kHz reference, for setting
 * the volume with < and >; in the test each comparison, a reference then a test band, plays once
 * by itself (Play/Pause plays it again), and > says the test was louder, < quieter, Centre the
 * same. Each comparison starts clearly louder or quieter and closes in from both sides, its match
 * the middle of where "louder" and "quieter" stop (calib.c), the comparisons interleaved: each
 * band against its neighbour, and a few against 1 kHz. Return opens a menu to resume, start over
 * or leave; a test left halfway, also by an output that is lost, can go on until the Q2 restarts. At the end the bands' matches are solved from every comparison, fitted and saved, and the
 * result shows with its Strength, compared with the calibration before, and can be applied to Pod's EQ
 * from there. The sound goes back as it closes, the music paused where it was. */
#include "calib.h"
#include "earlab.h"
#include "eq.h"
#include "output.h"
#include "preview.h"
#include "profile.h"
#include "run.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define IDLE_MS (10 * 60000) /* untouched this long, Calibrate leaves */
#define TOAST_MS 2500
#define AUTO_MS 500    /* after an answer, the next comparison plays by itself this much later */

enum { ST_INTRO, ST_TEST, ST_MENU, ST_RESULT, ST_FAIL };
enum { I_REF, I_START, I_GO_ON, INTRO }; /* I_GO_ON: only with a test left halfway, and then chosen first */
enum { M_RESUME, M_RESTART, M_LEAVE, MENU };
enum { R_STRENGTH, R_APPLY, R_DONE, R_DISCARD, RESULT };

static tones_t tones;
static struct {
    int st, dirty, sel, taken, sounding, strength_changed;
    prof_t profile;        /* the one it is for */
    vol_t vol;
    int discarded, warned; /* discarded: Discard took it, never saved again; warned: Done or Return said
                            * it isn't saved, the next press tries again and leaves */
    session_t session;
    int rest;              /* the break reminder is up, before the next comparison */
    heard_at_t at;         /* how that one was heard */
    int left_off;          /* session is one left halfway, to go on with */
    int heard;             /* the pair has played to its end since the band was set */
    int kind;              /* what was asked last (T_), and when */
    long long asked;
    int latency;           /* and how much later it is heard, ms */
    long long auto_at;     /* when the next comparison plays by itself; 0 none */
    calib_t res, prev;
    int have_prev, was_reset; /* was_reset: none in use, though there was one */
    eq_t apply;            /* the result's Apply to Pod's EQ */
    int sent, on_pod;      /* the strengths in the Apply out, and in the one Pod took last; -1 none, or unknown */
    int maybe_on_pod;      /* an Apply of this calibration reached Pod, or may have */
    int leaving;           /* Done or Return with an Apply out: its answer first, which then leaves or says what
                            * went wrong */
    char note[160], toast[200];
    long long toast_until;
} cs;

static void toast(const char *msg) {
    snprintf(cs.toast, sizeof cs.toast, "%s", msg);
    cs.toast_until = mono_ms() + TOAST_MS + 50 * (strlen(msg) > 40 ? (long long)strlen(msg) - 40 : 0), cs.dirty = 1;
}

/* why the calibration isn't on the card: the card is full, or it couldn't be written */
static const char *unsaved_msg(void) {
    return card_full() ? "Not saved: the card is full" : "Not saved: couldn't write to the card";
}

/* ---- The sound ----------------------------------------------------------------------------- */

static void input(const event_t *event);

/* No more tones. Pod gets the sound back as the run ends (run_end), not before: from then on < and > are its
 * player's, and one more press of the last answer would skip a track. */
static void sound_end(void) {
    if (cs.sounding) preview_stop(); /* first: a tone still playing would jump to the music's volume */
    cs.sounding = 0;
    vol_back(&cs.vol, "calibrate"); /* so the music doesn't come back at the level set for the tones */
}

/* the tones on the sound run_begin took */
static int tones_begin(int sound) {
    if (!sound) return snprintf(cs.note, sizeof cs.note, "Q2 Pod kept the sound"), 0;
    tones.ref = tone_burst(CAL_REF_HZ);
    if (!tones.ref) return snprintf(cs.note, sizeof cs.note, "Out of memory"), 0;
    if (!tones_start(&tones))
        return snprintf(cs.note, sizeof cs.note, "%s", *preview_error() ? preview_error() : "The sound couldn't start"), 0;
    cs.sounding = 1;
    vol_init(&cs.vol);
    return 1;
}

/* The output failed, and again when it was asked for anew. The test waits in its menu, its answers kept; its
 * volume too, for the tones to come back at. */
static void sound_lost(void) {
    snprintf(cs.note, sizeof cs.note, "%s", preview_error());
    LOG("calibrate: %s", cs.note);
    preview_stop(), cs.sounding = 0, cs.rest = 0, cs.dirty = 1;
    if (cs.st == ST_TEST || cs.st == ST_MENU) cs.st = ST_MENU, cs.sel = M_RESUME, cs.auto_at = 0, cs.kind = 0, cs.heard = 0;
    else cs.st = ST_FAIL;
}

/* Resume: 1 when there is sound, tried again when it was lost */
static int sound_again(void) {
    if (cs.sounding) return 1;
    fill(0, 0, VIEW_W, VIEW_H, BG), header("Calibrate", "Starting\xe2\x80\xa6", 0), screen_show();
    cs.sounding = tones_start(&tones);
    run_drain(&cs.vol);
    if (!cs.sounding) toast(*preview_error() ? preview_error() : "The sound couldn't start");
    return cs.sounding;
}

/* the test bands' bursts, made once */
static int bands_make(void) {
    for (int i = 0; i < CAL_BANDS; ++i)
        if (!tones.test[i] && !(tones.test[i] = tone_burst(CAL_FC[i]))) return 0;
    return 1;
}

static void play(int kind) {
    if (!cs.sounding) return;
    if (kind == T_PAIR) {
        const cmp_t *pair = &CAL_CMP[cs.session.cur];
        tones.band = pair->test, tones.against = pair->against + 1, tones.level = (float)cs.session.c[cs.session.cur].level;
    }
    tones.kind = kind, tones.quiet = 0;
    __atomic_fetch_add(&tones.req, 1, __ATOMIC_RELEASE); /* last: the output thread takes the ask with what it needs set */
    cs.kind = kind, cs.asked = mono_ms(), cs.latency = out_latency(), cs.dirty = 1;
}

/* where the sound asked last is at the ear (P_), and the ms until that changes */
static int phase(int *next) { return tones_phase(cs.kind, mono_ms() - cs.asked - cs.latency, next); }
static int in_phase(int wanted) { return phase(&(int){ 0 }) == wanted; }
static int playing(void) { return !in_phase(P_OVER); }

/* ---- The session --------------------------------------------------------------------------- */

static void session_begin(int go_on) {
    if (!go_on) session_init(&cs.session, (unsigned)time(0) ^ (unsigned)getpid() << 16);
    /* at the volume its answers were given at, unless another output is on or one was just chosen */
    if (go_on && cs.vol.level >= 0 && cs.vol.level == cs.vol.start && cs.at.volume >= 0 && cs.at.volume != cs.vol.level &&
        !strcmp(cs.at.output, out_name()))
        LOG("calibrate: the volume from %d to %d, the test's", cs.vol.level, cs.at.volume), vol_set(&cs.vol, cs.at.volume);
    session_forget(), cs.left_off = 0;
    cs.heard = 0, cs.kind = 0, tones.quiet = 0;
    cs.st = ST_TEST, cs.dirty = 1;
    cs.auto_at = mono_ms() + AUTO_MS; /* the first one too */
    LOG("calibrate: session %s after %d answers", go_on ? "goes on" : "started", cs.session.answers);
}

static void finish(void) {
    sound_end();
    memset(&cs.res, 0, sizeof cs.res);
    cs.have_prev = calib_load(&cs.prev);
    cs.res.have = 1;
    cs.res.strength = cs.have_prev && cs.prev.strength ? cs.prev.strength : 50; /* 0%: a new one would do nothing */
    calib_t reset;
    cs.was_reset = !cs.have_prev && calib_load_prev(&reset);
    double diffs[CAL_CMPS];
    for (int pair = 0; pair < CAL_CMPS; ++pair) {
        const edges_t *edges = &cs.session.c[pair];
        char match[32] = "no difference heard";
        diffs[pair] = session_diff(&cs.session, pair);
        if (!isnan(diffs[pair])) snprintf(match, sizeof match, "%g dB%s", diffs[pair], edges->lost ? ", not heard" : "");
        LOG("calibrate: %s against %s: %d answers: %s", CAL_NAME[CAL_CMP[pair].test],
            CAL_CMP[pair].against < 0 ? "1 kHz" : CAL_NAME[CAL_CMP[pair].against], edges->trials, match);
    }
    cs.res.unheard = session_unheard(&cs.session);
    session_solve(diffs, cs.res.unheard, cs.res.match);
    for (int i = 0; i < CAL_BANDS; ++i)
        if (cs.res.unheard >> i & 1) LOG("calibrate: %s couldn't be judged: left as it is", CAL_NAME[i]);
    char line[200];
    size_t len = 0;
    for (int i = 0; i < CAL_BANDS; ++i) {
        cs.res.match[i] = fmax(CAL_MIN, fmin(CAL_MAX, round(cs.res.match[i] * 10) / 10));
        len += (size_t)snprintf(line + len, sizeof line - len, " %g", cs.res.match[i]);
    }
    LOG("calibrate: matches against 1 kHz:%s", line);
    calib_fit(&cs.res);
    len = 0;
    for (int i = 0; i < CAL_BANDS; ++i) len += (size_t)snprintf(line + len, sizeof line - len, " %g", cs.res.corr[i]);
    LOG("calibrate: %d answers; correction%s; %d filters, largest miss %.2f dB", cs.session.answers, line, cs.res.nf,
        cs.res.err);
    if (cs.have_prev) LOG("calibrate: within %.1f dB of the one before", calib_diff(&cs.res, &cs.prev));
    if (!calib_save(&cs.res, 1)) toast(unsaved_msg());
    run_drain(&cs.vol); /* another press of the last answer isn't one for the result */
    cs.st = ST_RESULT, cs.sel = R_STRENGTH, cs.taken = 0, cs.dirty = 1;
}

/* ---- Drawing ------------------------------------------------------------------------------- */

static void para(int y, const char *const *lines, int count, int px, pix rgb) {
    for (int i = 0; i < count; ++i) centred(y + i * (px + 6), lines[i], px, rgb, 340);
}

static void light(int x, int y, const char *label, int on) {
    int width = 140;
    fill(x, y, width, 40, on ? ACCENT : SEL);
    text_at(x + (width - text_w(label, 18)) / 2, y + 10, label, 18, on ? ON_ACCENT : HINT);
}

static void draw_intro(void) {
    static const char *const WHAT[] = {
        "A listening test for the IEMs you're wearing.",
        "You hear a reference and a test sound: say if",
        "the test was louder, quieter or the same. 5 min.",
    };
    static const char *const HOW[] = {
        "Sit somewhere quiet, IEMs seated as usual.",
        "Play the reference and set a comfortable",
        "volume with < and >. Not a hearing test.",
    };
    char forwho[PROFILE_NAME + 16];
    snprintf(forwho, sizeof forwho, "For %s", cs.profile.name);
    header("Calibrate", forwho, 0);
    para(48, WHAT, 3, 16, TEXT);
    para(118, HOW, 3, 16, HINT);
    if (cs.sounding) {
        int on = in_phase(P_REF);
        list_row(196, cs.sel == I_REF, on, "Play the reference", on ? "Playing" : "", 0);
        list_row(196 + ROW_H, cs.sel == I_START, 0, "Start the test", "", 0);
        if (cs.left_off) {
            char done[24];
            snprintf(done, sizeof done, "%d%% done", (int)(session_progress(&cs.session) * 100));
            list_row(196 + 2 * ROW_H, cs.sel == I_GO_ON, 0, "Go on with the last test", done, 0);
        }
    }
    footer(cs.sounding ? "Play: reference \xc2\xb7 < >: volume \xc2\xb7 Return: leave" : "Return: leave");
}

static void option(int x, int width, const char *key, const char *label) {
    pix color = cs.heard ? TEXT : DIM; /* not yet: grey, still readable */
    text_at(x + (width - text_w(label, 17)) / 2, 206, label, 17, color);
    text_at(x + (width - text_w(key, 15)) / 2, 228, key, 15, cs.heard ? HINT : DIM);
}

static void draw_test(void) {
    char sub[64], vs[64];
    const cmp_t *pair = &CAL_CMP[cs.session.cur];
    snprintf(sub, sizeof sub, "%d%% done", (int)(session_progress(&cs.session) * 100));
    header("Calibrate", sub, 0);
    centred(48, CAL_NAME[pair->test], 30, TEXT, 300);
    snprintf(vs, sizeof vs, "against %s", pair->against < 0 ? "1 kHz" : CAL_NAME[pair->against]);
    centred(84, vs, 15, HINT, 300);
    light(VIEW_W / 2 - 148, 108, "Reference", in_phase(P_REF));
    light(VIEW_W / 2 + 8, 108, "Test", in_phase(P_TEST));
    centred(162, "How was the test?", 17, TEXT, 300);
    option(40, 100, "<", "Quieter");
    option(VIEW_W / 2 - 50, 100, "Centre", "Same");
    option(VIEW_W - 140, 100, ">", "Louder");
    int x0 = 60, width = VIEW_W - 120;
    fill(x0, 258, width, 5, SEL);
    fill(x0, 258, (int)(width * session_progress(&cs.session)), 5, ACCENT);
    footer(cs.heard || cs.auto_at || playing() ? "Play: again \xc2\xb7 Return: menu" : "Play: hear them \xc2\xb7 Return: menu");
}

static void draw_menu(void) {
    static const char *const NAME[] = { "Resume", "Start over", "Leave, to go on later" };
    header("Calibrate", cs.sounding ? "Paused" : cs.note, !cs.sounding);
    for (int i = 0; i < MENU; ++i) list_row(ROW_Y - 40 + i * ROW_H, i == cs.sel, 0, NAME[i], 0, 0);
    if (cs.sounding && cs.vol.level >= 0) centred(ROW_Y - 40 + MENU * ROW_H + 12, "< and >: volume", 15, HINT, 290);
    footer("Centre: choose \xc2\xb7 Return: resume");
}

static void draw_result(void) {
    char sub[96], val[16];
    preset_t preset = { 0 };
    double hz[CAL_BANDS], db[CAL_BANDS];
    int left = __builtin_popcount(cs.res.unheard);
    if (left == CAL_BANDS)
        snprintf(sub, sizeof sub, "No differences heard: nothing to correct");
    else if (left > 3)
        snprintf(sub, sizeof sub, "%d bands not judged: left as they are", left);
    else if (left) { /* "12.5 kHz not judged: left as it is"; with more, their names */
        size_t len = 0;
        for (int i = 0; i < CAL_BANDS; ++i)
            if (cs.res.unheard >> i & 1)
                len += (size_t)snprintf(sub + len, sizeof sub - len, "%s%.*s", len ? ", " : "",
                                      (int)strcspn(CAL_NAME[i], " "), CAL_NAME[i]);
        snprintf(sub + len, sizeof sub - len, " kHz not judged: left as %s", left > 1 ? "they are" : "it is");
    } else if (cs.have_prev)
        snprintf(sub, sizeof sub, "Within %.1f dB of the calibration before", calib_diff(&cs.res, &cs.prev));
    else
        snprintf(sub, sizeof sub, "%s", cs.was_reset ? "No calibration was in use" : "Your first calibration");
    header("Calibrated", sub, 0);
    calib_bands(&cs.res, cs.res.strength, &preset, 0);
    for (int i = 0; i < CAL_BANDS; ++i) hz[i] = CAL_FC[i], db[i] = cs.res.corr[i] * cs.res.strength / 100;
    curve(&preset, 48000, 0, hz, db, CAL_BANDS);
    bar_t bar = { 0, 100, 0, cs.res.strength };
    snprintf(val, sizeof val, "%d%%", cs.res.strength);
    list_row(ROW_Y, cs.sel == R_STRENGTH, cs.taken, "Strength", val, &bar);
    list_row(ROW_Y + R_APPLY * ROW_H, cs.sel == R_APPLY, 0, "Apply to Pod's EQ",
             cs.apply.state == EQ_WAITING ? "Applying\xe2\x80\xa6" : 0, 0);
    list_row(ROW_Y + R_DONE * ROW_H, cs.sel == R_DONE, 0, "Done", 0, 0);
    list_row(ROW_Y + R_DISCARD * ROW_H, cs.sel == R_DISCARD, 0, "Discard this calibration", 0, 0);
    static const char *const SAVED[] = { "Saved, but not on Pod's EQ yet.", "Apply puts it there, with your sliders." };
    static const char *const MAYBE[] = { "Saved. Q2 Pod didn't answer Apply:", "apply again to be sure." };
    static const char *const ON[] = { "On Pod's EQ now,", "with your sliders." };
    const char *const UNSAVED[] = { unsaved_msg(), "Done tries again." };
    if (cs.discarded) return footer("Return: leave");
    para(ROW_Y + RESULT * ROW_H + 8, !cs.res.saved || (cs.strength_changed && !cs.taken) ? UNSAVED : cs.on_pod == cs.res.strength ? ON : cs.maybe_on_pod && cs.on_pod < 0 ? MAYBE : SAVED, 2, 15, HINT);
    footer(cs.taken ? "Wheel: adjust \xc2\xb7 Centre: done" : "Centre: choose \xc2\xb7 Return: done");
}

static void draw(void) {
    fill(0, 0, VIEW_W, VIEW_H, BG);
    switch (cs.st) {
    case ST_INTRO: draw_intro(); break;
    case ST_TEST: draw_test(); break;
    case ST_MENU: draw_menu(); break;
    case ST_RESULT: draw_result(); break;
    default: header("Calibrate", 0, 0), note_draw(150, cs.note), footer("Return: leave");
    }
    vol_draw(&cs.vol);
    if (cs.rest) break_draw();
    else if (cs.toast[0]) popup(cs.toast);
    screen_show();
    cs.dirty = 0;
}

/* ---- Input --------------------------------------------------------------------------------- */

/* The calibration at its strength when that changed, or when it isn't on the card yet (a fresh save
 * retried); never one Discard took. */
static void strength_save(void) {
    if (cs.discarded || !(cs.strength_changed || !cs.res.saved)) return;
    if (calib_save(&cs.res, 0)) cs.strength_changed = cs.warned = 0, cs.dirty = 1;
    else toast(unsaved_msg());
}

/* Done or Return on the result: a calibration, or its strength, not on the card is said first; the next
 * press tries again, then leaves whatever the outcome */
static void leave_result(void) {
    strength_save();
    if ((cs.res.saved && !cs.strength_changed) || cs.warned) {
        if (cs.apply.state == EQ_WAITING && !cs.leaving) cs.leaving = 1, toast("Applying\xe2\x80\xa6");
        else run_quit = 1;
    } else {
        char message[160];
        snprintf(message, sizeof message, "%s\nPress again to leave without it", unsaved_msg());
        toast(message), cs.warned = 1;
    }
}

/* The one before back in use. An Apply not sent yet isn't sent. Pod's EQ isn't touched: when it has, or may
 * have, the one discarded, that is said first, and any key then leaves. */
static void discard(void) {
    if (!calib_discard(&cs.res)) return toast(write_error());
    cs.discarded = 1;
    eq_cancel(&cs.apply);
    if (cs.maybe_on_pod || cs.apply.state == EQ_WAITING)
        toast("Discarded, but still on Pod's EQ\nUse Apply in Tuning to change that");
    else run_quit = 1;
}

/* Apply: the calibration at its strength, then the profile's Tuning sliders, as the page's
 * Apply sends; Q2 Pod's answer comes in the run's loop. */
static void apply(void) {
    char text[4096];
    double values[SLIDERS];
    if (cs.apply.state == EQ_WAITING) return;
    strength_save();
    if (profile_unread()) return toast(UNREAD_MSG "\nNothing was applied");
    tuning_load(values);
    if (!profile_text(&cs.res, values, text, sizeof text) || !eq_apply(&cs.apply, text)) toast("Couldn't ask Q2 Pod");
    else {
        LOG("calibrate: applying at %d%%", cs.res.strength);
        cs.sent = cs.res.strength;
    }
}

static void answer(int ans) {
    static const char *const SAID[] = { "quieter", "same", "louder" };
    if (cs.auto_at) return; /* the last answer pressed twice: the next comparison is about to play */
    if (!cs.heard) return toast(playing() ? "Wait for the test sound" : "Press Play/Pause to hear them first");
    int pair = cs.session.cur;
    double level = cs.session.c[pair].level;
    int done = session_answer(&cs.session, ans);
    LOG("calibrate: %s against %s at %g dB: %s", CAL_NAME[CAL_CMP[pair].test],
        CAL_CMP[pair].against < 0 ? "1 kHz" : CAL_NAME[CAL_CMP[pair].against], level, SAID[ans]);
    cs.heard = 0, cs.kind = 0, tones.quiet = 1; /* one played again goes on no longer */
    if (done) finish();
    else cs.auto_at = mono_ms() + AUTO_MS;
    cs.dirty = 1;
}

static void back(void);

static void centre(void) {
    switch (cs.st) {
    case ST_INTRO:
        if (!cs.sounding) break;
        if (cs.sel == I_REF) {
            play(T_REF);
            break;
        }
        if (card_full() || !calib_writable()) { /* five minutes of answers that couldn't be saved: not started */
            toast(card_full() ? "The card is full: free some space first" : "Couldn't write to the card: the result couldn't be saved");
            LOG("calibrate: not started: %s", write_error());
            break;
        }
        fill(0, 0, VIEW_W, VIEW_H, BG), header("Calibrate", "Preparing\xe2\x80\xa6", 0), screen_show();
        if (!bands_make()) {
            snprintf(cs.note, sizeof cs.note, "Out of memory"), cs.st = ST_FAIL, sound_end();
            break;
        }
        run_drain(&cs.vol); /* pressed while it was preparing */
        session_begin(cs.sel == I_GO_ON);
        break;
    case ST_TEST:
        answer(ANS_SAME);
        break;
    case ST_MENU:
        if (cs.sel == M_RESUME) back();
        else if (cs.sel == M_RESTART) {
            if (sound_again()) LOG("calibrate: started over"), session_begin(0);
        }
        else LOG("calibrate: left after %d answers", cs.session.answers), run_quit = 1;
        break;
    case ST_RESULT:
        if (cs.sel == R_STRENGTH) {
            if (cs.taken) strength_save();
            cs.taken = !cs.taken;
        } else if (cs.sel == R_APPLY)
            apply();
        else if (cs.sel == R_DONE)
            leave_result();
        else
            discard();
        break;
    }
    cs.dirty = 1;
}

static void back(void) {
    switch (cs.st) {
    case ST_TEST: cs.st = ST_MENU, cs.sel = M_RESUME, tones.quiet = 1, cs.kind = 0, cs.heard = 0, cs.auto_at = 0; break;
    case ST_MENU:
        if (sound_again()) cs.st = ST_TEST;
        break;
    case ST_RESULT:
        if (cs.taken) cs.taken = 0, strength_save();
        else leave_result();
        break;
    default: run_quit = 1;
    }
    cs.dirty = 1;
}

static void wheel(int steps) {
    int rows = cs.st == ST_INTRO ? INTRO - !cs.left_off : cs.st == ST_MENU ? MENU : cs.st == ST_RESULT ? RESULT : 0;
    if (cs.st == ST_RESULT && cs.taken) {
        int strength = cs.res.strength + steps * STRENGTH_STEP;
        strength = strength < 0 ? 0 : strength > 100 ? 100 : strength;
        if (strength != cs.res.strength) cs.res.strength = strength, cs.strength_changed = 1;
    } else if (rows)
        cs.sel = cs.sel + steps < 0 ? 0 : cs.sel + steps >= rows ? rows - 1 : cs.sel + steps;
    cs.dirty = 1;
}

static void input(const event_t *event) {
    if (vol_event(&cs.vol, event)) {
        cs.dirty = 1;
        return;
    }
    if (cs.rest) { /* Centre goes on, Return leaves: the answers are kept to go on with */
        if (event->kind != 'k' || event->act != 'u') return;
        if (event->a == KEY_CENTRE) cs.rest = 0, cs.dirty = 1, play(T_PAIR);
        if (event->a == KEY_RETURN) run_quit = 1;
        return;
    }
    if (event->kind == 'w' || (event->kind == 'k' && event->act == 'u' && event->a != KEY_RETURN && event->a != KEY_CENTRE))
        cs.leaving = 0;
    if (cs.discarded) {
        if (event->kind == 'k' && event->act == 'u') run_quit = 1;
    } else if (event->kind == 'w') {
        int steps = wheel_steps(event->a);
        if (steps) wheel(steps);
    } else if (event->kind == 'k' && event->act == 'u') { /* on the release, as Q2 Pod asks */
        switch (event->a) {
        case KEY_CENTRE: centre(); break;
        case KEY_RETURN: back(); break;
        case KEY_PLAY:
            if (cs.st == ST_TEST && !playing()) cs.auto_at = 0, play(T_PAIR);
            else if (cs.st == ST_INTRO && cs.sounding && !playing()) play(T_REF);
            break;
        case KEY_PREV:
        case KEY_NEXT:
            if ((cs.st == ST_INTRO || cs.st == ST_MENU) && cs.sounding) vol_step(&cs.vol, event->a == KEY_NEXT ? 1 : -1), cs.dirty = 1;
            else if (cs.st == ST_TEST) answer(event->a == KEY_NEXT ? ANS_LOUDER : ANS_QUIETER);
            break;
        }
    }
}

/* ---- The run ------------------------------------------------------------------------------- */

static void applied(void) {
    char message[200];
    int st = eq_poll(&cs.apply);
    if (cs.discarded || st == EQ_WAITING) return; /* discarded: its own message is up, the last one */
    if (st == EQ_OK) cs.on_pod = cs.sent, cs.maybe_on_pod = 1; /* the Strength may have moved on since */
    if (st == EQ_TIMEOUT && !cs.apply.get) cs.on_pod = -1, cs.maybe_on_pod = 1; /* it may have it all the same */
    if (cs.leaving && st == EQ_OK) run_quit = 1;
    cs.leaving = 0;
    eq_outcome(&cs.apply, cs.profile.name, cs.res.saved && !cs.strength_changed ? 0 : unsaved_msg(), message, sizeof message);
    toast(message);
}

int calibrate_main(int argc, char **argv) {
    int sound;
    memset(&cs, 0, sizeof cs);
    cs.vol.level = cs.vol.start = -1, cs.on_pod = -1, tones.band = -1;
    if (!run_begin("calibrate", argc, argv, &sound)) return 1;
    profile_active(&cs.profile);
    cs.st = tones_begin(sound) ? ST_INTRO : ST_FAIL;
    if (cs.st == ST_FAIL) LOG("calibrate: %s", cs.note);
    if ((cs.left_off = session_kept(&cs.session, &cs.at))) cs.sel = I_GO_ON;
    run_drain(&cs.vol);
    cs.dirty = 1;
    long long last = mono_ms();
    int drawn = P_OVER, boxed = 0; /* the phase and the volume box as last drawn */
    while (!run_quit) {
        event_t event;
        if (cs.auto_at && mono_ms() >= cs.auto_at) {
            cs.auto_at = 0;
            if (cs.st == ST_TEST && !playing() && !cs.rest) {
                if (cs.sounding && break_due()) cs.rest = cs.dirty = 1;
                else play(T_PAIR);
            }
        }
        if (cs.st == ST_TEST && cs.kind == T_PAIR && !cs.heard && !playing()) cs.heard = 1, cs.dirty = 1;
        int next, at = phase(&next), box = mono_ms() < cs.vol.until;
        if (cs.dirty || at != drawn || box != boxed) draw(), drawn = at, boxed = box;
        at = phase(&next); /* again: drawing takes a while */
        int wait = cs.toast[0] || cs.apply.state == EQ_WAITING ? 100 : 1000;
        if (at != drawn) wait = 1;
        else if (next > 0) wait = (int)fmin(wait, next);
        if (box) wait = (int)fmax(1, fmin(wait, cs.vol.until - mono_ms()));
        if (cs.auto_at) wait = (int)fmax(1, fmin(wait, cs.auto_at - mono_ms()));
        if (screen_wait(wait, &event)) input(&event), last = mono_ms();
        if (cs.apply.state == EQ_WAITING) applied();
        if (cs.sounding && out_watch("calibrate")) { /* what was playing was cut: again */
            cs.dirty = 1;
            if (cs.st == ST_TEST) cs.heard = 0, cs.kind = 0, tones.quiet = 1, cs.auto_at = mono_ms() + AUTO_MS;
        }
        if (cs.sounding && playing()) break_tick();
        if (cs.toast[0] && mono_ms() > cs.toast_until) cs.toast[0] = 0, cs.dirty = 1, run_quit |= cs.discarded;
        if (cs.sounding && *preview_error()) sound_lost();
        if (mono_ms() - last > IDLE_MS) LOG("calibrate: idle, leaving"), run_quit = 1;
    }
    if (cs.st == ST_RESULT) strength_save();
    if ((cs.st == ST_TEST || cs.st == ST_MENU) && cs.session.answers) {
        heard_at_t at = { cs.vol.level, "" };
        snprintf(at.output, sizeof at.output, "%s", out_name());
        session_keep(&cs.session, &at);
    }
    sound_end();
    eq_finish(&cs.apply);
    free(cs.apply.text), free(cs.apply.pending);
    free(tones.ref);
    for (int i = 0; i < CAL_BANDS; ++i) free(tones.test[i]);
    run_end("calibrate");
    return 0;
}
