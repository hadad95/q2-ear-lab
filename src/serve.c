/* Adapted from q2-attune v1.2.0 (src/serve.c). */
/* The page's server: Ear Lab's lists over Q2SPOT/1 (q2-pod docs/librespot.md) on
 * tmp_dir/q2-ear-lab.browse.sock, one request a connection, one at a time; Q2 Pod draws the rows.
 * The socket handling and Q2SPOT/1's framing are adapted from q2-videos' serve.c. */
#include "earlab.h"
#include "help.h"
#include "history.h"
#include "modes.h"
#include "results.h"
#include "words.h"
#include <dirent.h>
#include <limits.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#define IDLE_MS 600000 /* no request this long, and no full-screen run up: the server ends itself */
#define REQ_MS 2000    /* a request is read, and its reply taken, within this */
#define HEAD_MAX 128   /* a reply's first two lines at most */

static volatile sig_atomic_t quit;
static void on_term(int sig) {
    (void)sig;
    quit = 1;
}

/* ---- Replies ------------------------------------------------------------------------------- */

typedef struct {
    char rows[REPLY_MAX - HEAD_MAX];
    size_t len;
    int count;
    const char *status;
    char msg[64], cursor[12]; /* as they go out: no tab, line end or % in them */
} rep_t;

static int q2_escape(const char *s, char *out, size_t room, size_t max) {
    size_t n = strlen(s), k = 0;
    if (n > max) /* cut before a character's first byte, never inside one */
        for (n = max; n && ((unsigned char)s[n] & 0xc0) == 0x80;) --n;
    for (size_t i = 0; i < n; ++i) {
        unsigned char c = (unsigned char)s[i];
        int esc = c == '%' || c == '\t' || c == '\n' || c == '\r';
        if (k + (esc ? 3 : 1) > room) return -1;
        if (esc)
            out[k++] = '%', out[k++] = "0123456789ABCDEF"[c >> 4],
            out[k++] = "0123456789ABCDEF"[c & 15];
        else
            out[k++] = (char)c;
    }
    return (int)k;
}

static int hex(char c) {
    return c >= '0' && c <= '9'                 ? c - '0'
           : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10
                                                : -1;
}

/* s with its %XX undone, in place; 0 when it is malformed or would hold a NUL */
static int q2_unescape(char *s) {
    char *o = s;
    for (; *s; ++o) {
        int v = *s != '%'                          ? (unsigned char)*s
                : hex(s[1]) >= 0 && hex(s[2]) >= 0 ? hex(s[1]) << 4 | hex(s[2])
                                                   : 0;
        if (!v) return 0;
        s += *s == '%' ? 3 : 1;
        *o = (char)v;
    }
    *o = 0;
    return 1;
}

/* A row added to the reply, with its position field (a field row's text to open with); 0 when it
 * has no room for it. */
static int row_at(rep_t *r, const char *kind, const char *uri, const char *title, const char *sub,
                  const char *ctx, const char *pos) {
    const char *f[] = { kind, uri, title, sub, ctx, pos };
    size_t at = r->len;
    if (r->count == ROWS_MAX) return 0;
    for (int i = 0; i < 6; ++i) {
        int k = at < sizeof r->rows ? q2_escape(f[i], r->rows + at, sizeof r->rows - at - 1,
                                                i == 2 || i == 3 ? TEXT_MAX : REQ_MAX)
                                    : -1;
        if (k < 0) return 0;
        at += (size_t)k;
        r->rows[at++] = i < 5 ? '\t' : '\n';
    }
    r->len = at;
    return ++r->count;
}

static int row(rep_t *r, const char *kind, const char *uri, const char *title, const char *sub,
               const char *ctx) {
    return row_at(r, kind, uri, title, sub, ctx, "");
}

static void fail(rep_t *r, const char *status, const char *msg) {
    r->status = status;
    snprintf(r->msg, sizeof r->msg, "%s", msg);
}

/* ---- Levels -------------------------------------------------------------------------------- */

/* The words Ear Lab can't do without, and the first of them this firmware lacks, else 0. */
static const char *missing_cap(void) {
    static const char *const NEED[] = { "screen", "audio2", "volume" };
    for (size_t i = 0; i < sizeof NEED / sizeof *NEED; ++i)
        if (!has_cap(NEED[i])) return NEED[i];
    return 0;
}

/* ---- Results ----------------------------------------------------------------------------------- */

