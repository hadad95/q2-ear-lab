/* Adapted from q2-attune v1.2.0 (src/serve.c). */
/* The page's server: Ear Lab's lists over Q2SPOT/1 (q2-pod docs/librespot.md) on
 * tmp_dir/q2-ear-lab.browse.sock, one request a connection, one at a time; Q2 Pod draws the rows.
 * The socket handling and Q2SPOT/1's framing are adapted from q2-videos' serve.c. */
#include "earlab.h"
#include "eq.h"
#include "help.h"
#include "history.h"
#include "modes.h"
#include "profile.h"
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
#define HEAD_MAX 256   /* a reply's first two lines at most */
#define EQ_FRESH_MS 5000 /* Pod's EQ shown from an answer this old at most; else asked again */

static volatile sig_atomic_t quit;
static void on_term(int sig) {
    (void)sig;
    quit = 1;
}

eq_t serve_eq;

/* ---- Replies ------------------------------------------------------------------------------- */

typedef struct {
    char rows[REPLY_MAX - HEAD_MAX];
    size_t len;
    int count;
    const char *status;
    char msg[64], cursor[12]; /* msg is escaped as it goes out; no tab, line end or % in cursor */
} rep_t;

#define CTX_MAX 398 /* a row's context as Q2 Pod keeps it, escaped (its args[400], after a tab) */

/* s's length, at most max: cut before a character's first byte, never inside one */
static size_t cut(const char *s, size_t max) {
    size_t len = strlen(s);
    if (len > max)
        for (len = max; len && ((unsigned char)s[len] & 0xc0) == 0x80;) --len;
    return len;
}

static int escaped(char c) { return c == '%' || c == '\t' || c == '\n' || c == '\r'; } /* as three bytes */

