/* Adapted from q2-attune v1.2.1 (src/store.c). */
/* Tuning's state on the card. Profiles, one per IEM, each a folder app_dir/profiles/<name>/
 * (its name is the profile's, so the card reads plainly in a reader) holding Tuning's sliders
 * in sliders.txt ("key=step" a line), the calibration in calib.txt (its matches and strength;
 * the filters are fitted again when it is read) and the one before it in calib.txt.1;
 * app_dir/profile.txt names the one in use. The preset of the one in use is exported to the card's EQ
 * folder as "Ear Lab - <name>.txt", where Q2 Pod's EQ page imports from. The preview song,
 * app_dir/preview.txt, is shared. */
#include "profile.h"
#include "earlab.h"
#include "eq.h"
#include "loud.h"
#include <dirent.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>


/* ---- Profiles ------------------------------------------------------------------------------ */

static void prof_path(const char *name, const char *file, char *out, size_t n) {
    snprintf(out, n, "%s/profiles/%s%s%s", app_dir, name, file ? "/" : "", file ? file : "");
}

static int by_name(const void *a, const void *b) { return strcasecmp(((const prof_t *)a)->name, ((const prof_t *)b)->name); }

int profile_list(prof_t *out, int max) {
    char dir[PATH_N], path[PATH_N];
    int n = 0;
    snprintf(dir, sizeof dir, "%s/profiles", app_dir);
    DIR *d = opendir(dir);
    for (struct dirent *de; d && n < max && (de = readdir(d));) {
        struct stat st;
        if (de->d_name[0] == '.' || strlen(de->d_name) > PROFILE_NAME) continue; /* hidden, ours mid-rename */
        prof_path(de->d_name, 0, path, sizeof path);
        if (stat(path, &st) || !S_ISDIR(st.st_mode)) continue;
        memcpy(out[n].name, de->d_name, strlen(de->d_name) + 1), ++n; /* within PROFILE_NAME: checked */
    }
    if (d) closedir(d);
    qsort(out, (size_t)n, sizeof *out, by_name);
    return n;
}

/* name is a profile's: exactly one profile_list gives, so no "..", no "/" and no hidden folder
 * (the name comes from the page too). A folder on the card under an unclean name still counts. */
static int exists(const char *name) {
    prof_t l[PROFILES_MAX];
    int n = profile_list(l, PROFILES_MAX);
    for (int i = 0; i < n; ++i)
        if (!strcmp(l[i].name, name)) return 1;
    return 0;
}

static int set_active(const char *name) {
    char path[PATH_N], text[PROFILE_NAME + 2];
    snprintf(path, sizeof path, "%s/" ACTIVE_FILE, app_dir);
    int n = snprintf(text, sizeof text, "%s\n", name);
    return file_put(path, text, (size_t)n, 1);
}

static int make_dir(const char *name) {
    char path[PATH_N];
    snprintf(path, sizeof path, "%s/profiles", app_dir);
    mkdir(path, 0755);
    prof_path(name, 0, path, sizeof path);
    return !mkdir(path, 0755) || errno == EEXIST;
}

/* The profile in use: profile.txt's, else the first by name; with none at all, "Default" is made. */
int profile_active(prof_t *p) {
    static prof_t l[PROFILES_MAX];
    char path[PATH_N];
    int n = profile_list(l, PROFILES_MAX);
    if (!n) {
        snprintf(p->name, sizeof p->name, "Default");
        if (!make_dir("Default")) {
            LOG("profile: can't make the Default profile");
            return 0;
        }
        set_active("Default");
        LOG("profile: Default made");
        return 1;
    }
    snprintf(path, sizeof path, "%s/" ACTIVE_FILE, app_dir);
    char *s = file_get(path, 0);
    if (s) s[strcspn(s, "\n")] = 0;
    *p = l[0];
    for (int i = 0; s && i < n; ++i) /* case aside: FAT can't tell names apart by case alone */
        if (!strcasecmp(l[i].name, s)) *p = l[i];
    free(s);
    return 1;
}

