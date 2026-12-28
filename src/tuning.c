/* Adapted from q2-attune v1.2.1 (src/tuning.c). */
/* Tuning: the full-screen slider editor Q2 Pod runs for the page's Sliders row ($Q2_URI "tuning").
 * The sliders are cards in two columns under the curve, with Apply and Reset all sliders wide ones after them; the
 * wheel moves between them. Centre opens a slider's own page, where the wheel steps it, and Centre or Return goes back. Return on the
 * cards leaves. Holding Play/Pause opens the options over either. While it runs it has the sound and plays the
 * preview song chosen on the page (or the one that was on, or any), from its start and round again, through the sliders'
 * filters (preview.c); Pod's music is paused first, and stays paused where it was after Tuning. Nothing
 * reaches Pod's EQ until Apply. Play/Pause pauses the preview, the side buttons set the volume. With a calibration, its Strength is the
 * first card and the filters are the calibration's and the sliders' together. */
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

#define IDLE_MS (10 * 60000) /* untouched this long, Tuning leaves (it has the sound, so Q2 Pod's
                              * own two-minute close doesn't apply) */
#define TOAST_MS 2500
#define CLIPS_SAID 100 /* samples cut in a second, 0.1%, from which it is said, and how long after the last */
#define CUT_MS 3000

#define HINT_MS 8000 /* how long the options' key is said at the start */
#define HOLD_MS 500  /* Play/Pause down this long opens the options */
#define REPEAT_MS 400 /* a held key is said to be down again within 258 ms, then every 50 (screen.c): later is a new press */

/* the cards: [Calibration], the sliders, then Apply and Reset all sliders; and the options. A_RESET_ONE is the slider's
 * in question */
enum { A_APPLY, A_COMPARE, A_RESET_ONE, A_RESET, A_SAVE, ACTIONS };

static calib_t cal;

static struct {
    double values[SLIDERS];
    int sel, top, taken, bypass, dirty, changed, cal_changed; /* top: the first row of cards shown; taken: sel's own page */
    int base, cards; /* base: 1 when the Calibration card comes first; cards: Apply's, Reset all's comes after it */
    int options, option; /* they are up, and the one chosen */
    struct { long long since, last; int done; } hold; /* Play/Pause down: since when, said last, and acted on */
    long long hint_until;
    int applied; /* Pod's EQ is what the rows say: an Apply went through and nothing has moved since */
    int as_sent, sent_level; /* the same for the Apply still out, and the volume when it went */
    int leaving; /* Return with an Apply out: its answer first, which then leaves or says what went wrong */
    int unmark;  /* new sliders, seen now (tuning_new): saved without their mark, nothing lost when they can't be */
    int resetting; /* Reset all's question is up: Centre again is a yes, anything else a no */
    int warned;  /* Return said that something isn't saved: the next one leaves */
    int rate; /* the song's, 0 not known yet: Pod's EQ runs at it */
    int rest;   /* the break reminder is up, the preview paused for it */
    unsigned clips;                /* out_clips as last counted, and when */
    long long clips_at, cut_until;
    int cut;                       /* the song's peaks are being cut: said till cut_until */
    int previewing, paused;
    vol_t vol;
    char note[128], toast[200];
    long long toast_until;
    eq_t apply;
} vs;

static void toast(const char *msg) {
    vs.resetting = 0; /* its question makes way */
    snprintf(vs.toast, sizeof vs.toast, "%s", msg);
    vs.toast_until = mono_ms() + TOAST_MS + 50 * (strlen(msg) > 40 ? (long long)strlen(msg) - 40 : 0), vs.dirty = 1;
}

/* ---- The filters ------------------------------------------------------------------------------- */

static void chain_update(void) {
    chain_t chain;
    double louder = profile_chain(&cal, vs.values, PREVIEW_RATE, vs.rate ? vs.rate : PREVIEW_RATE, &chain);
    preview_chain(&chain, louder);
}

/* A slider or the Strength moved: what plays here isn't what Pod has any more. The volume to go back to is
 * then the one what Pod has was heard at. */
