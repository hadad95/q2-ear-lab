/* Adapted from q2-attune v1.2.0 (src/store.c): its card helpers only. */
/* The card: song files and names, its root, and whether it is full. */
#include "earlab.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <limits.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/statvfs.h>

#define ROOM_MIN (256 * 1024) /* less free than this: the card is taken as full */

int card_full(void) {
    struct statvfs v;
    return !statvfs(app_dir, &v) && (unsigned long long)v.f_bavail * v.f_frsize < ROOM_MIN;
}

const char *write_error(void) {
    return card_full() ? "The card is full: free some space" : "Couldn't write to the card";
}

void song_name(const char *path, char *out, size_t n) {
    const char *b = strrchr(path, '/');
    b = b ? b + 1 : path;
    const char *dot = strrchr(b, '.');
    size_t len = dot && dot > b ? (size_t)(dot - b) : strlen(b);
    snprintf(out, n, "%.*s", (int)len, b);
}

int song_file(const char *name) {
    static const char *const EXT[] = { "flac", "mp3", "wav", "m4a", "aac", "ogg", "oga", "opus",
                                       "ape", "wv", "aif", "aiff", "alac", "wma", "mp2" };
    const char *dot = strrchr(name, '.');
    if (!dot || name[0] == '.') return 0;
    for (size_t i = 0; i < sizeof EXT / sizeof *EXT; ++i)
        if (!strcasecmp(dot + 1, EXT[i])) return 1;
    return 0;
}

/* ---- Songs at random, for the Library source -------------------------------------------------- */

#define WALK_DEPTH 8
#define WALK_ENTRIES 20000 /* a card this full is sampled from what was read */
#define WALK_MS 4000

int system_dir(const char *name) {
    static const char *const SYS[] = { "System Volume Information", "$RECYCLE.BIN", "RECYCLER", "LOST.DIR" };
    for (size_t i = 0; i < sizeof SYS / sizeof *SYS; ++i)
        if (!strcasecmp(name, SYS[i])) return 1;
    return !strncasecmp(name, "FOUND.", 6) && strlen(name) == 9 && strspn(name + 6, "0123456789") == 3;
}

unsigned rand_next(unsigned *s) { /* xorshift32: a seed of 0 is taken as 1 */
    unsigned x = *s ? *s : 1;
    x ^= x << 13, x ^= x >> 17, x ^= x << 5;
    return *s = x;
}

typedef struct {
    char (*out)[PATH_N];
    int k, seen, entries;
    unsigned *seed;
    long long until;
} walk_t;

static void walk(walk_t *w, const char *dir, int depth) {
    DIR *d = opendir(dir);
    if (!d) return;
    for (struct dirent *de; (de = readdir(d)) && w->entries < WALK_ENTRIES && mono_ms() < w->until;) {
        char path[PATH_N];
        struct stat st;
        ++w->entries;
        if (de->d_name[0] == '.') continue; /* hidden, the app folders among them */
        if (snprintf(path, sizeof path, "%s/%s", dir, de->d_name) >= (int)sizeof path || stat(path, &st)) continue;
        if (S_ISDIR(st.st_mode)) {
            if (depth < WALK_DEPTH && !system_dir(de->d_name)) walk(w, path, depth + 1);
        } else if (S_ISREG(st.st_mode) && song_file(de->d_name)) {
            /* reservoir sampling: each song so far kept with chance k / seen */
            int at = w->seen < w->k ? w->seen : (int)(rand_next(w->seed) % (unsigned)(w->seen + 1));
            if (at < w->k) snprintf(w->out[at], PATH_N, "%s", path);
            ++w->seen;
        }
    }
    closedir(d);
}

int songs_pick(const char *root, char (*out)[PATH_N], int k, unsigned *seed) {
    walk_t w = { out, k, 0, 0, seed, mono_ms() + WALK_MS };
    walk(&w, root, 0);
    int n = w.seen < k ? w.seen : k;
    for (int i = n - 1; i > 0; --i) { /* the first k were kept in the order read: shuffled */
        int j = (int)(rand_next(seed) % (unsigned)(i + 1));
        char t[PATH_N];
        memcpy(t, out[i], PATH_N), memcpy(out[i], out[j], PATH_N), memcpy(out[j], t, PATH_N);
    }
    LOG("songs: %d of %d song%s picked under %s (%d entries read%s)", n, w.seen, w.seen == 1 ? "" : "s", root,
        w.entries, w.entries >= WALK_ENTRIES || mono_ms() >= w.until ? ", stopped early" : "");
    return n;
}

/* ---- The card's songs and the player (Attune's serve.c) ------------------------------------- */

int on_card(const char *path, char *out) {
    char rr[PATH_MAX];
    if (!realpath(card_dir, rr) || !realpath(path, out)) return 0;
    size_t n = strlen(rr);
    return !strncmp(out, rr, n) && (out[n] == 0 || out[n] == '/');
}

int playing_song(char *path, size_t n, char *title, size_t tn, place_t *at) {
    char f[PATH_N], *s;
    int on = 0;
    double sec = 0, cs = 0, ce = 0;
    *path = *title = 0;
    snprintf(f, sizeof f, "%s/q2-player", tmp_dir);
    if (!(s = file_get(f, 0))) return 0;
    for (char *l = s, *next; *l; l = next) {
        next = l + strcspn(l, "\n");
        if (*next) *next++ = 0;
        if (!strcmp(l, "status=playing") || !strcmp(l, "status=paused")) on = 1;
        else if (!strncmp(l, "path=", 5)) snprintf(path, n, "%s", l + 5);
        else if (!strncmp(l, "title=", 6)) snprintf(title, tn, "%s", l + 6);
        else if (!strncmp(l, "sec=", 4)) sec = atof(l + 4);
        else if (!strncmp(l, "cuestart=", 9)) cs = atof(l + 9) / 1000;
        else if (!strncmp(l, "cueend=", 7)) ce = atof(l + 7) / 1000;
    }
    free(s);
    /* sec counts from the track's start, a CUE track's too; cuestart and cueend (ms) place the
     * track in its file */
    cs = cs > 0 ? cs : 0;
    if (at) *at = (place_t){ cs, ce > cs ? ce : 0, cs + (sec > 0 ? sec : 0) };
    char real[PATH_MAX];
    return on && *path && on_card(path, real) && song_file(path);
}