/* the active profile's folder, for a file in it */
static void file_path(const char *file, char *out, size_t n) {
    prof_t p;
    if (profile_active(&p)) prof_path(p.name, file, out, n);
    else snprintf(out, n, "%s/%s", app_dir, file); /* the card can't take a folder: app_dir's */
}

int profile_use(const char *name) {
    if (!exists(name)) return 0;
    int ok = set_active(name);
    LOG("profile: %s %s", name, ok ? "in use" : "not set: can't write");
    return ok ? 1 : -1;
}

int profile_clean_name(const char *in, char *out, size_t n) {
    size_t k = 0, max = n - 1 < PROFILE_NAME ? n - 1 : PROFILE_NAME;
    for (const unsigned char *c = (const unsigned char *)in; *c;) {
        /* one character whole: its lead byte says how long; a stray byte counts as one */
        size_t len = *c >= 0xf0 ? 4 : *c >= 0xe0 ? 3 : *c >= 0xc0 ? 2 : 1;
        for (size_t i = 1; i < len; ++i)
            if ((c[i] & 0xc0) != 0x80) len = 1;
        unsigned char ch = len > 1 ? 0 : *c < 32 || *c == 127 ? ' ' : strchr("/\\:*?\"<>|%", *c) ? '-' : *c;
        /* none leading or doubled; no leading dot, which would hide the folder (% goes too, the
         * page's escape character) */
        if ((ch == ' ' && (!k || out[k - 1] == ' ')) || (ch == '.' && !k)) { c += len; continue; }
        if (k + len > max) break;
        if (len > 1) memcpy(out + k, c, len);
        else out[k] = (char)(ch >= 0x80 ? '-' : ch); /* a stray byte of no character */
        k += len, c += len;
    }
    while (k && (out[k - 1] == ' ' || out[k - 1] == '.')) --k; /* nor a trailing one; FAT drops dots */
    out[k] = 0;
    return k > 0;
}

/* name, made unique among the profiles (but not against skip's own): "Name 2", "Name 3"... The
 * card's FAT doesn't tell case apart, so neither does this. */
static void unique(char *name, size_t n, const char *skip) {
    prof_t l[PROFILES_MAX];
    int count = profile_list(l, PROFILES_MAX);
    char base[PROFILE_NAME + 1], try[PROFILE_NAME + 8];
    snprintf(base, sizeof base, "%s", name);
    snprintf(try, sizeof try, "%s", base);
    for (int k = 2;; ++k) {
        int clash = 0;
        for (int i = 0; i < count; ++i)
            if ((!skip || strcasecmp(l[i].name, skip)) && !strcasecmp(l[i].name, try)) clash = 1;
        if (!clash) break;
        /* room for " k" within PROFILE_NAME, the base cut on a character and then of any space or dot at
         * its end, as profile_clean_name would have it */
        size_t room = PROFILE_NAME - (size_t)snprintf(0, 0, " %d", k), bl = strlen(base);
        if (bl > room) {
            for (bl = room; bl && ((unsigned char)base[bl] & 0xc0) == 0x80;) --bl;
            while (bl && (base[bl - 1] == ' ' || base[bl - 1] == '.')) --bl;
        }
        snprintf(try, sizeof try, "%.*s %d", (int)bl, base, k);
    }
    snprintf(name, n, "%s", try);
}

int profile_new(const char *name_in, char *made, size_t n) {
    prof_t l[PROFILES_MAX];
    char name[PROFILE_NAME + 8];
    int count = profile_list(l, PROFILES_MAX);
    if (count >= PROFILES_MAX) return -1;
    if (name_in) {
        if (!profile_clean_name(name_in, name, sizeof name)) return -2;
    } else
        snprintf(name, sizeof name, "Profile %d", count + 1);
    unique(name, sizeof name, 0);
    int dir_made = make_dir(name);
    if (!dir_made || !set_active(name)) {
        char path[PATH_N];
        prof_path(name, 0, path, sizeof path);
        if (dir_made) rmdir(path); /* or it would be listed, and the next try make another */
        LOG("profile: can't make %s", name);
        return 0;
    }
    LOG("profile: %s made, in use", name);
    if (made) snprintf(made, n, "%s", name);
    return 1;
}