static void sound_changed(void) {
    if (vs.applied) vs.vol.start = vs.vol.level;
    vs.applied = vs.as_sent = 0, vs.dirty = 1;
    chain_update();
}

/* Pod took the Apply */
static void apply_taken(void) {
    vs.applied = vs.as_sent;
    vs.vol.start = vs.sent_level;
}

/* a card's slider, -1 none (Apply, Reset all); the Calibration card is -2 */
static int slider_of(int which) {
    if (vs.base && which == 0) return -2;
    which -= vs.base;
    return which < SLIDERS ? which : -1;
}

/* the options are listed without A_RESET_ONE when no slider is chosen */
static int options_count(void) { return ACTIONS - (slider_of(vs.sel) < 0); }
static int action_of(int option) { return option + (slider_of(vs.sel) < 0 && option >= A_RESET_ONE); }

/* ---- Drawing ------------------------------------------------------------------------------------ */

#define GRAPH_H 97
#define CARD_GAP 6
#define CARD_W ((WIDE - CARD_GAP) / 2)
#define CARD_H 48
#define CARDS_Y (CARDS_TOP + GRAPH_H + CARD_GAP)
#define ROWS 3 /* of cards shown */

/* a card's bar and value, "+1.5" or "80%"; unit: with " dB" */
static bar_t card_value(int which, int unit, char *out, size_t room) {
    if (which == -2) {
        snprintf(out, room, "%d%%", cal.strength);
        return (bar_t){ 0, 100, 0, cal.strength };
    }
    const slider_t *slider = &SLIDER[which];
    double steps = vs.values[which], gain = fabs(steps * slider->band[0].step);
    if (slider->band[1].fc && steps) { /* Temperature's four filters add up to a tilt: what each end of the range moves from the middle */
        static const double ENDS[] = { 20, 20000 };
        static const calib_t none;
        double alone[SLIDERS] = { 0 }, db[2];
        preset_t tilt = { 0 };
        alone[which] = steps, profile_bands(&none, alone, &tilt, 0);
        preset_response(&tilt, PREVIEW_RATE, ENDS, db, 2);
        gain = fabs(db[0] - db[1]) / 2;
    }
    /* an en dash for the minus: the Q2's bold face has no other */
    if (!steps) snprintf(out, room, "0%s", unit ? " dB" : "");
    else snprintf(out, room, "%s%.1f%s", steps > 0 ? "+" : "\xe2\x80\x93", gain, unit ? " dB" : "");
    return (bar_t){ -SLIDER_END, SLIDER_END, 0, steps };
}

static const char *name_of(int which) { return which == -2 ? "Calibration" : SLIDER[which].name; }

/* What there is to know besides, over the curve: why there is no preview, or what it is doing */
static const char *status(void) {
    if (!vs.previewing) return vs.note;
    if (vs.cut && !vs.paused) return "The sound is distorting. Turn a slider down";
    if (vs.paused) return vs.bypass ? "Paused \xc2\xb7 EQ preview off" : "Paused";
    if (vs.bypass) return "EQ preview off";
    return mono_ms() < vs.hint_until ? "Hold Play/Pause for more options" : "";
}

/* The curve's card, h high; which: the slider being set, the sound without it drawn too; -1 none */
static void draw_graph(int h, int which) {
    preset_t preset = { 0 }, without = { 0 };
    calib_t weak = cal;
    double values[SLIDERS], rate = vs.rate ? vs.rate : PREVIEW_RATE;
    char lines[2][160], line[160];
    profile_bands(&cal, vs.values, &preset, 0);
    memcpy(values, vs.values, sizeof values);
    if (which == -2) weak.strength = 0;
    else if (which >= 0) values[which] = 0;
    profile_bands(&weak, values, &without, 0);
    card(EDGE, CARDS_TOP, WIDE, h, 14, 0);
    graph(EDGE + 10, CARDS_TOP + 8, WIDE - 20, h - 12, &preset, which == -1 ? 0 : &without, rate, vs.bypass, 0, 0, 0);
    if (!*status()) return;
    int count = wrap(status(), 15, WIDE - 24, lines, 2);
    for (int i = 0; i < count; ++i) {
        text_fit(lines[i], 15, WIDE - 24, line, sizeof line);
        fill(EDGE + 10, CARDS_TOP + 5 + 17 * i, text_w(line, 15) + 6, 17, CARD);
        text_mid(EDGE + 12, CARDS_TOP + 13 + 17 * i, LEFT, line, 15, TEXT);
    }
}

