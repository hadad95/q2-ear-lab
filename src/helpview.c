/* How it works on the screen (help.h, run.h): a topic's pages, one at a time. Before a run, the
 * getting-started pages the first time any run starts, and a mode's page the first time it is
 * opened; and from the page's How it works list ($Q2_URI "help", $Q2_CONTEXT the topic's key), a
 * silent screen: the music plays on. Centre goes on; Return goes back a page, and on the first one
 * leaves, or skips the getting-started pages. */
#include "earlab.h"
#include "help.h"
#include "run.h"
#include <stdio.h>
#include <stdlib.h>

#define BODY_PX 17
#define BODY_LINE 24
#define BODY_LINES 6
#define HELP_IDLE_MS (10 * 60000)

/* last: what Centre does on the last page ("Start", "Next" or "Done"); leave: Return on the first page leaves */
static void draw(const help_t *h, int i, const char *last, int leave) {
    char place[16], lines[BODY_LINES][160];
    int half = (WIDE - 7) / 2;
    fill(0, 0, VIEW_W, VIEW_H, BG);
    snprintf(place, sizeof place, "%d/%d", i + 1, h->n);
    page_title("How it works", h->n > 1 ? place : 0);
    card(EDGE, CARDS_TOP, WIDE, 188, 14, 0);
    text_mid(32, 58, LEFT, h->page[i].head, 18 | BOLD, TEXT);
    int count = wrap(h->page[i].body, BODY_PX, WIDE - 32, lines, BODY_LINES);
    for (int k = 0; k < count; ++k) text_mid(32, 89 + k * BODY_LINE, LEFT, lines[k], BODY_PX, TEXT);
    key_card(EDGE, 229, half, 60, i < h->n - 1 ? "Next" : last, "Centre", TEXT);
    key_card(EDGE + half + 7, 229, half, 60, i ? "Back" : leave ? "Leave" : "Skip", "Return", TEXT);
    screen_show();
}

/* key's pages until the last is passed (1), skipped (1) or the run is ended (0). leave: Return on
 * the first page leaves rather than skips. */
static int show(const help_t *h, const char *last, int leave) {
    int i = 0, down = 0; /* down: the key last pressed here, so a release whose press opened the run is no answer */
    long long idle = mono_ms();
    LOG("help: %s", h->key);
    draw(h, i, last, leave);
    while (!run_quit) {
        event_t e;
        if (mono_ms() - idle > HELP_IDLE_MS) return run_quit = 1, 0;
        if (!screen_wait(1000, &e) || e.kind != 'k') continue;
        idle = mono_ms();
        if (e.act == 'd') down = e.a;
        if (e.act != 'u' || e.a != down) continue;
        down = 0;
        if (e.a == KEY_CENTRE) {
            if (++i == h->n) return 1;
        } else if (e.a == KEY_RETURN) {
            if (!i) return leave ? (run_quit = 1, 0) : 1;
            --i;
        } else {
            continue;
        }
        draw(h, i, last, leave);
    }
    return 0;
}

int help_first(const char *key) {
    const help_t *intro = help_find(HELP_INTRO), *h = help_find(key);
    int mode = h && !help_seen(key), first = intro && !help_seen(HELP_INTRO);
    if (first) {
        help_mark(HELP_INTRO);
        if (!show(intro, mode ? "Next" : "Start", 0)) return 0;
    }
    if (mode) {
        help_mark(key);
        if (!show(h, "Start", 1)) return 0;
    }
    return 1;
}

int help_main(int argc, char **argv) {
    const help_t *h = help_find(getenv("Q2_CONTEXT"));
    if (!run_begin("help", argc, argv, 0)) return 1;
    if (h) show(h, "Done", 1);
    else LOG("help: no topic \"%s\"", getenv("Q2_CONTEXT") ? getenv("Q2_CONTEXT") : "");
    run_end("help");
    return 0;
}