/* a profile's folder moved from one name to another; a change of case alone goes by
 * profiles/.renaming-<to>, FAT taking the two names for one. The new name is on the card meanwhile,
 * so store_recover can finish the move. */
static int move_profile(const char *from, const char *to) {
    char a[PATH_N], b[PATH_N], mid[PATH_N];
    prof_path(from, 0, a, sizeof a), prof_path(to, 0, b, sizeof b);
    if (strcasecmp(from, to)) return !rename(a, b);
    snprintf(mid, sizeof mid, "%s/profiles/.renaming-%s", app_dir, to);
    if (rename(a, mid)) return 0;
    if (!rename(mid, b)) return 1;
    if (rename(mid, a)) LOG("profile: %s left in %s: can't move it back", from, mid);
    return 0;
}

int profile_rename(const char *old, const char *name_in, char *made, size_t n) {
    char name[PROFILE_NAME + 8];
    prof_t cur;
    if (!exists(old)) return 0;
    if (!profile_clean_name(name_in, name, sizeof name)) return -2;
    unique(name, sizeof name, old);
    profile_active(&cur);
    int ok = 1;
    if (strcmp(old, name)) {
        ok = move_profile(old, name);
        /* the one in use must follow its folder; when the card can't take that, the folder goes back (no room
         * needed) and the card is full */
        if (ok && !strcmp(cur.name, old) && !set_active(name)) {
            ok = 0;
            if (!move_profile(name, old)) LOG("profile: %s not moved back to %s", name, old);
        }
    }
    LOG("profile: %s %s %s", old, ok ? "renamed" : "not renamed: can't", name);
    if (ok && made) snprintf(made, n, "%s", name);
    return ok;
}

/* what a profile's folder holds, and the endings of one half written */
static const char *const FILES[] = { SLIDERS_FILE, TUNING_FILE, CALIB_FILE, CALIB_FILE ".1" };
static const char *const ENDING[] = { "", ".new", ".next", ".next.new" };

/* a file that goes with its profile: Ear Lab's own, or one a Mac leaves in each folder it opens */
static int own_file(const char *file) {
    if (!strcmp(file, ".DS_Store") || !strncmp(file, "._", 2)) return 1;
    for (size_t i = 0; i < sizeof FILES / sizeof *FILES; ++i) {
        size_t n = strlen(FILES[i]);
        for (size_t k = 0; !strncmp(file, FILES[i], n) && k < sizeof ENDING / sizeof *ENDING; ++k)
            if (!strcmp(file + n, ENDING[k])) return 1;
    }
    return 0;
}

int profile_delete(const char *name) {
    prof_t l[PROFILES_MAX], cur;
    char path[PATH_N], keep[PROFILE_NAME + 8];
    int n = profile_list(l, PROFILES_MAX);
    if (n < 2 || !exists(name)) return 0; /* the last one stays */
    snprintf(keep, sizeof keep, "%s", name); /* name may be one of l's, or cur's */
    profile_active(&cur);
    prof_path(keep, 0, path, sizeof path);
    DIR *folder = opendir(path);
    if (!folder) return -1;
    int others = 0, failed = 0;
    for (struct dirent *entry; !others && (entry = readdir(folder));) {
        struct stat st;
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
        others = !own_file(entry->d_name) || fstatat(dirfd(folder), entry->d_name, &st, 0) || !S_ISREG(st.st_mode);
    }
    rewinddir(folder);
    for (struct dirent *entry; !others && !failed && (entry = readdir(folder));)
        if (strcmp(entry->d_name, ".") && strcmp(entry->d_name, "..")) failed = unlinkat(dirfd(folder), entry->d_name, 0);
    closedir(folder);
    if (others) { /* something of the user's in it: left, and the whole profile with it */
        LOG("profile: %s not deleted: its folder holds other files", keep);
        return 0;
    }
    if (failed || rmdir(path)) {
        LOG("profile: %s not deleted: can't write", keep);
        return -1;
    }
    if (!strcmp(cur.name, keep))
        for (int i = 0; i < n; ++i)
            if (strcmp(l[i].name, keep)) { set_active(l[i].name); break; }
    LOG("profile: %s deleted", keep);
    return 1;
}

