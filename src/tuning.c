/* Adapted from q2-attune v1.2.1 (src/tuning.c). */
/* Tuning: the full-screen slider editor Q2 Pod runs for the page's Sliders row ($Q2_URI "tuning").
 * The wheel moves between rows; Centre takes a slider, the wheel then steps it, and Centre
 * or Return lets it go. Return on a row leaves. While it runs it has the sound and plays the
 * preview song chosen on the page, from its start and round again, through the sliders' filters
 * (preview.c); Pod's music is paused first, and stays paused where it was after Tuning. Nothing
 * reaches Pod's EQ until Apply. Play/Pause pauses the preview, the side buttons set the volume. With a calibration, its Strength is the
 * first row and the filters are the calibration's and the sliders' together. */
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
#include <unistd.h>

#define IDLE_MS (10 * 60000) /* untouched this long, Tuning leaves (it has the sound, so Q2 Pod's
                              * own two-minute close doesn't apply) */
#define TOAST_MS 2500
#define CLIPS_SAID 100 /* samples cut in a second, 0.1%, from which it is said, and how long after the last */
#define CUT_MS 3000

/* the rows: [Calibration], the sliders, then these */
enum { A_COMPARE, A_APPLY, A_SAVE, A_RESET, ACTIONS };

static calib_t cal;

static struct {
    double values[SLIDERS];
    int sel, top, taken, bypass, dirty, changed, cal_changed;
    int base, rows; /* base: 1 when the Calibration row comes first */
    int applied; /* Pod's EQ is what the rows say: an Apply went through and nothing has moved since */
    int as_sent, sent_level; /* the same for the Apply still out, and the volume when it went */
    int leaving; /* Return with an Apply out: its answer first, which then leaves or says what went wrong */
    int unmark;  /* new sliders, seen now (tuning_new): saved without their mark, nothing lost when they can't be */
    int warned;  /* Return said that something isn't saved: the next one leaves */
    int rate; /* the song's, 0 not known yet: Pod's EQ runs at it */
    int rest;   /* the break reminder is up, the preview paused for it */
    unsigned clips;                /* out_clips as last counted, and when */
    long long clips_at, cut_until;
    int cut;                       /* the song's peaks are being cut: said till cut_until */
    int previewing, paused, no_song; /* no_song: none chosen, nor playing before */
    vol_t vol;
    char song[300], note[128], toast[200];
    long long toast_until;
    eq_t apply;
} vs;

static void toast(const char *msg) {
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

/* a row's slider, -1 none; the Calibration row is -2 */
static int slider_of(int row) {
    if (vs.base && row == 0) return -2;
    row -= vs.base;
    return row < SLIDERS ? row : -1;
}
static int action_of(int row) { return row - vs.base - SLIDERS; }

/* ---- Drawing ------------------------------------------------------------------------------------ */

static void draw_row(int row, int y) {
    int sel = row == vs.sel, taken = sel && vs.taken, which = slider_of(row);
    char val[32] = "";
    if (which == -2) {
        bar_t bar = { 0, 100, 0, cal.strength };
        snprintf(val, sizeof val, "%d%%", cal.strength);
        list_row(y, sel, taken, "Calibration", val, &bar);
    } else if (which >= 0) {
        const slider_t *slider = &SLIDER[which];
        bar_t bar = { -SLIDER_END, SLIDER_END, 0, vs.values[which] };
        if (!slider->band[1].fc || !vs.values[which]) db_text(vs.values[which] * slider->band[0].step, val, sizeof val);
        else { /* Temperature's four filters add up to a tilt: what each end of the range moves from the middle */
            static const double ENDS[] = { 20, 20000 };
            static const calib_t none;
            double alone[SLIDERS] = { 0 }, db[2];
            preset_t tilt = { 0 };
            alone[which] = vs.values[which], profile_bands(&none, alone, &tilt, 0);
            preset_response(&tilt, PREVIEW_RATE, ENDS, db, 2);
            snprintf(val, sizeof val, "%s %.1f dB", vs.values[which] < 0 ? slider->low : slider->high, fabs(db[0] - db[1]) / 2);
        }
        list_row(y, sel, taken, slider->name, val, &bar);
    } else {
        static const char *const NAME[] = { "EQ preview", "Apply to Pod's EQ", "Save to EQ folder",
                                            "Reset all sliders" };
        int action = action_of(row);
        if (action == A_COMPARE) snprintf(val, sizeof val, "%s", vs.bypass ? "Off" : "On");
        if (action == A_APPLY && vs.apply.state == EQ_WAITING) snprintf(val, sizeof val, "Applying\xe2\x80\xa6");
        list_row(y, sel, 0, NAME[action], val, 0);
    }
}

static void draw(void) {
    char line[300];
    preset_t preset = { 0 };
    fill(0, 0, VIEW_W, VIEW_H, BG);
    const char *sub = vs.note; /* why there is no preview */
    if (vs.previewing) sub = line, snprintf(line, sizeof line, "%s%s", vs.paused ? "Paused: " : "", vs.song);
    if (vs.previewing && !vs.paused && vs.cut) sub = "Too loud for this song: turn a slider down";
    header("Sliders", sub, 0);
    profile_bands(&cal, vs.values, &preset, 0);
    curve(&preset, vs.rate ? vs.rate : PREVIEW_RATE, vs.bypass, 0, 0, 0);
    for (int i = 0; i < VISIBLE && vs.top + i < vs.rows; ++i) draw_row(vs.top + i, ROW_Y + i * ROW_H);
    footer(vs.taken ? "Wheel: adjust \xc2\xb7 Centre: done"
           : slider_of(vs.sel) != -1 ? "Centre: adjust \xc2\xb7 Return: leave"
                                      : "Centre: choose \xc2\xb7 Return: leave");
    vol_draw(&vs.vol);
    if (vs.rest) break_draw();
    else if (vs.toast[0]) popup(vs.toast);
    screen_show();
    vs.dirty = 0;
}

/* ---- Input -------------------------------------------------------------------------------------- */

static void select_row(int row) {
    vs.sel = row < 0 ? 0 : row >= vs.rows ? vs.rows - 1 : row;
    if (vs.sel < vs.top) vs.top = vs.sel;
    if (vs.sel >= vs.top + VISIBLE) vs.top = vs.sel - VISIBLE + 1;
    vs.dirty = 1;
}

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
        snprintf(message, sizeof message, "%s\nPress again to leave without it", unsaved_msg());
        toast(message), vs.warned = 1;
    } else if (vs.apply.state == EQ_WAITING && !vs.leaving)
        vs.leaving = 1, toast("Applying\xe2\x80\xa6");
    else
        run_quit = 1;
}

