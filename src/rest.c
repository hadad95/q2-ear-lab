/* The break reminder's count (run.h): listening time across runs, in tmp_dir/q2-ear-lab.session
 * as "<start> <last>", seconds on the monotonic clock, which runs on across processes until the Q2
 * restarts. On the host, $EARLAB_CLOCK_S moves the clock on, for the checks. */
#include "earlab.h"
#include "run.h"
#include <stdio.h>
#include <stdlib.h>

static long long now_s(void) {
#ifdef HOST
    const char *m = getenv("EARLAB_CLOCK_S");
    if (m) return mono_ms() / 1000 + atoll(m);
#endif
    return mono_ms() / 1000;
}

static long long brk_start, brk_last, brk_saved; /* seconds on the monotonic clock, which runs on
                                                  * across processes until the Q2 restarts */
static void brk_path(char *p, size_t n) { snprintf(p, n, "%s/q2-ear-lab.session", tmp_dir); }

static void brk_save(void) {
    char p[PATH_N], t[48];
    brk_path(p, sizeof p);
    int n = snprintf(t, sizeof t, "%lld %lld\n", brk_start, brk_last);
    file_put(p, t, (size_t)n, 0);
    brk_saved = brk_last;
}

void break_begin(void) {
    char p[PATH_N];
    brk_path(p, sizeof p);
    char *s = file_get(p, 0);
    long long now = now_s();
    if (!s || sscanf(s, "%lld %lld", &brk_start, &brk_last) != 2 || brk_last > now || now - brk_last >= BREAK_GAP_S)
        brk_start = brk_last = now;
    free(s);
    LOG("break: %lld s of listening so far", now - brk_start);
    brk_save();
}

void break_tick(void) {
    long long now = now_s();
    if (now - brk_last >= BREAK_GAP_S) brk_start = now, LOG("break: a pause long enough: counting again");
    brk_last = now;
    if (now - brk_saved >= 10) brk_save();
}

int break_due(void) {
    long long now = now_s();
    if (!brk_start || now - brk_start < BREAK_AFTER_S) return 0;
    LOG("break: %lld minutes of listening: suggesting a break", (now - brk_start) / 60);
    brk_start = brk_last = now;
    brk_save();
    return 1;
}

void break_end(void) {
    if (brk_start) brk_save(); /* brk_last as last heard: the silence before leaving is part of the pause */
}