void tuning_load(double v[SLIDERS]) {
    char path[PATH_N];
    file_path(SLIDERS_FILE, path, sizeof path);
    char *s = file_get(path, 0);
    memset(v, 0, sizeof(double) * SLIDERS);
    for (char *line = s, *next; line && *line; line = next) {
        next = line + strcspn(line, "\n");
        if (*next) *next++ = 0;
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        for (int i = 0; i < SLIDERS; ++i)
            if (!strcmp(line, SLIDER[i].key)) v[i] = slider_clamp(strtod(eq + 1, 0));
    }
    free(s);
}

/* the profile's old sliders have no copy in the EQ folder yet (old_sliders.c) */
static int old_owed(void) {
    char path[PATH_N], *s;
    file_path(SLIDERS_FILE, path, sizeof path);
    if ((s = file_get(path, 0))) {
        int is = !strncmp(s, SLIDERS_OWED "\n", sizeof SLIDERS_OWED);
        return free(s), is;
    }
    file_path(TUNING_FILE, path, sizeof path);
    return !access(path, F_OK);
}

int tuning_save(const double v[SLIDERS]) {
    char path[PATH_N], text[512];
    size_t n = old_owed() ? (size_t)snprintf(text, sizeof text, SLIDERS_OWED "\n") : 0;
    for (int i = 0; i < SLIDERS; ++i)
        n += (size_t)snprintf(text + n, sizeof text - n, "%s=%g\n", SLIDER[i].key, v[i]);
    file_path(SLIDERS_FILE, path, sizeof path);
    int ok = file_put(path, text, n, 1);
    if (!ok) LOG("profile: can't write %s", path);
    return ok;
}

int tuning_new(void) {
    char path[PATH_N], *s;
    file_path(SLIDERS_FILE, path, sizeof path);
    int is = (s = file_get(path, 0)) && !strncmp(s, SLIDERS_NEW "\n", sizeof SLIDERS_NEW);
    free(s);
    return is;
}

int tuning_flat(const double v[SLIDERS]) {
    for (int i = 0; i < SLIDERS; ++i)
        if (v[i]) return 0;
    return 1;
}

/* ---- The preview song: app_dir/preview.txt, its path on the card; for a CUE track, two lines
 * more: where it starts and ends in that file, in seconds (0: the file's end), and its title ---- */

int place_read(const char *s, place_t *at) {
    double from, to;
    int ok = sscanf(s, "%lf %lf", &from, &to) == 2 && from >= 0 && from < 1e6 && to >= 0 && to < 1e6;
    *at = ok ? (place_t){ from, to, from } : (place_t){ 0 };
    return ok;
}

int preview_song(char *out, size_t n, char *title, size_t tn, place_t *at) {
    char path[PATH_N];
    snprintf(path, sizeof path, "%s/" PREVIEW_FILE, app_dir);
    char *s = file_get(path, 0), *line[3] = { "", "", "" }, *rest = s;
    for (int i = 0; i < 3 && rest; ++i) line[i] = strsep(&rest, "\n");
    int ok = *line[0] && strlen(line[0]) < n;
    place_t place;
    if (!place_read(ok ? line[1] : "", &place)) line[2] = "";
    snprintf(out, n, "%s", ok ? line[0] : "");
    if (title) snprintf(title, tn, "%s", line[2]);
    if (at) *at = place;
    free(s);
    return ok;
}

int preview_song_set(const char *song, const char *title, const place_t *at) {
    char path[PATH_N], text[PATH_N + 400];
    snprintf(path, sizeof path, "%s/" PREVIEW_FILE, app_dir);
    int n = at->start_s > 0 || at->end_s > 0
                ? snprintf(text, sizeof text, "%s\n%.3f %.3f\n%.255s\n", song, at->start_s, at->end_s, title)
                : snprintf(text, sizeof text, "%s\n", song);
    int ok = strlen(song) < PATH_N && n < (int)sizeof text && file_put(path, text, (size_t)n, 1);
    LOG("profile: preview song %s%s", ok ? "" : "not saved: ", song);
    return ok;
}

