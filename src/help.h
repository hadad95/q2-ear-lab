/* How it works (PLAN.md, phase 6): the getting-started pages, shown once before the first run, and
 * each mode's page, shown the first time that mode is opened. Both stay on the page's How it works
 * list. What has been shown is kept in app_dir/seen.txt, a key a line. */
#ifndef HELP_H
#define HELP_H
#include "modes.h"

#define HELP_PAGES 4
#define HELP_INTRO "intro"
#define HELP_FILE "seen.txt"

typedef struct {
    const char *head, *body;
} help_page_t;

typedef struct {
    const char *key, *title, *sub; /* sub: its row's line on the How it works list */
    int n;
    help_page_t page[HELP_PAGES];
    int tuning; /* listed under Tuning, not Training */
} help_t;

extern const help_t HELP[];
extern const int HELP_COUNT;

const help_t *help_find(const char *key);
/* the help for a training mode: "peakdip", "peak", "dip" or "words" */
const char *help_key(const drill_t *m);
/* 1 when key's help has been shown */
int help_seen(const char *key);
/* key's help recorded as shown; 1 when saved */
int help_mark(const char *key);

#endif