static int q2_escape(const char *s, char *out, size_t room, size_t max) {
    size_t n = cut(s, max), k = 0;
    for (size_t i = 0; i < n; ++i) {
        unsigned char c = (unsigned char)s[i];
        int esc = escaped(s[i]);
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

/* ---- Contexts too long for Q2 Pod ----------------------------------------------------------- */

/* It drops a row's context past CTX_MAX. Such a one goes as a short name, "/#" and its hash, which no file of the
 * card's has, and is kept in tmp_dir/q2-ear-lab.contexts, "<name> <context, escaped>" a line, for the request
 * that brings it back, to a later server too. */
#define LONG_FILE_MAX (256 * 1024) /* the file starts again past this: many times a page */

static void long_path(char *path) { snprintf(path, PATH_N, "%s/q2-ear-lab.contexts", tmp_dir); }

/* the line of name in all, or 0 */
static char *long_line(char *all, const char *name) {
    size_t len = strlen(name);
    for (char *line = all; line && *line; line = strchr(line, '\n'), line += line != 0)
        if (!strncmp(line, name, len) && line[len] == ' ') return line;
    return 0;
}

static const char *long_keep(const char *ctx, char *name, size_t room) {
    static char line[3 * REQ_MAX];
    char path[PATH_N];
    unsigned long long hash = 14695981039346656037ull; /* FNV-1a */
    size_t size = 0;
    for (const char *c = ctx; *c; ++c) hash = (hash ^ (unsigned char)*c) * 1099511628211ull;
    snprintf(name, room, "/#%016llx", hash);
    int head = snprintf(line, sizeof line, "%s ", name), len = q2_escape(ctx, line + head, sizeof line - (size_t)head - 1, REQ_MAX);
    if (len < 0) return ctx;
    len += head, line[len++] = '\n';
    long_path(path);
    char *all = file_get(path, &size);
    int there = long_line(all, name) != 0, add = all && size < LONG_FILE_MAX;
    free(all);
    if (there) return name;
    FILE *file = fopen(path, add ? "a" : "w");
    int ok = file && fwrite(line, 1, (size_t)len, file) == (size_t)len;
    if (file) ok &= !fclose(file);
    return ok ? name : ctx;
}

/* arg as it was given to a row: 0 for a short name whose context isn't there any more */
static char *long_back(char *arg) {
    static char back[2][REQ_MAX + 1]; /* an op has two arguments at most */
    static int turn;
    char path[PATH_N], *line;
    if (strncmp(arg, "/#", 2)) return arg;
    long_path(path);
    char *all = file_get(path, 0), *out = 0;
    if ((line = long_line(all, arg))) {
        out = back[turn = !turn], line = strchr(line, ' ') + 1;
        snprintf(out, sizeof back[0], "%.*s", (int)strcspn(line, "\n"), line);
        if (!q2_unescape(out)) out = 0;
    }
    free(all);
    return out;
}

static size_t escaped_len(const char *s) {
    size_t len = 0;
    for (; *s; ++s) len += escaped(*s) ? 3 : 1;
    return len;
}

/* A row added to the reply, with its position field (a field row's text to open with); 0 when it
 * has no room for it. */
static int row_at(rep_t *r, const char *kind, const char *uri, const char *title, const char *sub,
                  const char *ctx, const char *pos) {
    char name[24];
    size_t at = r->len;
    if (r->count == ROWS_MAX) return 0;
    if (escaped_len(ctx) > CTX_MAX) ctx = long_keep(ctx, name, sizeof name);
    const char *f[] = { kind, uri, title, sub, ctx, pos };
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

/* The message naming something of the user's */
static void say(rep_t *r, const char *what, const char *name, size_t max) {
    snprintf(r->msg, sizeof r->msg, "%s%.*s", what, (int)cut(name, max), name);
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

/* "menu": the app's first list */
static void menu(rep_t *r) {
    static const char *logged; /* a missing word is logged once, not at every ask */
    const char *miss = missing_cap();
    if (miss) {
        if (miss != logged) LOG("caps: no \"%s\": asking for a Q2 Pod update", miss);
        logged = miss;
        row(r, "info", "", "Needs a newer Q2 Pod", "Update to Q2 Pod 2.0.0 or later", "");
        row(r, "list", "about", "About", "", "");
        return;
    }
    row(r, "list", "tune", "Tuning", "Set the EQ to your ears and your IEMs", "");
    row(r, "list", "training", "Training", "Learn to hear and name changes in tone", "");
    row(r, "list", "about", "About", "", "");
}

/* "training": the exercises, then their results, what they play and their help */
static void training(rep_t *r) {
    char name[PATH_N + 16];
    row(r, "list", "ranges", "Find the range", "Which part was turned up or down?", "");
    row(r, "list", "words", "Name the change", "Warmer? Brighter? Boxy? Pick the word", "");
    row(r, "screen", "fixit", FIXIT_TITLE, "A hidden peak or dip: undo it with your own EQ", "");
    row(r, "list", "listening", "Just listen", "EQ curves and test EQs, no score", "");
    const results_t *res = results();
    int runs = 0;
    for (int i = 0; i < res->n; ++i) runs += res->level[i].runs;
    snprintf(name, sizeof name, runs ? "%d run%s so far: scores and progress" : "Nothing yet", runs, runs == 1 ? "" : "s");
    row(r, "list", "results", "Results", name, "");
    material_t m;
    material_get(&m);
    row(r, "list", "material", "Sound source", material_name(&m, name, sizeof name), "");
    row(r, "list", "howto", "How it works", "Getting started, and each mode", "");
}

/* "ranges": Find the range */
static void ranges(rep_t *r) {
    const drill_t *pd = mode_find("peakdip");
    row(r, "screen", "train", pd->title, "Was a range turned up or down?", pd->key);
    row(r, "list", "peaks", "Find the peak", "Which range was turned up?", "");
    row(r, "list", "dips", "Find the dip", "Which range was turned down? Harder", "");
}

/* "listening": Just listen */
static void listening(rep_t *r) {
    row(r, "screen", "listen", "Hear a graph", "Hear how EQ curves sound", "graph");
    row(r, "screen", "listen", "A/B check", "Switch between flat and a test EQ", "");
}

/* "howto": the help's topics (help.h), each a screen: training's, or with "tuning" Tuning's */
static void howto(rep_t *r, int tuning) {
    for (int i = 0; i < HELP_COUNT; ++i)
        if (HELP[i].tuning == tuning) row(r, "screen", "help", HELP[i].title, HELP[i].sub, HELP[i].key);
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
    int playing = has_cap("player") && playing_song(path, sizeof path, title, sizeof title, 0);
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
    say(r, "", material_name(&m, name, sizeof name), 60);
}

typedef struct {
    char name[256];
    int dir;
} entry_t;

static int entry_cmp(const void *one, const void *other) {
    const entry_t *first = one, *second = other;
    return first->dir != second->dir ? second->dir - first->dir : strcasecmp(first->name, second->name);
}

/* real's folders, and its songs too when songs is set, folders first, each by name: malloc'd into *out,
 * how many; -1 when it can't be read. Hidden ones (the app folders among them) and systems' are left
 * out. */
static int entries(const char *real, int songs, entry_t **out) {
    char path[PATH_MAX + 260];
    DIR *d = opendir(real);
    entry_t *e = 0;
    int n = 0, cap = 0;
    *out = 0;
    if (!d) return -1;
    for (struct dirent *de; (de = readdir(d));) {
        struct stat st;
        if (de->d_name[0] == '.') continue;
        snprintf(path, sizeof path, "%s/%s", real, de->d_name);
        if (stat(path, &st)) continue;
        int dir = S_ISDIR(st.st_mode);
        if (dir ? system_dir(de->d_name) : !(songs && S_ISREG(st.st_mode) && song_file(de->d_name))) continue;
        if (n == cap) {
            entry_t *m = realloc(e, sizeof *e * (size_t)(cap = cap ? 2 * cap : 64));
            if (!m) break;
            e = m;
        }
        snprintf(e[n].name, sizeof e[n].name, "%s", de->d_name), e[n++].dir = dir;
    }
    closedir(d);
    if (n) qsort(e, (size_t)n, sizeof *e, entry_cmp);
    return *out = e, n;
}

/* the list went on past row i: the rest on the next page, which Q2 Pod asks for itself with "pages" */
static void more(rep_t *r, int i) {
    snprintf(r->cursor, sizeof r->cursor, "%d", i);
    snprintf(r->msg, sizeof r->msg, "%s", has_cap("pages") ? "pages" : "");
}

/* "folders [DIR] [CURSOR]": "Use this folder" for DIR (not the card's root), then its folders */
static void folders(rep_t *r, int args, char **fields) {
    char real[PATH_MAX], path[PATH_MAX + 260];
    const char *dir = args && fields[0][0] == '/' ? fields[0] : 0;
    const char *cur = args && fields[args - 1][0] != '/' ? fields[args - 1] : 0;
    int from = cur ? atoi(cur) : 0;
    if (!on_card(dir ? dir : card_dir, real)) return fail(r, "error", "That folder isn't on the card");
    entry_t *list;
    int count = entries(real, 0, &list);
    if (count < 0) return fail(r, "error", "Couldn't read that folder");
    if (!from && dir && strcmp(real, card_dir)) {
        const char *b = strrchr(real, '/');
        row(r, "action", "matdir", "Use this folder", b ? b + 1 : real, real);
    }
    int i = from < 0 ? 0 : from;
    for (; i < count; ++i) {
        snprintf(path, sizeof path, "%s/%s", real, list[i].name);
        if (!row(r, "list", "folders", list[i].name, "", path)) break;
    }
    if (i < count) more(r, i);
    if (!count && !r->count) row(r, "info", "", "No folders here", "", "");
    free(list);
}

static void matdir(rep_t *r, const char *dir) {
    char real[PATH_MAX], name[PATH_N + 16];
    struct stat st;
    material_t m = { MAT_FOLDER, "" };
    if (!on_card(dir, real) || stat(real, &st) || !S_ISDIR(st.st_mode) || strlen(real) >= sizeof m.dir)
        return fail(r, "error", "That folder isn't on the card");
    memcpy(m.dir, real, strlen(real) + 1); /* its length checked above */
    if (!material_set(&m)) return fail(r, "error", write_error());
    say(r, "", material_name(&m, name, sizeof name), 60);
}

/* ---- Tuning (Attune's page) ------------------------------------------------------------------ */

/* Pod's EQ as the page says it: asked again when the last answer is old, so the page shows what
 * plays now; "refresh" while an answer is awaited, so Q2 Pod asks again in 2 s. */
static const char *eq_line(rep_t *r, char *out, size_t room) {
    eq_t *eq = &serve_eq;
    if (eq->state != EQ_WAITING && (eq->state == EQ_IDLE || mono_ms() - eq->sent > EQ_FRESH_MS))
        eq_send(eq, "get");
    switch (eq_poll(eq)) {
    case EQ_OK:
        if (!strcmp(eq->mode, "peq")) {
            int bands = peq_bands_on(eq->text);
            snprintf(out, room, "Advanced (PEQ) on, %d band%s", bands, bands == 1 ? "" : "s");
        } else
            snprintf(out, room, "%s", !strcmp(eq->mode, "3eq") ? "Simple (3EQ) on" : "Off");
        break;
    case EQ_ERROR: snprintf(out, room, "Error: %.100s", eq->why); break;
    case EQ_TIMEOUT: snprintf(out, room, "Q2 Pod didn't answer"); break;
    default:
        snprintf(out, room, "Reading\xe2\x80\xa6");
        snprintf(r->msg, sizeof r->msg, "refresh");
    }
    return out;
}

static const char *import_error(int brought) { return brought < 0 ? "Couldn't read them from the card" : write_error(); }

/* "fresh": Tuning without Attune's profiles, when they can't be read */
static void fresh(rep_t *r) {
    prof_t made;
    if (attune_import() < 0 && !profile_active(&made)) fail(r, "error", write_error());
}

/* "tune": Pod's EQ, the profile and what makes its EQ. Pod is asked for its EQ here alone, not for the
 * page it is on. */
static void tune(rep_t *r) {
    char eq[160], apply_sub[176];
    int kept = 1, unsure = eq_unsure();
    if (!has_cap("eq")) {
        row(r, "info", "", "Needs a newer Q2 Pod", "Update to Q2 Pod 2.0.0 or later", "");
        return;
    }
    int brought = attune_import();
    if (brought != 1) { /* no profile is made meanwhile: one would keep Attune's out */
        row(r, "info", "", "Your Attune profiles aren't here yet", import_error(brought), "");
        row(r, "list", "tune", "Try again", "Copies them from Attune, which keeps its own", "");
        if (brought < 0) row(r, "action", "fresh", "Go on without them", "Starts with an empty profile", "");
        return;
    }
    if (!run_held()) kept = old_sliders_save(); /* an import that came through only now */
    double values[SLIDERS];
    char sub[64], cal_sub[96];
    calib_t cal;
    int set = 0, unread = profile_unread();
    tuning_load(values);
    for (int i = 0; i < SLIDERS; ++i) set += values[i] != 0;
    if (set) snprintf(sub, sizeof sub, "%d slider%s set", set, set == 1 ? "" : "s");
    if (calib_load(&cal))
        snprintf(cal_sub, sizeof cal_sub, "%.10s, strength %d%%", cal.date, cal.strength);
    else
        snprintf(cal_sub, sizeof cal_sub, "Not yet: about 5 minutes, IEMs in");
    if (unread) snprintf(sub, sizeof sub, UNREAD_MSG), snprintf(cal_sub, sizeof cal_sub, UNREAD_MSG);
    prof_t prof;
    profile_active(&prof);
    row(r, "list", "profiles", "Profile", prof.name, "");
    char song[PATH_N], name[256];
    int chosen = preview_song(song, sizeof song, name, sizeof name, 0);
    if (!*name) song_name(song, name, sizeof name); /* no CUE track: the file's */
    row(r, "screen", "calibrate", "Calibrate", cal_sub, "");
    row(r, "screen", "tuning", "Tuning sliders", set || unread ? sub : "Flat", "");
    if (!kept) row(r, "info", "", "Old sliders not backed up yet", write_error(), "");
    else if (tuning_new()) row(r, "info", "", "New sliders, starting at 0", "Your old sound is in the EQ folder", "");
    if (unsure) row(r, "info", "", "Last Apply not confirmed", "It may not be on Pod's EQ: Apply again", "");
    int left = attune_left();
    if (left) {
        char files[48];
        snprintf(files, sizeof files, "%d of Attune's files couldn't be read", left);
        row(r, "info", "", "Not all came from Attune", files, "");
    }
    snprintf(apply_sub, sizeof apply_sub, "Pod's EQ: %s", eq_line(r, eq, sizeof eq));
    row(r, "action", "apply", "Apply", apply_sub, "");
    row(r, "action", "save", "Save to EQ folder", export_name(), "");
    row(r, "list", "song", "Sound source", chosen ? name : "The song that's on, or a random one", "");
    row(r, "list", "howto", "How it works", "Calibrate, and the sliders", "tuning");
    char file_name[BEFORE_NAME], mode[8], *before = peq_before(file_name, mode);
    /* only over an EQ of Ear Lab's: another output can have the user's own. Last, as it comes with Pod's answer,
     * and would move the rows after it. */
    if (before && serve_eq.state == EQ_OK && peq_ours(serve_eq.text)) {
        char file[64];
        snprintf(file, sizeof file, "EQ/%s, with its own preamp", file_name);
        row(r, "action", "putback", "Put the old EQ back", file, "");
    }
    free(before);
}

#define PROFILES_TEXT "40"
_Static_assert(PROFILES_MAX == 40, "PROFILES_TEXT is it");
#define ASK_MS 10000 /* the second press of a Delete or a Reset within this */

/* "profiles": each profile, the one in use marked; New; Rename, Reset calibration and Delete for the one in use. A
 * row names its profile in its context: a row from before a rename finds it gone. */
static void profiles(rep_t *r) {
    prof_t list[PROFILES_MAX], cur;
    char sub[96], title[PROFILE_NAME + 16];
    profile_active(&cur);
    int count = profile_list(list, PROFILES_MAX), field = has_cap("field");
    for (int i = 0; i < count; ++i) {
        calib_t cal;
        calib_load_of(list[i].name, &cal);
        snprintf(sub, sizeof sub, "%s%s%.10s", !strcmp(list[i].name, cur.name) ? "In use \xc2\xb7 " : "",
                 cal.have ? "Calibrated " : "Not calibrated", cal.have ? cal.date : "");
        row(r, "action", "use", list[i].name, sub, list[i].name);
    }
    if (count < PROFILES_MAX) {
        if (field) row(r, "field", "pnew", "New profile", "Name it for your IEMs", "");
        else row(r, "action", "pnew", "New profile", "Named Profile N", "");
    }
    if (field && count) {
        snprintf(title, sizeof title, "Rename %s", cur.name);
        row_at(r, "field", "pren", title, "", cur.name, has_cap("fieldtext") ? cur.name : "");
    }
    calib_t cal;
    if (calib_load(&cal)) row(r, "action", "uncal", "Reset calibration", "Stop using this calibration", "");
    if (count > 1) {
        snprintf(title, sizeof title, "Delete %s", cur.name);
        row(r, "action", "pdel", title, "Its calibration and sliders too", cur.name);
    }
    int changed = attune_changed();
    if (changed) {
        snprintf(sub, sizeof sub, "%d new or changed there, as profile%s of %s own", changed, changed == 1 ? "" : "s",
                 changed == 1 ? "its" : "their");
        row(r, "action", "bring", "Bring from Attune", sub, "");
    }
    int more_there = profiles_hidden();
    if (more_there) {
        snprintf(title, sizeof title, "%d folder%s not shown", more_there, more_there == 1 ? "" : "s");
        row(r, "info", "", title, "A name over 40 letters, or over " PROFILES_TEXT " profiles", "");
    }
}

static void bring(rep_t *r, int args, char **fields) {
    prof_t list[PROFILES_MAX];
    int refused, count = attune_bring(&refused);
    if (count && !run_held()) store_recover(), old_sliders_save(); /* as at a start */
    const char *why = !refused ? "" : profile_list(list, PROFILES_MAX) >= PROFILES_MAX ? PROFILES_TEXT " profiles at most" : write_error();
    if (!count) return fail(r, "error", refused ? why : "Nothing new in Attune");
    snprintf(r->msg, sizeof r->msg, "%d brought from Attune%s%.40s", count, refused ? ". " : "", why);
}

static void use(rep_t *r, const char *name) {
    int used = profile_use(name);
    if (used != 1) fail(r, "error", used ? write_error() : "That profile is gone");
    /* no toast: the list is asked again at once, its mark moved */
}

static void pnew(rep_t *r, int args, char **fields) {
    char made[PROFILE_NAME + 8];
    int ok = profile_new(args ? fields[0] : 0, made, sizeof made);
    if (ok == -1) return fail(r, "error", PROFILES_TEXT " profiles at most");
    if (ok == -2) return fail(r, "error", "That name has no letters");
    if (!ok) return fail(r, "error", write_error());
    if (args) profiles(r); /* a field's reply is the level's own */
    else snprintf(r->msg, sizeof r->msg, "Made %.50s", made);
}

static void pren(rep_t *r, const char *old, const char *name) {
    int ok = profile_rename(old, name, 0, 0);
    if (ok == -2) return fail(r, "error", "That name has no letters");
    if (!ok) return fail(r, "error", card_full() ? write_error() : "Couldn't rename it");
    profiles(r);
}

typedef struct {
    char name[PROFILE_NAME + 8]; /* the profile the first press was for, "" none */
    long long at;
} asked_t;

/* 1 on the second press for the profile called name; the first is to be answered with a question */
static int confirmed(asked_t *asked, const char *name) {
    int again = !strcmp(asked->name, name) && mono_ms() - asked->at <= ASK_MS;
    snprintf(asked->name, sizeof asked->name, "%s", again ? "" : name), asked->at = mono_ms();
    return again;
}

static void pdel(rep_t *r, const char *name) {
    static asked_t asked;
    prof_t list[PROFILES_MAX];
    int count = profile_list(list, PROFILES_MAX), there = 0;
    for (int i = 0; i < count; ++i) there |= !strcmp(list[i].name, name);
    if (!there) return fail(r, "error", "That profile is gone");
    if (count < 2) return fail(r, "error", "The last profile stays");
    if (!confirmed(&asked, name)) {
        snprintf(r->msg, sizeof r->msg, "Press again to delete %.40s", name);
        return;
    }
    int deleted = profile_delete(name);
    if (!deleted) return fail(r, "error", "Couldn't delete it: its folder has other files");
    if (deleted < 0) return fail(r, "error", write_error());
    snprintf(r->msg, sizeof r->msg, "Deleted %.50s", name);
}

/* waits for what is asked already, such as the page's own get */
static void eq_free(eq_t *eq) {
    while (eq_poll(eq) == EQ_WAITING) usleep(50000);
}

/* why what was sent isn't on Pod's EQ */
static void eq_failed(rep_t *r, const eq_t *eq) {
    if (eq->state == EQ_ERROR) snprintf(r->msg, sizeof r->msg, "Pod's EQ: %.50s", eq->why);
    else snprintf(r->msg, sizeof r->msg, "Q2 Pod didn't answer");
}

/* The old EQ, as it was before Ear Lab's */
static void putback(rep_t *r) {
    char name[BEFORE_NAME] = "", mode[8] = "", *text = peq_before(name, mode);
    eq_t *eq = &serve_eq;
    free(text);
    if (!text) return fail(r, "error", *name ? "That EQ isn't in the EQ folder any more" : "There's no old EQ to put back");
    eq_free(eq);
    if (!eq_put_back(eq)) return fail(r, "error", "Couldn't ask Q2 Pod");
    eq_free(eq);
    if (eq->state != EQ_OK) return eq_failed(r, eq);
    snprintf(r->msg, sizeof r->msg, !strcmp(mode, "3eq") ? "It's back. Turn Simple (3EQ) on in Pod's EQ"
                                    : !strcmp(mode, "off") ? "Your old EQ is back, and off as it was" : "Your old EQ is back");
}

/* Apply: the calibration's and Tuning's preset to Pod's EQ, the answer awaited here (Q2 Pod's page waits 15 s for a
 * reply; its answer comes within a second), its outcome the toast. */
static void apply(rep_t *r) {
    double values[SLIDERS];
    char text[4096];
    eq_t *eq = &serve_eq;
    calib_t cal;
    if (profile_unread()) return fail(r, "error", UNREAD_MSG);
    tuning_load(values), calib_load(&cal);
    eq_free(eq);
    if (!profile_text(&cal, values, text, sizeof text) || !eq_apply(eq, text))
        return fail(r, "error", "Couldn't ask Q2 Pod");
    while (eq_poll(eq) == EQ_WAITING) usleep(50000);
    if (eq->state == EQ_OK) {
        prof_t profile;
        profile_active(&profile);
        if (eq->was_3eq && *eq->backed_up) snprintf(r->msg, sizeof r->msg, "Applied, 3EQ off. Old EQ: EQ/%.24s", eq->backed_up);
        else if (eq->was_3eq) snprintf(r->msg, sizeof r->msg, "Applied. Simple (3EQ) is now off");
        else if (*eq->backed_up) snprintf(r->msg, sizeof r->msg, "Applied. The EQ before is in EQ/%.24s", eq->backed_up);
        else snprintf(r->msg, sizeof r->msg, "Applied %.40s to Pod's EQ", profile.name);
    }
    else eq_failed(r, eq);
}

static void save(rep_t *r) {
    double values[SLIDERS];
    calib_t cal;
    if (profile_unread()) return fail(r, "error", UNREAD_MSG);
    tuning_load(values), calib_load(&cal);
    if (profile_export(&cal, values))
        snprintf(r->msg, sizeof r->msg, "Saved %.56s", export_name());
    else
        fail(r, "error", write_error());
}

/* A folder's page: its folders, then its songs, from index from; a cursor when there are more. */
static void songs(rep_t *r, const char *dir, int from) {
    char real[PATH_MAX], chosen[PATH_N], path[PATH_MAX + 260];
    entry_t *list;
    if (!on_card(dir, real)) return fail(r, "error", "That folder isn't on the card");
    int count = entries(real, 1, &list), i = from;
    if (count < 0) return fail(r, "error", "Couldn't read that folder");
    place_t at;
    preview_song(chosen, sizeof chosen, 0, 0, &at);
    if (at.start_s > 0 || at.end_s > 0) *chosen = 0; /* a track of it, not the file */
    for (; i < count; ++i) {
        char name[256];
        snprintf(path, sizeof path, "%s/%s", real, list[i].name);
        if (list[i].dir ? !row(r, "list", "song", list[i].name, "", path)
                     : (song_name(list[i].name, name, sizeof name),
                        !row(r, "action", "pick", name, strcmp(path, chosen) ? "" : "In use", path)))
            break;
    }
    if (i < count) more(r, i);
    if (!count && !from && !r->count) row(r, "info", "", "No folders or songs here", "", "");
    free(list);
}

/* "song": the song playing, then the card's root; "song DIR": that folder; a cursor last. */
static void song_level(rep_t *r, int args, char **args_in) {
    char path[PATH_N], title[256], ctx[PATH_N + 400];
    place_t at;
    const char *dir = args && args_in[0][0] == '/' ? args_in[0] : 0;
    const char *cur = args && args_in[args - 1][0] != '/' ? args_in[args - 1] : 0;
    int from = cur ? atoi(cur) : 0;
    if (!dir && !from && playing_song(path, sizeof path, title, sizeof title, &at)) {
        char name[256];
        song_name(path, name, sizeof name);
        /* a CUE track: its place and title go with it, as pick takes them */
        int cue = at.start_s > 0 || at.end_s > 0;
        snprintf(ctx, sizeof ctx, cue ? "%s\n%.3f %.3f\n%s" : "%s", path, at.start_s, at.end_s, title);
        row(r, "action", "pick", "Use the song playing now", *title ? title : name, ctx);
    }
    if (!dir && !from && preview_song(path, sizeof path, title, sizeof title, 0)) {
        char name[256];
        song_name(path, name, sizeof name);
        row(r, "action", "unpick", "Play the song that's on instead", *title ? title : name, "");
    }
    songs(r, dir ? dir : card_dir, from < 0 ? 0 : from);
}

/* "pick PATH", or a CUE track's "PATH\nSTART END\nTITLE" (song_level) */
static void pick(rep_t *r, char *path) {
    char real[PATH_MAX], name[256], *place = path, *title;
    struct stat st;
    place_t at = { 0 };
    strsep(&place, "\n"), title = place;
    if (place) strsep(&title, "\n");
    if (!place || !place_read(place, &at)) title = 0;
    if (!on_card(path, real) || stat(real, &st) || !S_ISREG(st.st_mode) || !song_file(real))
        return fail(r, "error", "That song isn't on the card");
    if (!preview_song_set(real, title ? title : "", &at)) return fail(r, "error", write_error());
    if (title && *title) snprintf(name, sizeof name, "%s", title);
    else song_name(real, name, sizeof name);
    say(r, "Sound source: ", name, 40);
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
    row(r, "info", "", "Ear training for EQ", "Hear and name changes in tone, and tune your EQ", "");
    row(r, "info", "", "Not a hearing test", "A training tool, played with your own music", "");
    row(r, "info", "", "Listening level", "Comfortable, like everyday listening: the same each time", "");
    row(r, "info", "", "Controls in a run", "Play/Pause: A or B \xc2\xb7 < and >: volume \xc2\xb7 Return: menu", "");
    for (size_t i = 0; i < sizeof SRC / sizeof *SRC; ++i) row(r, "info", "", SRC[i][0], SRC[i][1], "");
    row(r, "info", "", "Calibrate is inspired by", "AudioDore's SoundEQ Dore", "");
    row(r, "info", "", "Tuning is based on", "HiBy's MSEB", "");
    row(r, "info", "", "Slider values from", "Comp\xc3\xa1s and SonixOS (GPLv3)", "");
    row(r, "info", "", "Not affiliated with", "Harman, AudioDore or HiBy. Scores are Ear Lab's own", "");
    row(r, "info", "", "License", "GPL-3.0", "");
}

static void op_menu(rep_t *r, int args, char **a) { menu(r); }
static void op_training(rep_t *r, int args, char **args_in) { training(r); }
static void op_ranges(rep_t *r, int args, char **args_in) { ranges(r); }
static void op_listening(rep_t *r, int args, char **args_in) { listening(r); }
static void op_about(rep_t *r, int args, char **a) { about(r); }
static void op_howto(rep_t *r, int args, char **args_in) { howto(r, args && !strcmp(args_in[0], "tuning")); }
static void op_peaks(rep_t *r, int args, char **a) { levels(r, MODE_BAND, 1); }
static void op_results(rep_t *r, int args, char **a) { results_page(r); }
static void op_level(rep_t *r, int args, char **a) { level_page(r, a[0]); }
static void op_hardest(rep_t *r, int args, char **a) { hardest_page(r, a[0]); }
static void op_dips(rep_t *r, int args, char **a) { levels(r, MODE_BAND, -1); }
static void op_words(rep_t *r, int args, char **a) { levels(r, MODE_WORD, 0); }
static void op_material(rep_t *r, int args, char **a) { material(r); }
static void op_mat(rep_t *r, int args, char **a) { mat(r, a[0]); }
static void op_matdir(rep_t *r, int args, char **a) { matdir(r, a[0]); }

static void op_song(rep_t *r, int args, char **args_in) { song_level(r, args, args_in); }
static void op_pick(rep_t *r, int args, char **args_in) { pick(r, args_in[0]); }
static void op_unpick(rep_t *r, int args, char **args_in) {
    if (preview_song_clear()) say(r, "", "Tuning sliders play the song that's on", 60);
    else fail(r, "error", write_error());
}
static void op_tune(rep_t *r, int args, char **args_in) { tune(r); }
static void op_uncal(rep_t *r, int args, char **args_in) {
    static asked_t asked;
    prof_t cur;
    calib_t cal;
    if (calib_load(&cal) && !confirmed(&asked, (profile_active(&cur), cur.name))) {
        snprintf(r->msg, sizeof r->msg, "Press again to reset this calibration");
        return;
    }
    int done = calib_reset();
    if (done > 0) snprintf(r->msg, sizeof r->msg, "Calibration reset. Apply to update Pod's EQ");
    else fail(r, "error", done ? write_error() : "There's no calibration");
}
static void op_fresh(rep_t *r, int args, char **args_in) { fresh(r); }
static void op_profiles(rep_t *r, int args, char **args_in) { profiles(r); }
static void op_use(rep_t *r, int args, char **args_in) { use(r, args_in[0]); }
static void op_pren(rep_t *r, int args, char **args_in) { pren(r, args_in[0], args_in[1]); }
static void op_pdel(rep_t *r, int args, char **args_in) { pdel(r, args_in[0]); }
static void op_apply(rep_t *r, int args, char **args_in) { apply(r); }
static void op_putback(rep_t *r, int args, char **args_in) { putback(r); }
static void op_save(rep_t *r, int args, char **args_in) { save(r); }

/* The page's ops: their arguments, at least and at most, and whether they need Q2 Pod's caps, and
 * its EQ too (2): the page shows what's missing till then. */
static const struct {
    const char *op;
    int min, max, caps;
    void (*run)(rep_t *r, int args, char **a);
} OPS[] = {
    { "menu", 0, 1, 0, op_menu },         { "about", 0, 0, 0, op_about },
    { "training", 0, 1, 1, op_training }, { "howto", 0, 1, 1, op_howto },
    { "ranges", 0, 1, 1, op_ranges },     { "listening", 0, 1, 1, op_listening },
    { "peaks", 0, 1, 1, op_peaks },       { "dips", 0, 1, 1, op_dips },
    { "words", 0, 1, 1, op_words },       { "material", 0, 1, 1, op_material },
    { "results", 0, 1, 1, op_results },   { "level", 1, 1, 1, op_level },
    { "hardest", 1, 1, 1, op_hardest },
    { "mat", 1, 1, 1, op_mat },           { "folders", 0, 2, 1, folders },
    { "matdir", 1, 1, 1, op_matdir },     { "tune", 0, 1, 1, op_tune },
    { "song", 0, 2, 2, op_song },         { "pick", 1, 1, 2, op_pick },
    { "fresh", 0, 0, 1, op_fresh },       { "unpick", 0, 0, 2, op_unpick },
    { "uncal", 0, 0, 2, op_uncal },       { "profiles", 0, 1, 2, op_profiles },
    { "use", 1, 1, 2, op_use },           { "pnew", 0, 1, 2, pnew },
    { "pren", 2, 2, 2, op_pren },         { "pdel", 1, 1, 2, op_pdel },
    { "apply", 0, 0, 2, op_apply },       { "save", 0, 0, 2, op_save },
    { "putback", 0, 0, 2, op_putback },   { "bring", 0, 0, 2, bring },
};

static void handle(rep_t *r, const char *op, int args, char **a) {
    for (size_t i = 0; i < sizeof OPS / sizeof *OPS; ++i) {
        if (strcmp(op, OPS[i].op)) continue;
        for (int k = 0; k < args; ++k)
            if (!(a[k] = long_back(a[k]))) return fail(r, "error", "Go back and open the list again");
        int brought = OPS[i].caps == 2 && has_cap("eq") ? attune_import() : 1;
        if (brought != 1) return fail(r, "error", import_error(brought));
        if (args >= OPS[i].min && args <= OPS[i].max && (!OPS[i].caps || !missing_cap()) &&
            (OPS[i].caps < 2 || has_cap("eq")))
            return OPS[i].run(r, args, a);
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
    char msg[3 * sizeof r.msg];
    msg[q2_escape(r.msg, msg, sizeof msg - 1, sizeof r.msg)] = 0; /* always fits */
    size_t head = (size_t)snprintf(out, HEAD_MAX, "Q2SPOT/1\n%s\t%s\t%s\t%s\n", id, r.status, msg, r.cursor);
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
    if (!run_held()) attune_import(), store_recover(), old_sliders_save(); /* not while a Calibrate or Tuning run is up and may be saving */

    for (long long last = mono_ms(); !quit;) {
        struct pollfd p = { listener, POLLIN, 0 };
        int fd;
        if (poll(&p, 1, 250) > 0 && (fd = accept(listener, 0, 0)) >= 0) answer(fd), last = mono_ms();
        eq_poll(&serve_eq);
        if (mono_ms() - last < idle) continue;
        if (!run_held()) break;
        last = mono_ms(); /* a full-screen run is up: its page is silent, not gone */
    }
    LOG("serve: %s", quit ? "stopped" : "idle, ending");
    close(listener);
    unlink(addr.sun_path);
    return 0;
}