/* ---- Pod's PEQ before Ear Lab's ------------------------------------------------------------- */

#define APPLIED_MAX (64 * 1024)      /* applied.txt's size: older entries are dropped past it */
/* in the card's EQ folder, for Pod's EQ page to import: before_ear_lab.txt, "before_ear_lab 2.txt"...; the
 * last is written over when there are that many */
#define BACKUP_FILE "before_ear_lab"
#define BACKUPS_MAX 99

/* applied.txt's entries, each an EQ with its lines and the '\n' of its last, an empty line between
 * two. Gives the next entry from *p (moving *p past it) and its length in *n; 0 at the end. */
static const char *applied_next(const char **p, size_t *n) {
    const char *s = *p, *e;
    while (*s == '\n') ++s;
    if (!*s) {
        *p = s;
        return 0;
    }
    e = strstr(s, "\n\n");
    *n = e ? (size_t)(e - s) + 1 : strlen(s);
    *p = s + *n;
    return s;
}

/* 1 when the entry e (n bytes) is the EQ peq, both without the '\n' they end with */
static int same_eq(const char *e, size_t n, const char *peq) {
    size_t pl = strlen(peq);
    if (pl && peq[pl - 1] == '\n') --pl;
    if (n && e[n - 1] == '\n') --n;
    return n == pl && !memcmp(e, peq, n);
}

int peq_backup(const char *peq, char *saved, size_t room) {
    char path[PATH_N + 40], dir[PATH_N + 4], name[32];
    *saved = 0;
    if (!*peq) return 1; /* nothing to keep; a PEQ with no bands can still have a preamp or a balance */
    snprintf(path, sizeof path, "%s/" APPLIED_FILE, app_dir);
    char *applied = file_get(path, 0);
    const char *p = applied, *e;
    size_t n;
    int ours = 0;
    while (applied && !ours && (e = applied_next(&p, &n))) ours = same_eq(e, n, peq);
    free(applied);
    if (ours) return 1;
    snprintf(dir, sizeof dir, "%s/EQ", card_dir);
    mkdir(dir, 0755);
    /* a name of its own, so that no copy is written over: each output can have its own EQ, and Ear Lab's
     * changed on Pod's page is the user's as well. The one that holds this EQ already will do. */
    int have = 0;
    for (int number = 1; number <= BACKUPS_MAX && !have; ++number) {
        if (number == 1) snprintf(name, sizeof name, BACKUP_FILE ".txt");
        else snprintf(name, sizeof name, BACKUP_FILE " %d.txt", number);
        snprintf(path, sizeof path, "%s/%s", dir, name);
        if (access(path, F_OK)) break;
        char *text = file_get(path, 0);
        have = text && !strcmp(text, peq);
        free(text);
    }
    int ok = have || file_put(path, peq, strlen(peq), 1);
    LOG("profile: Pod's PEQ before Ear Lab's %s %s", have ? "is in" : ok ? "saved to" : "couldn't be saved to", path);
    if (ok) snprintf(saved, room, "%s", name);
    return ok;
}

/* Records peq first in applied.txt, then the earlier entries (not peq's own) while they fit in
 * APPLIED_MAX: an entry is kept whole or dropped, from the oldest end. */
void peq_applied(const char *peq) {
    char path[PATH_N], *old, *text;
    size_t pl = strlen(peq), n, el, cap = pl + 2 > APPLIED_MAX ? pl + 2 : APPLIED_MAX;
    int nl = pl && peq[pl - 1] == '\n';
    const char *p, *e;
    snprintf(path, sizeof path, "%s/" APPLIED_FILE, app_dir);
    old = file_get(path, 0), p = old;
    if (old && (e = applied_next(&p, &el)) && same_eq(e, el, peq)) return free(old); /* the newest already */
    text = malloc(cap);
    if (!text) { /* no memory: peq alone */
        if (!file_put(path, peq, pl, 1)) LOG("profile: can't write %s", path);
        return free(old);
    }
    memcpy(text, peq, pl), n = pl;
    if (!nl) text[n++] = '\n';
    p = old;
    while (old && (e = applied_next(&p, &el))) {
        size_t cost = el + (e[el - 1] != '\n') + 1; /* with the empty line before it */
        if (same_eq(e, el, peq)) continue;
        if (n + cost > APPLIED_MAX) break;
        text[n++] = '\n';
        memcpy(text + n, e, el), n += el;
        if (e[el - 1] != '\n') text[n++] = '\n';
    }
    free(old);
    if (!file_put(path, text, n, 1)) LOG("profile: can't write %s", path);
    free(text);
}