static void press(void) {
    char text[4096];
    if (slider_of(vs.sel) != -1) {
        if (vs.taken) let_go();
        else vs.taken = 1;
        vs.dirty = 1;
        return;
    }
    switch (action_of(vs.sel)) {
    case A_COMPARE:
        vs.bypass = !vs.bypass, preview_bypass(vs.bypass);
        break;
    case A_APPLY:
        if (vs.apply.state == EQ_WAITING) break;
        save_changes(); /* first: whatever goes wrong with the Apply is said over it, and it is said with that */
        if (!profile_text(&cal, vs.values, text, sizeof text) || !eq_apply(&vs.apply, text)) toast("Couldn't ask Q2 Pod");
        else vs.as_sent = 1, vs.sent_level = vs.vol.level;
        break;
    case A_SAVE:
        if (profile_export(&cal, vs.values))
            snprintf(text, sizeof text, "Saved %s", export_name()), toast(text);
        else
            toast(card_full() ? "The card is full: free some space" : "Couldn't write to the card's EQ folder");
        break;
    case A_RESET:
        memset(vs.values, 0, sizeof vs.values), vs.changed = 1, sound_changed();
        toast("All sliders at 0"), let_go(); /* its own toast, when it can't save, is the one shown */
        break;
    }
    vs.dirty = 1;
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
    if (event->kind == 'w') {
        int steps = wheel_steps(event->a);
        if (!steps) return;
        int which = slider_of(vs.sel);
        if (vs.taken && which == -2) {
            int strength = cal.strength + steps * STRENGTH_STEP;
            strength = strength < 0 ? 0 : strength > 100 ? 100 : strength;
            if (strength != cal.strength) cal.strength = strength, vs.cal_changed = 1, sound_changed();
        } else if (vs.taken && which >= 0) {
            double value = slider_clamp(vs.values[which] + steps);
            if (value != vs.values[which]) vs.values[which] = value, vs.changed = 1, sound_changed();
        } else
            select_row(vs.sel + steps);
    } else if (event->kind == 'k' && event->act == 'u') { /* on the release, as Q2 Pod asks */
        switch (event->a) {
        case KEY_CENTRE: press(); break;
        case KEY_RETURN:
            if (vs.taken) let_go();
            else leave();
            break;
        case KEY_PLAY:
            if (vs.previewing) vs.paused = !vs.paused, preview_pause(vs.paused), vs.dirty = 1;
            else toast(vs.no_song ? "No preview song yet\nGo back, then choose one in Preview song" : vs.note);
            break;
        case KEY_PREV:
        case KEY_NEXT:
            if (vs.previewing) vol_step(&vs.vol, event->a == KEY_NEXT ? 1 : -1), vs.dirty = 1;
            break;
        }
    }
}