/* the row of cards that card is in: two a row, then Apply and Reset all in one each */
static int row_of(int which) { return which < vs.cards ? which / 2 : (vs.cards + 1) / 2 + which - vs.cards; }

static void draw_cards(void) {
    char val[32];
    page_title("Tuning sliders", 0);
    draw_graph(GRAPH_H, -1);
    for (int i = 0; i <= vs.cards + 1; ++i) {
        int row = row_of(i) - vs.top, y = CARDS_Y + row * (CARD_H + CARD_GAP), which = slider_of(i);
        if (row < 0 || row >= ROWS) continue;
        if (which == -1) {
            card(EDGE, y, WIDE, CARD_H, 14, i == vs.sel);
            text_mid(VIEW_W / 2, y + CARD_H / 2, MIDDLE,
                     i > vs.cards ? "Reset all sliders" : vs.apply.state == EQ_WAITING ? "Applying\xe2\x80\xa6" : "Apply to Pod's EQ", 18 | BOLD, TEXT);
            continue;
        }
        int x = EDGE + i % 2 * (CARD_W + CARD_GAP);
        bar_t bar = card_value(which, 0, val, sizeof val);
        card(x, y, CARD_W, CARD_H, 14, i == vs.sel);
        text_mid(x + 12, y + 15, LEFT, name_of(which), 15, TEXT);
        text_mid(x + CARD_W - 12, y + 15, RIGHT, val, 17 | BOLD, TEXT);
        value_bar(x + 13, y + CARD_H - 14, CARD_W - 26, 4, 0, &bar);
    }
    /* where in the list, short of the corners */
    float y = CARDS_Y + 6, h = 132, rows = (float)(row_of(vs.cards + 1) + 1);
    round_rect(VIEW_W - 15, y, 3, h, 1.5f, theme.track);
    round_rect(VIEW_W - 15, y + h * (float)vs.top / rows, 3, h * ROWS / rows, 1.5f, DIM);
}

static void draw_one(void) {
    int which = slider_of(vs.sel);
    char val[32], place[16];
    bar_t bar = card_value(which, 1, val, sizeof val);
    snprintf(place, sizeof place, "%d/%d", vs.sel + 1, vs.cards);
    page_title(name_of(which), place);
    draw_graph(142, which);
    value_card(val, &bar, which == -2 ? "None" : SLIDER[which].low, which == -2 ? "Full" : SLIDER[which].high);
}

static void draw_options(void) {
    static const char *const NAME[] = { "Apply to Pod's EQ", "EQ preview", 0, "Reset all sliders", "Save to EQ folder" };
    page_title("Options", 0);
    for (int i = 0; i < options_count(); ++i) {
        int action = action_of(i);
        char name[64];
        if (NAME[action]) snprintf(name, sizeof name, "%s", NAME[action]);
        else snprintf(name, sizeof name, "Reset %s", name_of(slider_of(vs.sel)));
        option_card(35 + i * 52, 47, i == vs.option, name,
                    action == A_COMPARE ? vs.bypass ? "Off" : "On"
                    : action == A_APPLY && vs.apply.state == EQ_WAITING ? "Applying\xe2\x80\xa6" : 0);
    }
}

static void draw(void) {
    fill(0, 0, VIEW_W, VIEW_H, BG);
    if (vs.options) draw_options();
    else if (vs.taken) draw_one();
    else draw_cards();
    if (vs.rest) break_draw();
    if (vs.toast[0] && !vs.rest) popup(vs.toast);
    else vol_draw(&vs.vol);
    screen_show();
    vs.dirty = 0;
}