/* ---- The calibration ----------------------------------------------------------------------- */

/* fit: the filters fitted too, as the preset needs; without, the date, strength and matches alone */
static int calib_read_at(calib_t *c, const char *path, int fit) {
    char *s = file_get(path, 0);
    int bands = 0;
    memset(c, 0, sizeof *c);
    c->strength = 50;
    for (char *line = s, *next; line && *line; line = next) {
        next = line + strcspn(line, "\n");
        if (*next) *next++ = 0;
        char *v = strchr(line, '=');
        if (!v) continue;
        *v++ = 0;
        if (!strcmp(line, "date")) snprintf(c->date, sizeof c->date, "%s", v);
        else if (!strcmp(line, "strength")) c->strength = atoi(v);
        else if (!strcmp(line, "unheard"))
            for (char *t = v; *t; t += strcspn(t, ",") + !!t[strcspn(t, ",")]) {
                double hz = strtod(t, 0);
                for (int i = 0; i < CAL_BANDS; ++i)
                    if (fabs(hz - CAL_FC[i]) < CAL_FC[i] * 0.05) c->unheard |= 1u << i;
            }
        else if (!strncmp(line, "match", 5)) {
            double hz = strtod(line + 5, 0), m = strtod(v, 0);
            for (int i = 0; i < CAL_BANDS; ++i)
                if (fabs(hz - CAL_FC[i]) < CAL_FC[i] * 0.05)
                    c->match[i] = m < CAL_MIN ? CAL_MIN : m > CAL_MAX ? CAL_MAX : m, bands |= 1 << i;
        }
    }
    free(s);
    if (c->strength < 0 || c->strength > 100) c->strength = 50;
    c->strength = c->strength / STRENGTH_STEP * STRENGTH_STEP;
    if (bands != (1 << CAL_BANDS) - 1) return memset(c, 0, sizeof *c), 0; /* none, or not whole */
    c->have = c->saved = 1;
    if (fit) calib_fit(c);
    return 1;
}

static int calib_read(calib_t *c, const char *name) {
    char path[PATH_N];
    file_path(name, path, sizeof path);
    return calib_read_at(c, path, 1);
}

int calib_load_of(const char *name, calib_t *c) {
    char path[PATH_N];
    prof_path(name, CALIB_FILE, path, sizeof path);
    return calib_read_at(c, path, 0);
}

int calib_load(calib_t *c) { return calib_read(c, CALIB_FILE); }
int calib_load_prev(calib_t *c) { return calib_read(c, CALIB_FILE ".1"); }

