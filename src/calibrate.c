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
    int discarding;        /* Discard's question is up: Centre again is a yes, anything else a no */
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
    cs.discarding = 0; /* its question makes way */
    snprintf(cs.toast, sizeof cs.toast, "%s", msg);
    cs.toast_until = mono_ms() + TOAST_MS + 50 * (strlen(msg) > 40 ? (long long)strlen(msg) - 40 : 0), cs.dirty = 1;
}

/* why the calibration isn't on the card: the card is full, or it couldn't be written */
static const char *unsaved_msg(void) {
    return card_full() ? "Not saved: the card is full" : "Not saved: couldn't write to the card";
}

/* ---- The sound ----------------------------------------------------------------------------- */

static void draw_busy(const char *what);

/* No more tones. Pod gets the sound back as the run ends (run_end), not before: from then on < and > are its
 * player's, and one more press of the last answer would skip a track. */
static void sound_end(void) {
    if (cs.sounding) preview_stop(); /* first: a tone still playing would jump to the music's volume */
    cs.sounding = 0;
    vol_back(&cs.vol, "calibrate"); /* so the music doesn't come back at the level set for the tones */
}

/* the tones on the sound run_begin took */
static int tones_begin(int sound) {
    if (!sound) return snprintf(cs.note, sizeof cs.note, "Q2 Pod didn't hand over the sound"), 0;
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
    draw_busy("Starting\xe2\x80\xa6");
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

static void draw_busy(const char *what) {
    fill(0, 0, VIEW_W, VIEW_H, BG), page_title("Calibrate", 0);
    text_mid(VIEW_W / 2, VIEW_H / 2, MIDDLE, what, 17, TEXT), screen_show();
}

static const char *done_text(char *out, size_t room) {
    snprintf(out, room, "%d%% done", (int)(session_progress(&cs.session) * 100));
    return out;
}

static void progress_bar(int cy) {
    bar_t bar = { 0, 1, 0, session_progress(&cs.session) };
    value_bar(TEXT_X + 12, cy, WIDE - 56, 4, 0, &bar);
}

static void draw_intro(void) {
    char text[PROFILE_NAME + 16], fit[PROFILE_NAME + 24], done[24];
    int rows = INTRO - !cs.left_off, top = 297 - rows * 49;
    page_title("Calibrate", 0);
    snprintf(text, sizeof text, "For %s", cs.profile.name);
    int y = cs.left_off ? 48 : 58, gap = cs.left_off ? 1 : 10;
    text_mid(TEXT_X, y, LEFT, text_fit(text, 17 | BOLD, WIDE - 32, fit, sizeof fit), 17 | BOLD, TEXT);
    y = para(y + 22 + gap, "Say if the second sound is louder, quieter or the same as the first. About 5 minutes.");
    para(y + gap, "Find a quiet place, then set a comfortable volume with < and >. It's not a hearing test.");
    option_card(top, 43, cs.sel == I_REF, "Play the reference", in_phase(P_REF) ? "Playing" : 0);
    option_card(top + 49, 43, cs.sel == I_START, "Start the test", 0);
    if (cs.left_off) option_card(top + 98, 43, cs.sel == I_GO_ON, "Continue the last test", done_text(done, sizeof done));
}

static void draw_test(void) {
    static const char *const ANSWER[] = { "Quieter", "Same", "Louder" }, *const KEY[] = { "<", "Centre", ">" };
    enum { SOUND_W = 136, GAP_W = 9, ANSWER_W = (WIDE - 2 * GAP_W) / 3 };
    char text[64];
    const cmp_t *pair = &CAL_CMP[cs.session.cur];
    page_title("Calibrate", done_text(text, sizeof text));
    text_mid(VIEW_W / 2, 58, MIDDLE, CAL_NAME[pair->test], 31 | BOLD, TEXT);
    snprintf(text, sizeof text, "against %s", pair->against < 0 ? "1 kHz" : CAL_NAME[pair->against]);
    text_mid(VIEW_W / 2, 84, MIDDLE, text, 15, TEXT);
    for (int i = 0; i < 2; ++i) {
        int on = in_phase(i ? P_TEST : P_REF), x = VIEW_W / 2 + (i ? 7 : -7 - SOUND_W);
        if (on) round_rect((float)x, 101, SOUND_W, 38, 19, ACCENT);
        text_mid(x + SOUND_W / 2, 120, MIDDLE, i ? "Test" : "Reference", 17 | BOLD, on ? ON_ACCENT : TEXT);
    }
    progress_bar(159);
    text_mid(VIEW_W / 2, 193, MIDDLE, "How was the test?", 17, TEXT);
    for (int i = 0; i < 3; ++i) /* not yet: grey, still readable */
        key_card(EDGE + i * (ANSWER_W + GAP_W), 208, ANSWER_W, 60, ANSWER[i], KEY[i], cs.heard ? TEXT : DIM);
    text_mid(VIEW_W / 2, 284, MIDDLE,
             cs.heard || cs.auto_at || playing() ? "Play/Pause: hear again" : "Play/Pause: hear them", HINT_PX, TEXT);
}

static void draw_menu(void) {
    static const char *const NAME[] = { "Resume", "Start over", "Leave and finish later" };
    char done[24], why[2][160];
    int lines = cs.sounding ? 0 : wrap(cs.note, 15, WIDE - 56, why, 2);
    page_title("Calibrate", 0);
    text_mid(TEXT_X + 12, 55, LEFT, cs.sounding ? "Paused" : "No sound", 18 | BOLD, TEXT);
    text_mid(VIEW_W - TEXT_X - 12, 55, RIGHT, done_text(done, sizeof done), 15, TEXT);
    progress_bar(82);
    for (int i = 0; i < lines; ++i) text_mid(TEXT_X + 12, 103 + i * 18, LEFT, why[i], 15, TEXT);
    if (cs.sounding && cs.vol.level >= 0) text_mid(TEXT_X + 12, 109, LEFT, "< and >: volume", 15, TEXT);
    for (int i = 0; i < MENU; ++i) option_card(139 + i * 53, 47, i == cs.sel, NAME[i], 0);
}

/* What there is to know of the result, one line: not on the card, or what it is worth */
static void result_text(char *out, size_t room) {
    int left = __builtin_popcount(cs.res.unheard);
    if (!cs.discarded && (!cs.res.saved || (cs.strength_changed && !cs.taken))) snprintf(out, room, "%s", unsaved_msg());
    else if (left == CAL_BANDS) snprintf(out, room, "You heard no differences, so nothing to correct");
    else if (left > 3) snprintf(out, room, "Couldn't judge %d bands, so they're unchanged", left);
    else if (left) { /* "Couldn't judge 12.5 kHz, so it's unchanged"; with more, their names */
        size_t start = (size_t)snprintf(out, room, "Couldn't judge "), len = start;
        for (int i = 0; i < CAL_BANDS; ++i)
            if (cs.res.unheard >> i & 1)
                len += (size_t)snprintf(out + len, room - len, "%s%.*s", len > start ? ", " : "",
                                      (int)strcspn(CAL_NAME[i], " "), CAL_NAME[i]);
        snprintf(out + len, room - len, " kHz, so %s unchanged", left > 1 ? "they're" : "it's");
    } else if (cs.have_prev) snprintf(out, room, "Within %.1f dB of your last calibration", calib_diff(&cs.res, &cs.prev));
    else snprintf(out, room, "%s", cs.was_reset ? "No calibration was in use" : "Your first calibration");
}

static void draw_result(void) {
    char text[96], fit[100], val[16];
    preset_t preset = { 0 };
    double hz[CAL_BANDS], db[CAL_BANDS];
    bar_t bar = { 0, 100, 0, cs.res.strength };
    int half = (WIDE - 7) / 2;
    calib_bands(&cs.res, cs.res.strength, &preset, 0);
    for (int i = 0; i < CAL_BANDS; ++i) hz[i] = CAL_FC[i], db[i] = cs.res.corr[i] * cs.res.strength / 100;
    snprintf(val, sizeof val, "%d%%", cs.res.strength);
    if (cs.taken) { /* the Strength's own page, as in Sliders */
        page_title("Strength", 0);
        card(EDGE, CARDS_TOP, WIDE, 142, 14, 0);
        graph(EDGE + 10, CARDS_TOP + 8, WIDE - 20, 130, &preset, 0, 48000, 0, hz, db, CAL_BANDS);
        value_card(val, &bar, "None", "Full");
        return;
    }
    page_title("Calibrated", 0);
    card(EDGE, CARDS_TOP, WIDE, 114, 14, 0);
    result_text(text, sizeof text);
    text_mid(EDGE + 12, CARDS_TOP + 14, LEFT, text_fit(text, 15, WIDE - 24, fit, sizeof fit), 15, TEXT);
    graph(EDGE + 10, CARDS_TOP + 27, WIDE - 20, 83, &preset, 0, 48000, 0, hz, db, CAL_BANDS);
    card(EDGE, 154, WIDE, 44, 14, cs.sel == R_STRENGTH);
    text_mid(TEXT_X, 166, LEFT, "Strength", 15, TEXT);
    text_mid(VIEW_W - TEXT_X, 166, RIGHT, val, 17 | BOLD, TEXT);
    value_bar(TEXT_X, 185, WIDE - 32, 4, 6, &bar);
    option_card(204, 40, cs.sel == R_APPLY, "Apply to Pod's EQ",
                cs.discarded ? 0
                : cs.apply.state == EQ_WAITING ? "Applying\xe2\x80\xa6"
                : cs.on_pod == cs.res.strength ? "Applied"
                : cs.maybe_on_pod && cs.on_pod < 0 ? "No answer" : "Not applied");
    for (int i = 0; i < 2; ++i) {
        int x = EDGE + i * (half + 7);
        card(x, 250, half, 40, 14, cs.sel == (i ? R_DISCARD : R_DONE));
        text_mid(x + half / 2, 270, MIDDLE, i ? "Discard" : "Done", 18 | BOLD, TEXT);
    }
}

static void draw(void) {
    fill(0, 0, VIEW_W, VIEW_H, BG);
    switch (cs.st) {
    case ST_INTRO: draw_intro(); break;
    case ST_TEST: draw_test(); break;
    case ST_MENU: draw_menu(); break;
    case ST_RESULT: draw_result(); break;
    default: fail_page("Calibrate", "Couldn't start", cs.note, "Leave");
    }
    if (cs.rest) break_draw();
    if (cs.toast[0] && !cs.rest) popup(cs.toast);
    else vol_draw(&cs.vol);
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
        snprintf(message, sizeof message, "%s\nPress again to leave without saving", unsaved_msg());
        toast(message), cs.warned = 1;
    }
}