/* ---- Input -------------------------------------------------------------------------------------- */

static void select_card(int which) {
    vs.sel = which < 0 ? 0 : which > vs.cards + 1 ? vs.cards + 1 : which;
    int row = row_of(vs.sel);
    if (row < vs.top) vs.top = row;
    if (row >= vs.top + ROWS) vs.top = row - ROWS + 1;
    vs.dirty = 1;
}

/* The question gone, unanswered */
static void reset_not(void) {
    if (vs.resetting) vs.resetting = 0, vs.toast[0] = 0, vs.dirty = 1;
}

static void options_open(int open) { reset_not(), vs.options = open, vs.option = 0, vs.hint_until = 0, vs.dirty = 1; }

static const char *unsaved_msg(void) {
    return card_full() ? "Not saved: the card is full" : "Not saved: couldn't write to the card";
}

static void save_changes(void) {
    if ((vs.changed || vs.unmark) && tuning_save(vs.values)) vs.changed = vs.unmark = 0;
    if (vs.cal_changed && calib_save(&cal, 0)) vs.cal_changed = 0;
    if (vs.changed || vs.cal_changed) toast(unsaved_msg());
    else vs.warned = 0;
}

static void let_go(void) {
    vs.taken = 0, vs.dirty = 1;
    save_changes();
}

/* Return: what the card wouldn't take is said first; the next press tries again, then leaves. An Apply still
 * out is waited for, so that one that fails is said too; another press doesn't wait. */
static void leave(void) {
    save_changes();
    if ((vs.changed || vs.cal_changed) && !vs.warned) {
        char message[128];
        snprintf(message, sizeof message, "%s\nPress again to leave without saving", unsaved_msg());
        toast(message), vs.warned = 1;
    } else if (vs.apply.state == EQ_WAITING && !vs.leaving)
        vs.leaving = 1, toast("Applying\xe2\x80\xa6");
    else
        run_quit = 1;
}

/* 1 when Reset all is to be asked first, and now is; with every slider at 0 there is nothing to ask */
static int reset_asks(void) {
    int set = 0;
    for (int i = 0; i < SLIDERS; ++i) set |= vs.values[i] != 0;
    if (vs.resetting || !set) return 0;
    toast("Press again to reset all sliders"), vs.resetting = 1;
    return 1;
}

static void act(int action) {
    if (action == A_RESET && reset_asks()) return;
    char text[4096];
    vs.options = vs.options && action == A_COMPARE, vs.dirty = 1; /* to compare is to switch it again */
    switch (action) {
    case A_COMPARE:
        vs.bypass = !vs.bypass, preview_bypass(vs.bypass);
        break;
    case A_APPLY:
        if (vs.apply.state == EQ_WAITING) break;
        save_changes(); /* first: whatever goes wrong with the Apply is said over it, and it is said with that */
        if (!profile_text(&cal, vs.values, text, sizeof text) || !eq_apply(&vs.apply, text)) toast("Couldn't reach Q2 Pod");
        else vs.as_sent = 1, vs.sent_level = vs.vol.level;
        break;
    case A_SAVE:
        if (profile_export(&cal, vs.values))
            snprintf(text, sizeof text, "Saved %s", export_name()), toast(text);
        else
            toast(card_full() ? "The card is full: free some space" : "Couldn't write to the card's EQ folder");
        break;
    case A_RESET_ONE:
        if (!vs.values[slider_of(vs.sel)]) break;
        vs.values[slider_of(vs.sel)] = 0, vs.changed = 1, sound_changed(), save_changes();
        break;
    case A_RESET:
        if (vs.resetting) memset(vs.values, 0, sizeof vs.values), vs.changed = 1, sound_changed();
        toast("All sliders at 0"), let_go(); /* its own toast, when it can't save, is the one shown */
        break;
    }
}