int calib_save(calib_t *c, int fresh) {
    char path[PATH_N], old[PATH_N + 4], next[PATH_N + 8], text[1024];
    file_path(CALIB_FILE, path, sizeof path);
    snprintf(old, sizeof old, "%s.1", path);
    snprintf(next, sizeof next, "%s.next", path);
    if (fresh || !c->date[0]) {
        time_t now = time(0);
        strftime(c->date, sizeof c->date, "%Y-%m-%d %H:%M", localtime(&now));
    }
    size_t n = (size_t)snprintf(text, sizeof text, "date=%s\nstrength=%d\n", c->date, c->strength);
    for (int i = 0; i < CAL_BANDS; ++i)
        n += (size_t)snprintf(text + n, sizeof text - n, "match%.0f=%g\n", round(CAL_FC[i]), c->match[i]);
    /* the bands not heard, by their centres: "unheard=12699" */
    for (int i = 0, first = 1; i < CAL_BANDS; ++i)
        if (c->unheard >> i & 1)
            n += (size_t)snprintf(text + n, sizeof text - n, "%s%.0f", first ? "unheard=" : ",", round(CAL_FC[i])), first = 0;
    if (c->unheard) n += (size_t)snprintf(text + n, sizeof text - n, "\n");
    /* a fresh one written whole first, and only then the one before moved to .1 (for comparing
     * and Discard): a full card leaves the calibration in use as it was. One not on the card yet
     * is a fresh one too, so the one in use is kept as .1 */
    int ok;
    if (fresh || !c->saved) {
        ok = file_put(next, text, n, 1);
        int moved = ok && !rename(path, old);
        if (moved) c->replaced = 1;
        ok = ok && !rename(next, path);
        if (!ok && moved && !rename(old, path)) c->replaced = 0; /* the one in use stays in use */
        /* with neither in place, the new one is left for store_recover to put there */
        if (!ok && !access(path, F_OK)) unlink(next);
    } else
        ok = file_put(path, text, n, 1);
    if (!ok) LOG("profile: can't write %s", path);
    c->have = ok || c->have;
    if (ok) c->saved = 1;
    return ok;
}

int calib_reset(void) {
    char path[PATH_N], old[PATH_N + 4];
    file_path(CALIB_FILE, path, sizeof path);
    snprintf(old, sizeof old, "%s.1", path);
    int ok = !rename(path, old); /* kept, though nothing brings it back: Discard only undoes its own session */
    LOG("profile: calibration %s", ok ? "reset, kept as calib.txt.1" : "not reset: none");
    return ok;
}

int calib_discard(const calib_t *c) {
    char path[PATH_N], old[PATH_N + 4];
    if (!c->saved) { /* never on the card: calib.txt is the one in use, so nothing to bring back */
        LOG("profile: calibration discarded, it was never saved");
        return 1;
    }
    file_path(CALIB_FILE, path, sizeof path);
    snprintf(old, sizeof old, "%s.1", path);
    int ok = c->replaced && !access(old, F_OK) ? !rename(old, path) : !unlink(path) || errno == ENOENT;
    LOG("profile: calibration %s", !ok ? "not discarded: can't write" : access(path, F_OK) ? "discarded, none kept" : "discarded, the one before back");
    return ok;
}

/* ---- Recovery after a power cut ------------------------------------------------------------ */

/* The first entry in profiles/ named .renaming or .renaming-<rest>, a folder: its name in out.
 * 0 when there is none. */
static int find_renaming(char *out, size_t n) {
    char dir[PATH_N];
    struct stat st;
    int found = 0;
    snprintf(dir, sizeof dir, "%s/profiles", app_dir);
    DIR *d = opendir(dir);
    for (struct dirent *de; d && !found && (de = readdir(d));) {
        if (strcmp(de->d_name, ".renaming") && strncmp(de->d_name, ".renaming-", 10)) continue;
        if (!fstatat(dirfd(d), de->d_name, &st, 0) && S_ISDIR(st.st_mode)) snprintf(out, n, "%s", de->d_name), found = 1;
    }
    if (d) closedir(d);
    return found;
}

/* A folder left mid-rename gets its profile's name, or "Recovered" when its rest is no clean name.
 * Found one entry at a time, since each rename changes the listing; a failed rename stops the pass. */
static void recover_folders(void) {
    char from[PATH_N], to[PATH_N], found[256], name[PROFILE_NAME + 8];
    while (find_renaming(found, sizeof found)) {
        int clean = !strncmp(found, ".renaming-", 10) && profile_clean_name(found + 10, name, sizeof name) &&
                    !strcmp(name, found + 10);
        if (!clean) snprintf(name, sizeof name, "Recovered");
        unique(name, sizeof name, 0);
        prof_path(found, 0, from, sizeof from), prof_path(name, 0, to, sizeof to);
        if (rename(from, to)) {
            LOG("profile: folder %s not recovered", found);
            return;
        }
        LOG("profile: folder %s recovered as %s", found, name);
    }
}