/* history.csv read back, again only when it changed */
static const results_t *results(void) {
    static results_t res;
    static struct stat seen;
    static int have;
    char path[PATH_N];
    struct stat st;
    snprintf(path, sizeof path, "%s/" HISTORY_FILE, app_dir);
    if (stat(path, &st)) memset(&st, 0, sizeof st);
    if (have && st.st_size == seen.st_size && st.st_mtime == seen.st_mtime) return &res;
    long long t0 = mono_ms();
    results_read(&res);
    seen = st, have = 1;
    LOG("results: %lld bytes of history read in %lld ms: %d levels", (long long)st.st_size, mono_ms() - t0, res.n);
    return &res;
}

/* "2026-12-13T14:05:00" as "13 Dec 14:05" */
static void when_text(const char *iso, char *out, size_t n) {
    static const char *const MON[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
    int y, mo, d, h, mi;
    if (sscanf(iso, "%d-%d-%dT%d:%d", &y, &mo, &d, &h, &mi) == 5 && mo >= 1 && mo <= 12)
        snprintf(out, n, "%d %s %02d:%02d", d, MON[mo - 1], h, mi);
    else
        snprintf(out, n, "%.20s", iso);
}

static const char *level_title(const level_sum_t *l) { return l->m ? l->m->title : FIXIT_TITLE; }

/* "results": each level run, with its last and best */
static void results_page(rep_t *r) {
    const results_t *res = results();
    char sub[200], last[32], best[32];
    for (int i = 0; i < res->n; ++i) {
        const level_sum_t *l = &res->level[i];
        const run_sum_t *b = results_best(l), *s = &l->run[(l->runs < RESULTS_RUNS ? l->runs : RESULTS_RUNS) - 1];
        results_text(l, s, last, sizeof last);
        if (b) results_text(l, b, best, sizeof best);
        snprintf(sub, sizeof sub, "%s%slast %s%s%s \xc2\xb7 %d run%s", l->m ? l->m->level : "", l->m ? " \xc2\xb7 " : "", last,
                 b ? ", best " : "", b ? best : "", l->runs, l->runs == 1 ? "" : "s");
        row(r, "list", "level", level_title(l), sub, l->key);
    }
    if (!res->n) row(r, "info", "", "Nothing yet", "Finish a run to see your scores here", "");
}

static const char *ended(const level_sum_t *l, const run_sum_t *s) {
    if (!l->m) return "";
    return s->done == STAIR_CONVERGED ? "" : s->done == STAIR_FLOOR ? ", heard even the smallest change"
           : s->done == STAIR_CAP    ? ", missed even the biggest change"
           : s->done == STAIR_LONG   ? ", reached the trial limit"
                                     : ", ended early";
}

/* "level KEY": a level's chart, best, hardest bands and latest runs */
static void level_page(rep_t *r, const char *key) {
    const level_sum_t *l = results_find(results(), key);
    char t[64], v[32], sub[200];
    if (!l) return fail(r, "error", "No results for that");
    int n = l->runs < RESULTS_RUNS ? l->runs : RESULTS_RUNS, valued = 0;
    for (int i = 0; i < n; ++i) valued += l->run[i].value >= 0;
    if (valued >= 2)
        row(r, "screen", "chart", "Progress", l->m ? "Your threshold, run by run" : "How much you fixed, run by run", key);
    const run_sum_t *b = results_best(l);
    if (b) {
        results_text(l, b, v, sizeof v), when_text(b->when, t, sizeof t);
        snprintf(sub, sizeof sub, "%s, %s", v, t);
        row(r, "info", "", "Best", sub, "");
    }
    const band_sum_t *h[RESULTS_BANDS];
    int nh = results_hardest(l, h, RESULTS_BANDS);
    snprintf(sub, sizeof sub, "Shown once each has had %d tries", BAND_ENOUGH);
    if (nh) {
        char name[32];
        if (l->m && l->m->kind == MODE_WORD) snprintf(name, sizeof name, "%s", h[0]->name);
        else hz_text(atof(h[0]->name), name, sizeof name);
        snprintf(sub, sizeof sub, "Hardest: %s", name);
    }
    row(r, "list", "hardest", l->m && l->m->kind == MODE_WORD ? "Hardest words" : "Hardest bands", sub, key);
    for (int i = n - 1; i >= 0 && i >= n - 10; --i) { /* the latest ten, newest first */
        const run_sum_t *s = &l->run[i];
        when_text(s->when, t, sizeof t), results_text(l, s, v, sizeof v);
        snprintf(sub, sizeof sub, "%s \xc2\xb7 %d of %d right%s", v, s->right, s->trials,
                 ended(l, s));
        row(r, "info", "", t, sub, "");
    }
}

/* "hardest KEY": a level's bands or words by how often they were right, the hardest first */
static void hardest_page(rep_t *r, const char *key) {
    const level_sum_t *l = results_find(results(), key);
    if (!l) return fail(r, "error", "No results for that");
    const band_sum_t *h[RESULTS_BANDS];
    char name[32], sub[64];
    int nh = results_hardest(l, h, RESULTS_BANDS);
    for (int i = 0; i < nh; ++i) {
        if (l->m && l->m->kind == MODE_WORD) snprintf(name, sizeof name, "%s", h[i]->name);
        else hz_text(atof(h[i]->name), name, sizeof name);
        snprintf(sub, sizeof sub, "%d%% right in %d tries", (int)lround(100.0 * h[i]->right / h[i]->n), h[i]->n);
        row(r, "info", "", name, sub, "");
    }
    if (!nh) {
        snprintf(sub, sizeof sub, "Each shows once it has had %d tries", BAND_ENOUGH);
        row(r, "info", "", "Not enough trials yet", sub, "");
    }
}

static void menu(rep_t *r) {
    static const char *logged; /* a missing word is logged once, not at every ask */
    char name[PATH_N + 16];
    const char *miss = missing_cap();
    if (miss) {
        if (miss != logged) LOG("caps: no \"%s\": asking for a Q2 Pod update", miss);
        logged = miss;
        row(r, "info", "", "Needs a newer Q2 Pod", "Update to Q2 Pod 2.0.0 or later", "");
        row(r, "list", "about", "About", "", "");
        return;
    }
    material_t m;
    material_get(&m);
    row(r, "list", "material", "Sound source", material_name(&m, name, sizeof name), "");
    const drill_t *pd = mode_find("peakdip");
    row(r, "screen", "train", pd->title, "Was a range turned up or down?", pd->key);
    row(r, "list", "peaks", "Find the peak", "Which range was turned up?", "");
    row(r, "list", "dips", "Find the dip", "Which range was turned down? Harder", "");
    row(r, "list", "words", "Name the change", "Warmer? Brighter? Boxy? Pick the word", "");
    row(r, "screen", "fixit", FIXIT_TITLE, "A hidden peak or dip: undo it with your own EQ", "");
    row(r, "screen", "listen", "Hear a graph", "Hear how EQ curves sound, no score", "graph");
    row(r, "screen", "listen", "A/B check", "Switch between flat and a test EQ", "");
    const results_t *res = results();
    int runs = 0;
    for (int i = 0; i < res->n; ++i) runs += res->level[i].runs;
    snprintf(name, sizeof name, runs ? "%d run%s so far: scores and progress" : "Nothing yet", runs, runs == 1 ? "" : "s");
    row(r, "list", "results", "Results", name, "");
    row(r, "list", "howto", "How it works", "Getting started, and each mode", "");
    row(r, "list", "about", "About", "", "");
}

/* "howto": the help's topics (help.h), each a screen */
static void howto(rep_t *r) {
    for (int i = 0; i < HELP_COUNT; ++i) row(r, "screen", "help", HELP[i].title, HELP[i].sub, HELP[i].key);
}

/* "peaks", "dips", "words": a mode's levels, each a run */
static void levels(rep_t *r, int kind, int sign) {
    for (int i = 0; i < MODE_COUNT; ++i)
        if (MODES[i].kind == kind && MODES[i].sign == sign) row(r, "screen", "train", MODES[i].level, "", MODES[i].key);
}

/* ---- The material ------------------------------------------------------------------------------ */

static void material(rep_t *r) {
    material_t m;
    char path[PATH_N], title[256], name[PATH_N + 32];
    material_get(&m);
    const char *in_use = "In use";
    row(r, "action", "mat", "Whole card", m.kind == MAT_CARD ? in_use : "Random songs from anywhere on the card", "card");
    row(r, "list", "folders", "One folder", m.kind == MAT_FOLDER ? material_name(&m, name, sizeof name) : "Random songs from a folder you pick", "");
    int playing = has_cap("player") && playing_song(path, sizeof path, title, sizeof title);
    snprintf(name, sizeof name, "%s%s%s", m.kind == MAT_LAST ? "In use: " : "", playing ? "playing now, " : "",
             playing ? (*title ? title : path) : "Nothing is playing right now");
    row(r, "action", "mat", "Last song played", name, "last");
    row(r, "action", "mat", "Pink noise", m.kind == MAT_NOISE ? "In use: the easiest, covers every band" : "The easiest: a steady sound that covers every band", "noise");
}

static void mat(rep_t *r, const char *what) {
    material_t m = { 0 };
    char name[PATH_N + 16];
    if (!strcmp(what, "card")) m.kind = MAT_CARD;
    else if (!strcmp(what, "last")) m.kind = MAT_LAST;
    else if (!strcmp(what, "noise")) m.kind = MAT_NOISE;
    else return fail(r, "bad", "Bad request");
    if (!material_set(&m)) return fail(r, "error", write_error());
    snprintf(r->msg, sizeof r->msg, "%.60s", material_name(&m, name, sizeof name));
}

typedef struct {
    char name[256];
} entry_t;

static int entry_cmp(const void *a, const void *b) { return strcasecmp(((const entry_t *)a)->name, ((const entry_t *)b)->name); }

/* "folders [DIR] [CURSOR]": "Use this folder" for DIR (not the card's root), then its folders */
static void folders(rep_t *r, int args, char **a) {
    char root[PATH_N], real[PATH_MAX], path[PATH_MAX + 260];
    const char *dir = args && a[0][0] == '/' ? a[0] : 0;
    const char *cur = args && a[args - 1][0] != '/' ? a[args - 1] : 0;
    int from = cur ? atoi(cur) : 0;
    card_root(root, sizeof root);
    if (!on_card(dir ? dir : root, real)) return fail(r, "error", "That folder isn't on the card");
    DIR *d = opendir(real);
    if (!d) return fail(r, "error", "Couldn't read that folder");
    entry_t *e = 0;
    int n = 0, cap = 0;
    for (struct dirent *de; (de = readdir(d));) {
        struct stat st;
        if (de->d_name[0] == '.' || system_dir(de->d_name)) continue; /* hidden, the app folders among them */
        snprintf(path, sizeof path, "%s/%s", real, de->d_name);
        if (stat(path, &st) || !S_ISDIR(st.st_mode)) continue;
        if (n == cap) {
            entry_t *m = realloc(e, sizeof *e * (size_t)(cap = cap ? 2 * cap : 64));
            if (!m) break;
            e = m;
        }
        snprintf(e[n++].name, sizeof e->name, "%s", de->d_name);
    }
    closedir(d);
    if (n) qsort(e, (size_t)n, sizeof *e, entry_cmp);
    if (!from && dir && strcmp(real, root)) {
        const char *b = strrchr(real, '/');
        row(r, "action", "matdir", "Use this folder", b ? b + 1 : real, real);
    }
    int i = from < 0 ? 0 : from;
    for (; i < n; ++i) {
        snprintf(path, sizeof path, "%s/%s", real, e[i].name);
        if (!row(r, "list", "folders", e[i].name, "", path)) break;
    }
    if (i < n) /* the rest on the next page, which Q2 Pod asks for itself with "pages" */
        snprintf(r->cursor, sizeof r->cursor, "%d", i), snprintf(r->msg, sizeof r->msg, "%s", has_cap("pages") ? "pages" : "");
    if (!n && !r->count) row(r, "info", "", "No folders here", "", "");
    free(e);
}

static void matdir(rep_t *r, const char *dir) {
    char real[PATH_MAX], name[PATH_N + 16];
    struct stat st;
    material_t m = { MAT_FOLDER, "" };
    if (!on_card(dir, real) || stat(real, &st) || !S_ISDIR(st.st_mode) || strlen(real) >= sizeof m.dir)
        return fail(r, "error", "That folder isn't on the card");
    memcpy(m.dir, real, strlen(real) + 1); /* its length checked above */
    if (!material_set(&m)) return fail(r, "error", write_error());
    material_name(&m, name, sizeof name);
    for (char *c = name; *c; ++c) /* the message goes out as it is: none of these in it */
        if (*c == '%' || *c == '\t' || *c == '\n' || *c == '\r') *c = ' ';
    snprintf(r->msg, sizeof r->msg, "%.60s", name);
}

/* The research the app is built on (PLAN.md, Research basis), as the About page lists it. */
static void about(rep_t *r) {
    static const char *const SRC[][2] = {
        { "Olive 1994", "A method for training listeners (AES)" },
        { "Olive 2001", "A new listener training software application (AES)" },
        { "Olive", "Trained and untrained listeners (Harman)" },
        { "B\xc3\xbc" "cklein 1981", "The audibility of frequency response irregularities (JAES)" },
        { "Toole & Olive 1988", "The modification of timbre by resonances (JAES)" },
        { "Levitt 1971", "Transformed up-down methods in psychoacoustics (JASA)" },
        { "ITU-R BS.1770", "Loudness measurement" },
        { "Corey", "Audio Production and Critical Listening (Focal Press)" },
    };
    row(r, "info", "", "Ear Lab", "Version " VERSION, "");
    row(r, "info", "", "Ear training for EQ", "Learn to hear and name changes in tone", "");
    row(r, "info", "", "Not a hearing test", "A training tool, played with your own music", "");
    row(r, "info", "", "Listening level", "Comfortable, like everyday listening: the same each time", "");
    row(r, "info", "", "Controls in a run", "Play/Pause: A or B \xc2\xb7 < and >: volume \xc2\xb7 Return: menu", "");
    for (size_t i = 0; i < sizeof SRC / sizeof *SRC; ++i) row(r, "info", "", SRC[i][0], SRC[i][1], "");
    row(r, "info", "", "Not affiliated with Harman", "Its levels and scores are Ear Lab's own", "");
    row(r, "info", "", "License", "GPL-3.0", "");
}

static void op_menu(rep_t *r, int args, char **a) { menu(r); }
static void op_about(rep_t *r, int args, char **a) { about(r); }
static void op_howto(rep_t *r, int args, char **a) { howto(r); }
static void op_peaks(rep_t *r, int args, char **a) { levels(r, MODE_BAND, 1); }
static void op_results(rep_t *r, int args, char **a) { results_page(r); }
static void op_level(rep_t *r, int args, char **a) { level_page(r, a[0]); }
static void op_hardest(rep_t *r, int args, char **a) { hardest_page(r, a[0]); }
static void op_dips(rep_t *r, int args, char **a) { levels(r, MODE_BAND, -1); }
static void op_words(rep_t *r, int args, char **a) { levels(r, MODE_WORD, 0); }
static void op_material(rep_t *r, int args, char **a) { material(r); }
static void op_mat(rep_t *r, int args, char **a) { mat(r, a[0]); }
static void op_matdir(rep_t *r, int args, char **a) { matdir(r, a[0]); }

/* The page's ops: their arguments, at least and at most, and whether they need Q2 Pod's caps
 * (the page shows what's missing till then). */
static const struct {
    const char *op;
    int min, max, caps;
    void (*run)(rep_t *r, int args, char **a);
} OPS[] = {
    { "menu", 0, 1, 0, op_menu },         { "about", 0, 0, 0, op_about },
    { "howto", 0, 1, 1, op_howto },
    { "peaks", 0, 1, 1, op_peaks },       { "dips", 0, 1, 1, op_dips },
    { "words", 0, 1, 1, op_words },       { "material", 0, 1, 1, op_material },
    { "results", 0, 1, 1, op_results },   { "level", 1, 1, 1, op_level },
    { "hardest", 1, 1, 1, op_hardest },
    { "mat", 1, 1, 1, op_mat },           { "folders", 0, 2, 1, folders },
    { "matdir", 1, 1, 1, op_matdir },
};

static void handle(rep_t *r, const char *op, int args, char **a) {
    for (size_t i = 0; i < sizeof OPS / sizeof *OPS; ++i) {
        if (strcmp(op, OPS[i].op)) continue;
        if (args >= OPS[i].min && args <= OPS[i].max && (!OPS[i].caps || !missing_cap())) return OPS[i].run(r, args, a);
        LOG("request: bad op \"%.40s\"", op);
        return fail(r, "bad", "Bad request");
    }
    LOG("request: unsupported op \"%.40s\"", op);
    fail(r, "unsupported", "Not supported");
}

size_t serve_reply(const char *req, size_t n, char *out) {
    static char text[REQ_MAX + 1];
    static rep_t r;
    char *f[5] = { 0 }, *id = "0";
    int k = 0;
    r.len = 0, r.count = 0, r.status = "ok", r.msg[0] = r.cursor[0] = 0;
    if (n > 9 && n <= REQ_MAX && !memcmp(req, "Q2SPOT/1\n", 9) && !memchr(req, 0, n)) {
        memcpy(text, req + 9, n - 9);
        text[n - 9] = 0;
        text[strcspn(text, "\n")] = 0; /* the request is its one line */
        for (char *s = text; s && k < 5;) f[k++] = strsep(&s, "\t");
        for (int i = 0; i < k; ++i)
            if (!q2_unescape(f[i])) k = 0;
    }
    /* the id, Q2 Pod's request number, is sent back; an op has two arguments at most */
    if (k < 2 || k > 4 || !*f[0] || strlen(f[0]) > 10 || f[0][strspn(f[0], "0123456789")])
        fail(&r, "bad", "Bad request");
    else
        id = f[0], handle(&r, f[1], k - 2, f + 2);
    size_t head = (size_t)snprintf(out, HEAD_MAX, "Q2SPOT/1\n%s\t%s\t%s\t%s\n", id, r.status, r.msg,
                                   r.cursor);
    memcpy(out + head, r.rows, r.len);
    return head + r.len;
}

/* ---- The socket ---------------------------------------------------------------------------- */

/* One connection: Q2 Pod writes its request and shuts its side; the reply, and the close. */
static void answer(int fd) {
    static char req[REQ_MAX + 1], out[REPLY_MAX];
    struct pollfd p = { fd, POLLIN, 0 };
    struct timeval tv = { REQ_MS / 1000, 0 };
    long long end = mono_ms() + REQ_MS, left;
    size_t n = 0, len, sent = 0;
    ssize_t k = 1;
    while (!quit && n < sizeof req && (left = end - mono_ms()) > 0 && poll(&p, 1, (int)left) > 0 &&
           (k = read(fd, req + n, sizeof req - n)) > 0)
        n += (size_t)k;
    len = serve_reply(req, k ? 0 : n, out); /* a request that never ended is no request */
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    while (!quit && sent < len && (k = send(fd, out + sent, len - sent, MSG_NOSIGNAL)) > 0)
        sent += (size_t)k;
    close(fd);
}

int serve_main(void) {
    struct sockaddr_un addr = { .sun_family = AF_UNIX };
    struct sigaction sa = { .sa_handler = on_term }; /* no SA_RESTART: a TERM ends a wait */
    long long idle = IDLE_MS;
#ifdef HOST
    if (getenv("EARLAB_IDLE_MS")) idle = atoll(getenv("EARLAB_IDLE_MS"));
#endif
    sigaction(SIGTERM, &sa, 0), sigaction(SIGINT, &sa, 0);
    signal(SIGPIPE, SIG_IGN);
    prctl(PR_SET_PDEATHSIG, SIGTERM); /* the launcher gone: end as on its TERM */
    if (snprintf(addr.sun_path, sizeof addr.sun_path, "%s/q2-ear-lab.browse.sock", tmp_dir) >=
        (int)sizeof addr.sun_path)
        return 1;
    unlink(addr.sun_path);
    int listener = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (listener < 0 || bind(listener, (struct sockaddr *)&addr, sizeof addr) ||
        listen(listener, 4)) {
        LOG("serve: can't listen on %s", addr.sun_path);
        return 1;
    }
    char path[PATH_N];
    snprintf(path, sizeof path, "%s/q2-addon.caps", tmp_dir);
    char *caps = file_get(path, 0);
    LOG("serve: Ear Lab %s, uid %d, caps: %s", VERSION, (int)getuid(),
        caps ? caps[strcspn(caps, "\n")] = 0, caps : "(no caps file: Q2 Pod too old)");
    free(caps);

    for (long long last = mono_ms(); !quit;) {
        struct pollfd p = { listener, POLLIN, 0 };
        int fd;
        if (poll(&p, 1, 250) > 0 && (fd = accept(listener, 0, 0)) >= 0) answer(fd), last = mono_ms();
        if (mono_ms() - last < idle) continue;
        if (!run_held()) break;
        last = mono_ms(); /* a full-screen run is up: its page is silent, not gone */
    }
    LOG("serve: %s", quit ? "stopped" : "idle, ending");
    close(listener);
    unlink(addr.sun_path);
    return 0;
}