static void press(void) {
    if (vs.options) act(action_of(vs.option));
    else if (slider_of(vs.sel) == -1) act(vs.sel > vs.cards ? A_RESET : A_APPLY);
    else if (vs.taken) let_go();
    else vs.taken = vs.dirty = 1;
}

/* Play/Pause's own events: 1 when it was held, which opened the options or closed them */
static int held(const event_t *event) {
    long long now = mono_ms();
    int down = event->act == 'd', fresh = !vs.hold.since || now - vs.hold.last > REPEAT_MS;
    if (down && fresh) vs.hold.since = now, vs.hold.done = 0;
    if (down) vs.hold.last = now;
    /* on its release too, should its repeats not come */
    if (vs.hold.since && !vs.hold.done && now - vs.hold.since >= HOLD_MS) vs.hold.done = 1, options_open(!vs.options);
    int done = vs.hold.done;
    if (!down) vs.hold.since = 0, vs.hold.done = 0;
    return done;
}

static void input(const event_t *event) {
    if (vol_event(&vs.vol, event)) {
        vs.dirty = 1;
        return;
    }
    if (vs.rest) { /* Centre goes on, Return leaves */
        if (event->kind != 'k' || event->act != 'u' || (event->a != KEY_CENTRE && event->a != KEY_RETURN)) return;
        vs.rest = 0, vs.dirty = 1;
        if (event->a == KEY_RETURN) leave();
        if (!run_quit) preview_pause(vs.paused);
        return;
    }
    if (event->kind == 'w' || (event->kind == 'k' && event->act == 'u' && event->a != KEY_RETURN)) vs.leaving = 0;
    if (event->kind == 'k' && event->a == KEY_PLAY && held(event)) return;
    if (event->kind == 'w') {
        int steps = wheel_steps(event->a);
        if (!steps) return;
        reset_not();
        int which = slider_of(vs.sel);
        if (vs.options) {
            int option = vs.option + steps, last = options_count() - 1;
            vs.option = option < 0 ? 0 : option > last ? last : option, vs.dirty = 1;
            return;
        }
        if (vs.taken && which == -2) {
            int strength = cal.strength + steps * STRENGTH_STEP;
            strength = strength < 0 ? 0 : strength > 100 ? 100 : strength;
            if (strength != cal.strength) cal.strength = strength, vs.cal_changed = 1, sound_changed();
        } else if (vs.taken && which >= 0) {
            double value = slider_clamp(vs.values[which] + steps);
            if (value != vs.values[which]) vs.values[which] = value, vs.changed = 1, sound_changed();
        } else
            select_card(vs.sel + steps);
    } else if (event->kind == 'k' && event->act == 'u') { /* on the release, as Q2 Pod asks */
        if (vs.resetting && event->a != KEY_CENTRE) return reset_not();
        switch (event->a) {
        case KEY_CENTRE: press(); break;
        case KEY_RETURN:
            if (vs.options) options_open(0);
            else if (vs.taken) let_go();
            else leave();
            break;
        case KEY_PLAY:
            if (vs.previewing) vs.paused = !vs.paused, preview_pause(vs.paused), vs.dirty = 1;
            else toast(vs.note);
            break;
        case KEY_PREV:
        case KEY_NEXT:
            if (vs.previewing) vol_step(&vs.vol, event->a == KEY_NEXT ? 1 : -1), vs.dirty = 1;
            break;
        }
    }
}

/* ---- The run ------------------------------------------------------------------------------------ */

#define SONGS_TRIED 6 /* of the card's, at random, when one can't be played */

static struct {
    char path[PATH_N], title[256];
    place_t at;
    int current; /* the song that was playing, no preview song being chosen */
    int random;  /* none was playing either: one of these */
    char paths[SONGS_TRIED][PATH_N];
    int count, tried;
} song;

/* The song to preview, found before the sound is taken: taking it stops Pod's queue, and the song that
 * was playing is read from the player's state. 1 with song.random when it is for song_random to find one; 0 when
 * there is none, the note saying why. */
