/* What every full-screen run does alike (run.h). */
#include "run.h"
#include "earlab.h"
#include "fpu.h"
#include "output.h"
#include "sound.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VOL_STEP 2
#define VOLUME_MS 1500

static void on_term(int sig) {
    (void)sig;
    run_quit = 1;
}

int run_begin(const char *name, int argc, char **argv, int *sound) {
    struct sigaction sa = { .sa_handler = on_term }; /* no SA_RESTART: a TERM ends the wait */
    sigaction(SIGTERM, &sa, 0), sigaction(SIGINT, &sa, 0);
    signal(SIGPIPE, SIG_IGN);
    flush_denormals(); /* clips are measured on this thread */
    LOG("%s: start, %d argument%s%s%s", name, argc - 1, argc == 2 ? "" : "s", argc > 1 ? ": " : "", argc > 1 ? argv[1] : "");
    run_hold(); /* the server keeps going while the page is silent */
    if (sound) *sound = 0;
    if (!screen_open()) return 0;
    if (!font_open()) LOG("%s: no font: the screen has no text", name);
    theme_init();
    if (!sound) return 1; /* a silent screen: the music plays on */
    /* the sound's handover and opening the output can take seconds: till then the page would still show */
    fill(0, 0, VIEW_W, VIEW_H, BG);
    text_mid(VIEW_W / 2, VIEW_H / 2, MIDDLE, "Starting\xe2\x80\xa6", 17, TEXT), screen_show();
    player_pause(); /* so the music waits, paused, when the sound goes back */
    *sound = has_cap("audio2") && sound_take();
    if (*sound) break_begin();
    return 1;
}

/* the break reminder (rest.c counts), over the whole screen */
void break_draw(void) {
    char lines[2][160];
    int half = (WIDE - 7) / 2, count = wrap("A few minutes' rest keeps your ears fair: tired ears score lower.", 15, WIDE - 48, lines, 2);
    fill(0, 0, VIEW_W, VIEW_H, BG);
    page_title("Time for a break", 0);
    text_mid(VIEW_W / 2, 78, MIDDLE, "20 minutes", 31 | BOLD, TEXT);
    text_mid(VIEW_W / 2, 106, MIDDLE, "of listening", 17, TEXT);
    for (int i = 0; i < count; ++i) text_mid(VIEW_W / 2, 148 + i * 20, MIDDLE, lines[i], 15, TEXT);
    key_card(EDGE, 211, half, 78, "Go on", "Centre", TEXT);
    key_card(EDGE + half + 7, 211, half, 78, "Leave", "Return", TEXT);
}

void run_end(const char *name) {
    break_end();
    sound_give();
    screen_close(); /* the last frame stays on screen until Q2 Pod draws its page again */
    LOG("%s: end", name);
}

void vol_init(vol_t *vol) {
    vol->level = vol->start = -1, vol->until = 0;
    if (has_cap("volume") && screen_input_ok()) volume_ask("?\n");
}

void vol_step(vol_t *vol, int steps) { vol_set(vol, vol->level + steps * VOL_STEP); }

void vol_set(vol_t *vol, int level) {
    char text[8];
    if (vol->level < 0) return;
    snprintf(text, sizeof text, "%d\n", level < 0 ? 0 : level > 100 ? 100 : level);
    volume_ask(text);
    vol->until = mono_ms() + VOLUME_MS; /* the box at once; its level as Pod answers */
}

int vol_event(vol_t *vol, const event_t *event) {
    if (event->kind != 'v') return 0;
    if (vol->level >= 0 && event->a != vol->level) vol->until = mono_ms() + VOLUME_MS;
    vol->level = event->a;
    if (vol->start < 0) vol->start = vol->level;
    out_gain(event->a, event->b);
    return 1;
}

void run_drain(vol_t *vol) {
    int held[4] = { 0 }, count = 0; /* down, and not up yet: the release is still to come, and would act alone */
    for (event_t event; screen_wait(0, &event);) {
        if (vol_event(vol, &event) || event.kind != 'k') continue;
        int at = 0;
        while (at < count && held[at] != event.a) ++at;
        if (event.act == 'd' && at == count && count < 4) held[count++] = event.a;
        if (event.act == 'u' && at < count) held[at] = held[--count];
    }
    for (int i = 0; i < count; ++i) screen_ignore(held[i]);
}

/* Q2 Pod takes a volume request only while Ear Lab has the sound, so its answer is awaited, half a
 * second at most. */
void vol_back(vol_t *vol, const char *name) {
    char message[8];
    if (vol->start < 0 || vol->level < 0 || vol->level == vol->start) return;
    LOG("%s: the volume back from %d to %d", name, vol->level, vol->start);
    snprintf(message, sizeof message, "%d\n", vol->start);
    volume_ask(message);
    for (long long end = mono_ms() + 500; vol->level != vol->start && mono_ms() < end;) {
        event_t event;
        if (screen_wait((int)(end - mono_ms()), &event)) vol_event(vol, &event);
    }
}

int vol_boxed(const vol_t *vol) { return mono_ms() < vol->until + 100; }

void vol_draw(const vol_t *vol) {
    if (vol->level >= 0 && mono_ms() < vol->until) volume_box(vol->level);
}

void run_end_keys(void) {
    enum { W = (WIDE - 6) / 2 };
    key_card(EDGE, 244, W, 48, "Run again", "Centre", TEXT);
    key_card(EDGE + WIDE - W, 244, W, 48, "Leave", "Return", TEXT);
}

void menu_draw(const char *title, int lost, const char *what, const char *const *rows, int count, int sel, const vol_t *vol) {
    enum { ROW = 44, STEP = ROW + 6 };
    char fit[300];
    int top = 291 - count * STEP + STEP - ROW; /* the last card ends where the glass's corners let it */
    page_title(title, 0);
    text_mid(32, 53, LEFT, lost ? "No sound" : "Paused", 18 | BOLD, TEXT);
    if (vol->level >= 0) text_mid(VIEW_W - 32, 53, RIGHT, "< and >: volume", 15, TEXT);
    text_mid(32, 76, LEFT, text_fit(what, 15, WIDE - 32, fit, sizeof fit), 15, TEXT);
    for (int i = 0; i < count; ++i) option_card(top + i * STEP, ROW, i == sel, rows[i], 0);
}

int play_again(const short *lr, int loop, const ab_cfg_t *cfg, int b, vol_t *vol, char *why, size_t room) {
    popup("Starting\xe2\x80\xa6"), screen_show(); /* opening an output can take seconds */
    int ok = play_start(lr, loop, cfg);
    if (ok) play_side(b);
    else snprintf(why, room, "%s", *play_error() ? play_error() : "The output didn't open");
    run_drain(vol); /* pressed meanwhile */
    return ok;
}

int out_watch(const char *name) {
    static unsigned u, c;
    static long long told;
    unsigned nu = out_underruns(), nc = out_clips();
    if (out_lost()) {
        popup("The output changed or was lost\nWaiting for it\xe2\x80\xa6");
        screen_show(), out_follow();
        return 1;
    }
    if (nu < u || nc < c) u = c = 0; /* counted again from a new play_start */
    if ((nu == u && nc == c) || mono_ms() - told < 1000) return 0;
    u = nu, c = nc, told = mono_ms();
    LOG("%s: output: %u underrun%s, %u sample%s clipped so far", name, u, u == 1 ? "" : "s", c, c == 1 ? "" : "s");
    return 0;
}