/* A save cut between its renames leaves calib.txt.next, the fresh calibration. Where calib.txt is
 * in place the save moved nothing, so the leftover goes; where it is not, a whole one takes its
 * place and one that isn't whole is removed. */
static void recover_calibs(void) {
    prof_t l[PROFILES_MAX];
    int n = profile_list(l, PROFILES_MAX);
    for (int i = 0; i < n; ++i) {
        char next[PATH_N], path[PATH_N];
        struct stat st;
        calib_t c;
        prof_path(l[i].name, CALIB_FILE ".next.new", next, sizeof next);
        if (!unlink(next)) LOG("profile: %s: calib.txt.next.new removed, half written", l[i].name);
        prof_path(l[i].name, CALIB_FILE ".next", next, sizeof next);
        prof_path(l[i].name, CALIB_FILE, path, sizeof path);
        if (stat(next, &st) || !S_ISREG(st.st_mode)) continue;
        if (!access(path, F_OK)) {
            unlink(next);
            LOG("profile: %s: calib.txt.next removed, calib.txt is in place", l[i].name);
        } else if (!calib_read_at(&c, next, 0)) {
            unlink(next);
            LOG("profile: %s: calib.txt.next removed, not whole", l[i].name);
        } else if (!rename(next, path)) {
            LOG("profile: %s: calib.txt.next put back as calib.txt", l[i].name);
        } else
            LOG("profile: %s: calib.txt.next not put back", l[i].name);
    }
}

/* Run at the server's start: finishes or undoes what a power cut left between two renames. Logs
 * each thing done. Makes nothing on a card with no profiles folder. */
void store_recover(void) {
    char dir[PATH_N];
    struct stat st;
    snprintf(dir, sizeof dir, "%s/profiles", app_dir);
    if (stat(dir, &st) || !S_ISDIR(st.st_mode)) return;
    recover_folders();
    recover_calibs();
}

/* ---- The preset: the calibration at its strength, then Tuning's sliders ------------------------ */

void profile_bands(const calib_t *c, const double v[SLIDERS], preset_t *p, int keep) {
    if (c && c->have) calib_bands(c, c->strength, p, keep);
    tuning_bands(v, p, keep);
}

void profile_chain(const calib_t *c, const double v[SLIDERS], int bypass, int rate, chain_t *out) {
    static const double ZERO[SLIDERS];
    preset_t p = { 0 };
    calib_t off = *c;
    off.strength = 0;
    profile_bands(c, v, &p, 1);
    double pre = preset_auto_preamp(&p, rate);
    if (bypass) {
        /* as loud as the EQ: its preamp and what the bands do to music's loudness, together 0 dB at
         * most, as the preamp makes room for the bands' largest gain */
        pre += loud_change(&p, rate);
        /* the bands at 0 dB in their places: the player fades from one chain to the next band by band */
        p.n = 0, profile_bands(&off, ZERO, &p, 1);
    }
    chain_make(&p, rate, pre, out);
}

int volume_too_high(int start, int now, int applied) { return !applied && start >= 0 && now > start; }

int profile_text(const calib_t *c, const double v[SLIDERS], char *out, size_t n) {
    preset_t p = { 0 };
    profile_bands(c, v, &p, 0);
    return preset_text(&p, out, n) > 0;
}

const char *export_name(void) {
    static char name[PROFILE_NAME + 32];
    prof_t p;
    profile_active(&p);
    snprintf(name, sizeof name, "Ear Lab - %s.txt", p.name);
    return name;
}

int profile_export(const calib_t *c, const double v[SLIDERS]) {
    char dir[PATH_N + 4], path[PATH_N + 72], text[4096];
    snprintf(dir, sizeof dir, "%s/EQ", card_dir); /* /mnt/mmc/EQ, where Pod's EQ page imports from */
    mkdir(dir, 0755);
    snprintf(path, sizeof path, "%s/%s", dir, export_name());
    int ok = profile_text(c, v, text, sizeof text) && file_put(path, text, strlen(text), 1);
    LOG("profile: %s %s", ok ? "exported" : "can't export", path);
    return ok;
}