/* The question gone, unanswered */
static void discard_not(void) {
    if (cs.discarding) cs.discarding = 0, cs.toast[0] = 0, cs.dirty = 1;
}

/* Asks first; then the one before back in use. An Apply not sent yet isn't sent. Pod's EQ isn't touched: when it has, or may
 * have, the one discarded, that is said first, and any key then leaves. */
static void discard(void) {
    if (!cs.discarding) {
        toast(cs.have_prev ? "Press again to discard it\nYour last calibration comes back"
                           : "Press again to discard it\nYou'd have no calibration");
        cs.discarding = 1;
        return;
    }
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
    if (!profile_text(&cs.res, values, text, sizeof text) || !eq_apply(&cs.apply, text)) toast("Couldn't reach Q2 Pod");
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
        draw_busy("Preparing\xe2\x80\xa6");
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
    case ST_FAIL:
        run_quit = 1;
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
        if (steps) discard_not(), wheel(steps);
    } else if (event->kind == 'k' && event->act == 'u') { /* on the release, as Q2 Pod asks */
        if (cs.discarding && event->a != KEY_CENTRE) return discard_not();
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
    memset(&cs, 0, sizeof cs), memset(&tones, 0, sizeof tones);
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
        if (cs.sounding && out_watch("calibrate", &cs.vol)) { /* what was playing was cut: again */
            cs.dirty = 1;
            if (cs.st == ST_TEST) cs.heard = 0, cs.kind = 0, tones.quiet = 1, cs.auto_at = mono_ms() + AUTO_MS;
        }
        if (cs.sounding && playing()) break_tick();
        if (cs.toast[0] && mono_ms() > cs.toast_until) cs.toast[0] = cs.discarding = 0, cs.dirty = 1, run_quit |= cs.discarded;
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