/* ---- The run ------------------------------------------------------------------------------------ */

static struct {
    char path[PATH_N], title[256];
    place_t at;
    int current; /* the song that was playing, no preview song being chosen */
} song;

/* The song to preview, found before the sound is taken: taking it stops Pod's queue, and the song that
 * was playing is read from the player's state. 0 when there is none, the note saying why. */
static int song_find(void) {
    memset(&song, 0, sizeof song);
    if (!preview_song(song.path, sizeof song.path, song.title, sizeof song.title, &song.at)) {
        /* none chosen: the song that was playing, from where it was, within its track */
        if (!has_cap("player") || !playing_song(song.path, sizeof song.path, song.title, sizeof song.title, &song.at)) {
            snprintf(vs.note, sizeof vs.note, "No preview song: choose one in Preview song");
            vs.no_song = 1;
            return 0;
        }
        song.current = 1;
        LOG("tuning: no preview song: the one playing, %s, from %.0f s", song.path, song.at.at_s);
    }
    if (access(song.path, R_OK)) {
        snprintf(vs.note, sizeof vs.note, "No preview: the preview song isn't on the card");
        LOG("tuning: no preview: %s is gone", song.path);
        return 0;
    }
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
    char name[256];
    song_name(song.path, name, sizeof name);
    snprintf(vs.song, sizeof vs.song, "%s", *song.title ? song.title : name);
    snprintf(vs.note, sizeof vs.note, "Starting the preview\xe2\x80\xa6");
    draw();
    if (!preview_start(song.path, song.at)) {
        snprintf(vs.note, sizeof vs.note, "No preview: %s", *preview_error() ? preview_error() : "it couldn't start");
        toast(vs.note); /* whole: the line under the title can be too short for what to do about it */
        preview_stop();
        return;
    }
    vs.previewing = 1;
    if (song.current) toast("Playing the song that was on\nNo preview song is chosen");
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
    fill(0, 0, VIEW_W, VIEW_H, BG), header("Sliders", 0, 0);
    note_draw(140, UNREAD_MSG " from the card. They are left as they are.");
    footer("Return: leave"), screen_show();
    for (long long end = mono_ms() + IDLE_MS; !run_quit && mono_ms() < end;) run_quit |= screen_returned(1000);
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
    vs.base = cal.have, vs.rows = vs.base + SLIDERS + ACTIONS;
    int found = song_find();
    /* the sound is held even without a song to play: Play/Pause and < > then come to Tuning rather than
     * to Pod's player, which would start the music unfiltered; Pod's music waits, paused */
    if (!run_begin("tuning", argc, argv, &sound)) return 1;
    chain_update();
    if (found && sound) preview_begin();
    else if (found) snprintf(vs.note, sizeof vs.note, "No preview: Q2 Pod kept the sound");
    chain_update();
    run_drain(&vs.vol);
    vs.dirty = 1;
    long long last = mono_ms();
    while (!run_quit) {
        event_t event;
        int boxed = vol_boxed(&vs.vol);
        if (vs.dirty || boxed) draw();
        if (screen_wait(vs.apply.state == EQ_WAITING || vs.toast[0] || boxed ? 100 : 1000, &event))
            input(&event), last = mono_ms();
        if (vs.apply.state == EQ_WAITING) applied();
        if (vs.previewing && out_watch("tuning")) vs.dirty = 1;
        if (vs.previewing && preview_rate() != vs.rate) vs.rate = preview_rate(), chain_update(), vs.dirty = 1;
        if (vs.previewing) clips_watch();
        if (vs.previewing && !vs.paused && !vs.rest) {
            break_tick();
            /* not over a slider being set, nor an Apply's outcome */
            if (!vs.taken && vs.apply.state != EQ_WAITING && !vs.toast[0] && break_due()) vs.rest = 1, preview_pause(1), vs.dirty = 1;
        }
        if (vs.previewing && *preview_error()) { /* the output or the song failed on its own thread */
            snprintf(vs.note, sizeof vs.note, "No preview: %s", preview_error());
            LOG("tuning: %s", vs.note);
            preview_stop(), vs.previewing = 0, vs.dirty = 1;
        }
        if (vs.toast[0] && mono_ms() > vs.toast_until) vs.toast[0] = 0, vs.dirty = 1;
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