static int song_find(void) {
    memset(&song, 0, sizeof song);
    if (!preview_song(song.path, sizeof song.path, song.title, sizeof song.title, &song.at)) {
        /* none chosen: the song that was playing, from where it was, within its track */
        if (!has_cap("player") || !playing_song(song.path, sizeof song.path, song.title, sizeof song.title, &song.at)) {
            LOG("tuning: no preview song, and none on: one of the card's");
            return song.random = 1;
        }
        song.current = 1;
        LOG("tuning: no preview song: the one playing, %s, from %.0f s", song.path, song.at.at_s);
    }
    if (access(song.path, R_OK)) {
        snprintf(vs.note, sizeof vs.note, "No preview: your song isn't on the card");
        LOG("tuning: no preview: %s is gone", song.path);
        return 0;
    }
    return 1;
}

/* The next of the card's songs, picked at random the first time, which can take a few seconds. 0 when there is no other,
 * the note saying so. */
static int song_random(void) {
    if (!song.tried) {
        unsigned seed = (unsigned)time(0) ^ (unsigned)getpid() << 16;
        snprintf(vs.note, sizeof vs.note, "Finding music on the card\xe2\x80\xa6");
        draw();
        song.count = songs_pick(card_dir, song.paths, SONGS_TRIED, &seed);
    }
    if (song.tried >= song.count) {
        snprintf(vs.note, sizeof vs.note, song.count ? "None of the songs tried could be played" : "No songs on the card");
        return 0;
    }
    memcpy(song.path, song.paths[song.tried++], sizeof song.path);
    song.at = (place_t){ 0 }; /* not the place in what the player had */
    LOG("tuning: a random song: %s", song.path);
    return 1;
}

/* Pod's Auto preamp leaves room for the most any one frequency gains, as the preview does. A song pressed flat to
 * the top can still go over with the bands' shifts, and is cut there, here and on Pod alike. Counted a second
 * at a time; without an EQ that turns it down, what goes over is the song's own. */
static void clips_watch(void) {
    long long now = mono_ms();
    unsigned clips = out_clips();
    if (now - vs.clips_at < 1000) return;
    int cut = clips >= vs.clips + CLIPS_SAID;
    chain_t chain;
    if (cut) {
        profile_chain(&cal, vs.values, PREVIEW_RATE, vs.rate ? vs.rate : PREVIEW_RATE, &chain);
        cut = !vs.bypass && chain.g < 0.99;
    }
    vs.clips = clips, vs.clips_at = now;
    if (cut) vs.cut_until = now + CUT_MS;
    if (vs.cut != (now < vs.cut_until)) vs.cut = !vs.cut, vs.dirty = 1;
}

static void preview_begin(void) {
    snprintf(vs.note, sizeof vs.note, "Starting the preview\xe2\x80\xa6");
    draw();
    if (!preview_start(song.path, song.at)) {
        snprintf(vs.note, sizeof vs.note, "No preview: %s", *preview_error() ? preview_error() : "it couldn't start");
        toast(vs.note); /* whole: the line under the title can be too short for what to do about it */
        preview_stop();
        return;
    }
    vs.previewing = 1;
    if (song.tried > 1) return preview_pause(vs.paused || vs.rest); /* in place of one that failed, all else as it was */
    if (song.current) toast("Playing the song you had on\nPick your own in Sound source");
    if (song.random) toast("Playing a random song\nPick your own in Sound source");
    vol_init(&vs.vol);
}

static void applied(void) {
    char message[200];
    prof_t prof;
    int st = eq_poll(&vs.apply);
    if (st == EQ_WAITING) return;
    if (st == EQ_OK) apply_taken();
    if (vs.leaving && st == EQ_OK) run_quit = 1;
    vs.leaving = 0;
    profile_active(&prof);
    eq_outcome(&vs.apply, prof.name, vs.changed || vs.cal_changed ? unsaved_msg() : 0, message, sizeof message);
    toast(message);
}

/* The sliders or the calibration can't be read: said, and nothing else to do. At 0 they would look lost, and a
 * change would be saved over them. */
