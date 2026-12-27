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
    fill(0, 0, VIEW_W, VIEW_H, BG), centred(VIEW_H / 2 - 9, "Starting\xe2\x80\xa6", 18, HINT, 300), screen_show();
    player_pause(); /* so the music waits, paused, when the sound goes back */
    *sound = has_cap("audio2") && sound_take();
    if (*sound) break_begin();
    return 1;
}

/* the break reminder's box (rest.c counts) */
void break_draw(void) {
    popup("20 minutes of listening.\nA few minutes' rest keeps your ears fair: tired ears score lower.");
    fill(0, HINT_Y - 2, VIEW_W, VIEW_H - HINT_Y + 2, BG);
    footer("Centre: go on \xc2\xb7 Return: leave");
}

void run_end(const char *name) {
    break_end();
    sound_give();
    screen_close(); /* the last frame stays on screen until Q2 Pod draws its page again */
    LOG("%s: end", name);
}

void vol_init(vol_t *v) {
    v->level = v->start = -1, v->until = 0;
    if (has_cap("volume") && screen_input_ok()) volume_ask("?\n");
}

void vol_step(vol_t *v, int d) {
    char t[8];
    if (v->level < 0) return;
    int l = v->level + d * VOL_STEP;
    l = l < 0 ? 0 : l > 100 ? 100 : l;
    snprintf(t, sizeof t, "%d\n", l);
    volume_ask(t);
    v->until = mono_ms() + VOLUME_MS; /* the box at once; its level as Pod answers */
}

int vol_event(vol_t *v, const event_t *e) {
    if (e->kind != 'v') return 0;
    if (v->level >= 0 && e->a != v->level) v->until = mono_ms() + VOLUME_MS;
    v->level = e->a;
    if (v->start < 0) v->start = v->level;
    out_gain(e->a, e->b);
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

int vol_boxed(const vol_t *v) { return mono_ms() < v->until + 100; }

void vol_draw(const vol_t *v) {
    if (v->level >= 0 && mono_ms() < v->until) volume_box(v->level);
}

void menu_draw(const char *const *rows, int n, int sel, const vol_t *v) {
    fill(0, ROW_Y - 4, VIEW_W, HINT_Y - ROW_Y + 2, BG);
    for (int i = 0; i < n; ++i) list_row(ROW_Y + i * ROW_H, i == sel, 0, rows[i], 0, 0);
    if (v->level >= 0) centred(ROW_Y + n * ROW_H + 12, "< and >: volume", 15, HINT, 290);
}

void out_watch(const char *name) {
    static unsigned u, c;
    static long long told;
    unsigned nu = out_underruns(), nc = out_clips();
    if (nu < u || nc < c) u = c = 0; /* counted again from a new play_start */
    if ((nu == u && nc == c) || mono_ms() - told < 1000) return;
    u = nu, c = nc, told = mono_ms();
    LOG("%s: output: %u underrun%s, %u sample%s clipped so far", name, u, u == 1 ? "" : "s", c, c == 1 ? "" : "s");
}