static int unread_main(int argc, char **argv) {
    if (!run_begin("tuning", argc, argv, 0)) return 1;
    fill(0, 0, VIEW_W, VIEW_H, BG);
    fail_page("Tuning sliders", "Can't be opened", UNREAD_MSG " from the card. They are left as they are.", "Leave"), screen_show();
    for (long long end = mono_ms() + IDLE_MS; !run_quit && mono_ms() < end;) {
        event_t event;
        if (screen_wait(1000, &event) && event.kind == 'k' && event.act == 'u') run_quit |= event.a == KEY_RETURN || event.a == KEY_CENTRE;
    }
    run_end("tuning");
    return 0;
}

int tuning_main(int argc, char **argv) {
    int sound;
    if (profile_unread()) return unread_main(argc, argv);
    memset(&vs, 0, sizeof vs);
    vs.vol.level = vs.vol.start = -1;
    tuning_load(vs.values);
    vs.unmark = tuning_new();
    calib_load(&cal);
    vs.base = cal.have, vs.cards = vs.base + SLIDERS;
    int found = song_find();
    /* the sound is held even without a song to play: Play/Pause and < > then come to Tuning rather than
     * to Pod's player, which would start the music unfiltered; Pod's music waits, paused */
    if (!run_begin("tuning", argc, argv, &sound)) return 1;
    chain_update();
    if (found && !sound) snprintf(vs.note, sizeof vs.note, "No preview: Q2 Pod didn't hand over the sound");
    else if (found && (!song.random || song_random())) preview_begin();
    chain_update();
    run_drain(&vs.vol);
    vs.dirty = 1, vs.hint_until = mono_ms() + HINT_MS;
    long long last = mono_ms();
    while (!run_quit) {
        event_t event;
        int boxed = vol_boxed(&vs.vol);
        if (vs.dirty || boxed) draw();
        if (screen_wait(vs.apply.state == EQ_WAITING || vs.toast[0] || boxed ? 100 : 1000, &event))
            input(&event), last = mono_ms();
        if (vs.apply.state == EQ_WAITING) applied();
        if (vs.previewing && out_watch("tuning", &vs.vol)) vs.dirty = 1;
        if (vs.previewing && preview_rate() != vs.rate) vs.rate = preview_rate(), chain_update(), vs.dirty = 1;
        if (vs.previewing) clips_watch();
        if (vs.previewing && !vs.paused && !vs.rest) {
            break_tick();
            /* not over a slider being set, nor an Apply's outcome */
            if (!vs.taken && !vs.options && vs.apply.state != EQ_WAITING && !vs.toast[0] && break_due()) vs.rest = 1, preview_pause(1), vs.dirty = 1;
        }
        if (vs.previewing && *preview_error()) { /* the output or the song failed on its own thread */
            snprintf(vs.note, sizeof vs.note, "No preview: %s", preview_error());
            LOG("tuning: %s", vs.note);
            int another = song.random && !*out_error(); /* the song's fault: the output would fail the next as well */
            preview_stop(), vs.previewing = 0;
            if (another && song_random()) preview_begin(), chain_update();
            vs.dirty = 1;
        }
        if (vs.hint_until && mono_ms() > vs.hint_until) vs.hint_until = 0, vs.dirty = 1;
        if (vs.toast[0] && mono_ms() > vs.toast_until) vs.toast[0] = vs.resetting = 0, vs.dirty = 1;
        if (mono_ms() - last > IDLE_MS) LOG("tuning: idle, leaving"), run_quit = 1;
    }
    save_changes();
    int waiting = vs.apply.state == EQ_WAITING;
    preview_stop(), eq_finish(&vs.apply);
    if (waiting && vs.apply.state == EQ_OK) apply_taken(); /* answered as the run ended */
    if (volume_too_high(vs.vol.start, vs.vol.level, vs.applied)) vol_back(&vs.vol, "tuning");
    free(vs.apply.text), free(vs.apply.pending);
    run_end("tuning");
    return 0;
}
