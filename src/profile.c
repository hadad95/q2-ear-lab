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

static void prof_path(const char *name, const char *file, char *out, size_t room) {
    snprintf(out, room, "%s/profiles/%s%s%s", app_dir, name, file ? "/" : "", file ? file : "");
}

static int by_name(const void *one, const void *other) {
    return strcasecmp(((const prof_t *)one)->name, ((const prof_t *)other)->name);
}

static int hidden; /* folders the last profile_list left out */

int profile_list(prof_t *out, int max) {
    char dir[PATH_N], path[PATH_N];
    int count = 0;
    hidden = 0;
    snprintf(dir, sizeof dir, "%s/profiles", app_dir);
    DIR *folder = opendir(dir);
    for (struct dirent *de; folder && (de = readdir(folder));) {
        struct stat st;
        if (de->d_name[0] == '.') continue; /* hidden, ours mid-rename */
        prof_path(de->d_name, 0, path, sizeof path);
        if (stat(path, &st) || !S_ISDIR(st.st_mode)) continue;
        if (count == max || strlen(de->d_name) > PROFILE_NAME) {
            ++hidden;
            continue;
        }
        memcpy(out[count].name, de->d_name, strlen(de->d_name) + 1), ++count; /* within PROFILE_NAME: checked */
    }
    if (folder) closedir(folder);
    qsort(out, (size_t)count, sizeof *out, by_name);
    return count;
}

int profiles_hidden(void) {
    prof_t list[PROFILES_MAX];
    profile_list(list, PROFILES_MAX);
    return hidden;
}

/* name is a profile's: a folder there, listed or past PROFILES_MAX, so no "..", no "/" and no hidden one (the
 * name comes from the page too). A folder on the card under an unclean name still counts. */
static int exists(const char *name) {
    char path[PATH_N];
    struct stat st;
    if (!*name || *name == '.' || strchr(name, '/') || strlen(name) > PROFILE_NAME) return 0;
    prof_path(name, 0, path, sizeof path);
    return !stat(path, &st) && S_ISDIR(st.st_mode);
}

/* was: the name it still has, while it is being renamed; 0 none */
static int set_active(const char *name, const char *was) {
    char path[PATH_N], text[2 * sizeof(prof_t)];
    snprintf(path, sizeof path, "%s/" ACTIVE_FILE, app_dir);
    int len = snprintf(text, sizeof text, "%s\n%s%s", name, was ? was : "", was ? "\n" : "");
    return file_put(path, text, (size_t)len, 1);
}

static int make_dir(const char *name) {
    char path[PATH_N];
    snprintf(path, sizeof path, "%s/profiles", app_dir);
    mkdir(path, 0755);
    prof_path(name, 0, path, sizeof path);
    struct stat st;
    return (!mkdir(path, 0755) && (folder_sync(path), 1)) || (!stat(path, &st) && S_ISDIR(st.st_mode));
}

/* The profile in use: profile.txt's, by its second name when a rename was cut short, else the first by
 * name; with none at all, "Default" is made. */
int profile_active(prof_t *profile) {
    static prof_t list[PROFILES_MAX];
    char path[PATH_N];
    int count = profile_list(list, PROFILES_MAX);
    if (!count) {
        snprintf(profile->name, sizeof profile->name, "Default");
        if (!make_dir("Default")) {
            LOG("profile: can't make the Default profile");
            return 0;
        }
        set_active("Default", 0);
        LOG("profile: Default made");
        return 1;
    }
    snprintf(path, sizeof path, "%s/" ACTIVE_FILE, app_dir);
    char *text = text_get(path);
    *profile = list[0];
    char *rest = text, *name;
    for (int found = 0; !found && (name = strsep(&rest, "\n"));) {
        for (int i = 0; i < count; ++i) /* case aside: FAT can't tell names apart by case alone */
            if (!strcasecmp(list[i].name, name)) *profile = list[i], found = 1;
        if (!found && exists(name)) snprintf(profile->name, sizeof profile->name, "%s", name), found = 1; /* past the list's end */
    }
    free(text);
    return 1;
}

/* the active profile's folder, for a file in it */
static void file_path(const char *file, char *out, size_t room) {
    prof_t profile;
    if (profile_active(&profile)) prof_path(profile.name, file, out, room);
    else snprintf(out, room, "%s/%s", app_dir, file); /* the card can't take a folder: app_dir's */
}

int profile_use(const char *name) {
    if (!exists(name)) return 0;
    int ok = set_active(name, 0);
    LOG("profile: %s %s", name, ok ? "in use" : "not set: can't write");
    return ok ? 1 : -1;
}

int profile_clean_name(const char *in, char *out, size_t room) {
    size_t used = 0, max = room - 1 < PROFILE_NAME ? room - 1 : PROFILE_NAME;
    for (const unsigned char *from = (const unsigned char *)in; *from;) {
        /* one character whole: its lead byte says how long; a stray byte counts as one */
        size_t len = *from >= 0xf0 ? 4 : *from >= 0xe0 ? 3 : *from >= 0xc0 ? 2 : 1;
        for (size_t i = 1; i < len; ++i)
            if ((from[i] & 0xc0) != 0x80) len = 1;
        unsigned char ch = len > 1 ? 0 : *from < 32 || *from == 127 ? ' ' : strchr("/\\:*?\"<>|%", *from) ? '-' : *from;
        /* none leading or doubled; no leading dot, which would hide the folder (% goes too, the
         * page's escape character) */
        if ((ch == ' ' && (!used || out[used - 1] == ' ')) || (ch == '.' && !used)) { from += len; continue; }
        if (used + len > max) break;
        if (len > 1) memcpy(out + used, from, len);
        else out[used] = (char)(ch >= 0x80 ? '-' : ch); /* a stray byte of no character */
        used += len, from += len;
    }
    /* a name FAT keeps for a device, alone or before a dot: the card would refuse its folder */
    static const char *const DEVICE[] = { "aux", "con", "nul", "prn", "com", "lpt" };
    out[used] = 0;
    size_t base = strcspn(out, ".");
    for (size_t i = 0; i < sizeof DEVICE / sizeof *DEVICE; ++i) {
        int port = i > 3; /* com1 to com9 */
        if (base != (port ? 4u : 3u) || strncasecmp(out, DEVICE[i], 3) || (port && (out[3] < '1' || out[3] > '9'))) continue;
        if (used == max) /* its last character makes room */
            while (((unsigned char)out[--used] & 0xc0) == 0x80) {
            }
        memmove(out + base + 1, out + base, used - base), out[base] = '-', ++used;
        break;
    }
    while (used && (out[used - 1] == ' ' || out[used - 1] == '.')) --used; /* nor a trailing one; FAT drops dots */
    out[used] = 0;
    return used > 0;
}

/* the two names are one folder: to a card that doesn't tell case apart, in letters strcasecmp doesn't know too */
static int same_folder(const char *one, const char *other) {
    char path[PATH_N], path2[PATH_N];
    struct stat st, st2;
    prof_path(one, 0, path, sizeof path), prof_path(other, 0, path2, sizeof path2);
    return !stat(path, &st) && !stat(path2, &st2) && st.st_dev == st2.st_dev && st.st_ino == st2.st_ino;
}

/* name, made unique among the profiles and whatever else is in their folder (but not against skip's own):
 * "Name 2", "Name 3"... The card's FAT doesn't tell case apart, so neither does this. */
static void unique(char *name, size_t size, const char *skip) {
    prof_t list[PROFILES_MAX];
    int count = profile_list(list, PROFILES_MAX);
    char base[PROFILE_NAME + 1], try[PROFILE_NAME + 8];
    snprintf(base, sizeof base, "%s", name);
    snprintf(try, sizeof try, "%s", base);
    for (int k = 2;; ++k) {
        char path[PATH_N];
        prof_path(try, 0, path, sizeof path);
        int clash = !access(path, F_OK) && !(skip && same_folder(try, skip));
        for (int i = 0; i < count; ++i)
            if ((!skip || strcasecmp(list[i].name, skip)) && !strcasecmp(list[i].name, try)) clash = 1;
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
    snprintf(name, size, "%s", try);
}

void profile_unique(char *name, size_t size) { unique(name, size, 0); }

int profile_new(const char *name_in, char *made, size_t room) {
    prof_t list[PROFILES_MAX];
    char name[PROFILE_NAME + 8];
    int count = profile_list(list, PROFILES_MAX);
    if (count >= PROFILES_MAX) return -1;
    if (name_in) {
        if (!profile_clean_name(name_in, name, sizeof name)) return -2;
    } else
        snprintf(name, sizeof name, "Profile %d", count + 1);
    unique(name, sizeof name, 0);
    int dir_made = make_dir(name);
    if (!dir_made || !set_active(name, 0)) {
        char path[PATH_N];
        prof_path(name, 0, path, sizeof path);
        if (dir_made) rmdir(path); /* or it would be listed, and the next try make another */
        LOG("profile: can't make %s", name);
        return 0;
    }
    LOG("profile: %s made, in use", name);
    if (made) snprintf(made, room, "%s", name);
    return 1;
}

/* a profile's folder moved from one name to another; a change of case alone goes by
 * profiles/.renaming-<to>, FAT taking the two names for one. The new name is on the card meanwhile,
 * so store_recover can finish the move. */
static int move_profile(const char *from, const char *to) {
    char old[PATH_N], new[PATH_N], mid[PATH_N];
    prof_path(from, 0, old, sizeof old), prof_path(to, 0, new, sizeof new);
    if (strcasecmp(from, to) && !same_folder(from, to)) return !rename(old, new) && (folder_sync(new), 1);
    snprintf(mid, sizeof mid, "%s/profiles/.renaming-%s", app_dir, to);
    if (rename(old, mid)) return 0;
    if (!rename(mid, new)) return folder_sync(new), 1;
    if (rename(mid, old)) LOG("profile: %s left in %s: can't move it back", from, mid);
    return 0;
}

int profile_rename(const char *old, const char *name_in, char *made, size_t room) {
    char name[PROFILE_NAME + 8];
    prof_t cur;
    if (!exists(old)) return 0;
    if (!profile_clean_name(name_in, name, sizeof name)) return -2;
    unique(name, sizeof name, old);
    profile_active(&cur);
    int ok = 1;
    if (strcmp(old, name)) {
        /* the one in use must follow its folder: both names are on the card first, so it does wherever the
         * power is cut; a card that can't take them keeps the old one */
        int used = !strcmp(cur.name, old);
        ok = (!used || set_active(name, old)) && move_profile(old, name);
        if (!ok && used) set_active(old, 0);
    }
    LOG("profile: %s %s %s", old, ok ? "renamed" : "not renamed: can't", name);
    if (ok && made) snprintf(made, room, "%s", name);
    return ok;
}

/* what a profile's folder holds, and the endings of one half written */
static const char *const FILES[] = { SLIDERS_FILE, TUNING_FILE, CALIB_FILE, CALIB_FILE ".1", CALIB_OLD_FILE };
static const char *const ENDING[] = { "", ".new", ".next", ".next.new" };

/* a file that goes with its profile: Ear Lab's own, or one that a Mac or Windows leaves in a folder it
 * opens */
static int own_file(const char *file) {
    if (!strcmp(file, ".DS_Store") || !strncmp(file, "._", 2) || !strcasecmp(file, "Thumbs.db") || !strcasecmp(file, "desktop.ini")) return 1;
    for (size_t i = 0; i < sizeof FILES / sizeof *FILES; ++i) {
        size_t len = strlen(FILES[i]);
        for (size_t k = 0; !strncmp(file, FILES[i], len) && k < sizeof ENDING / sizeof *ENDING; ++k)
            if (!strcmp(file + len, ENDING[k])) return 1;
    }
    return 0;
}

/* A deleted profile's folder, out of the list from its rename on: emptied and removed, now or, after a power
 * cut or a card that failed, at the next delete or the server's next start. */
#define DELETED "/profiles/.deleting"
static void deleted_clear(void) {
    char path[PATH_N];
    snprintf(path, sizeof path, "%s" DELETED, app_dir);
    DIR *folder = opendir(path);
    if (!folder) return;
    for (struct dirent *entry; (entry = readdir(folder));)
        if (own_file(entry->d_name)) unlinkat(dirfd(folder), entry->d_name, 0);
    closedir(folder);
    LOG("profile: a deleted profile's folder %s", rmdir(path) ? "still there: can't write" : "removed");
}

int profile_delete(const char *name) {
    prof_t list[PROFILES_MAX], cur;
    char path[PATH_N], gone[PATH_N], keep[PROFILE_NAME + 8];
    int count = profile_list(list, PROFILES_MAX);
    if (count < 2 || !exists(name)) return 0; /* the last one stays */
    snprintf(keep, sizeof keep, "%s", name); /* name may be one of list's, or cur's */
    profile_active(&cur);
    prof_path(keep, 0, path, sizeof path);
    DIR *folder = opendir(path);
    if (!folder) return -1;
    int others = 0;
    for (struct dirent *entry; !others && (entry = readdir(folder));) {
        struct stat st;
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
        others = !own_file(entry->d_name) || fstatat(dirfd(folder), entry->d_name, &st, 0) || !S_ISREG(st.st_mode);
    }
    closedir(folder);
    if (others) { /* something of the user's in it: left, and the whole profile with it */
        LOG("profile: %s not deleted: its folder holds other files", keep);
        return 0;
    }
    /* gone in one step, then emptied: cut short, it isn't left in the list with some of its files gone */
    deleted_clear();
    snprintf(gone, sizeof gone, "%s" DELETED, app_dir);
    if (rename(path, gone)) {
        LOG("profile: %s not deleted: can't write", keep);
        return -1;
    }
    folder_sync(gone);
    if (!strcmp(cur.name, keep))
        for (int i = 0; i < count; ++i)
            if (strcmp(list[i].name, keep)) { set_active(list[i].name, 0); break; }
    LOG("profile: %s deleted", keep);
    deleted_clear();
    return 1;
}

void tuning_load(double values[SLIDERS]) {
    char path[PATH_N];
    file_path(SLIDERS_FILE, path, sizeof path);
    char *text = text_get(path);
    memset(values, 0, sizeof(double) * SLIDERS);
    for (char *line = text, *next; line && *line; line = next) {
        next = line + strcspn(line, "\n");
        if (*next) *next++ = 0;
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        for (int i = 0; i < SLIDERS; ++i)
            if (!strcmp(line, SLIDER[i].key)) values[i] = slider_clamp(strtod(eq + 1, 0));
    }
    free(text);
}

/* the profile's old sliders have no copy in the EQ folder yet (old_sliders.c) */
static int old_owed(void) {
    char path[PATH_N], *text;
    file_path(SLIDERS_FILE, path, sizeof path);
    if ((text = text_get(path))) {
        int is = !strncmp(text, SLIDERS_OWED "\n", sizeof SLIDERS_OWED);
        return free(text), is;
    }
    file_path(TUNING_FILE, path, sizeof path);
    return !access(path, F_OK);
}

int tuning_save(const double values[SLIDERS]) {
    char path[PATH_N], text[512];
    size_t len = old_owed() ? (size_t)snprintf(text, sizeof text, SLIDERS_OWED "\n") : 0;
    for (int i = 0; i < SLIDERS; ++i)
        len += (size_t)snprintf(text + len, sizeof text - len, "%s=%g\n", SLIDER[i].key, values[i]);
    file_path(SLIDERS_FILE, path, sizeof path);
    int ok = file_put(path, text, len, 1);
    if (!ok) LOG("profile: can't write %s", path);
    return ok;
}

int tuning_new(void) {
    char path[PATH_N], *text;
    file_path(SLIDERS_FILE, path, sizeof path);
    int is = (text = text_get(path)) && !strncmp(text, SLIDERS_NEW "\n", sizeof SLIDERS_NEW);
    free(text);
    return is;
}

int tuning_flat(const double values[SLIDERS]) {
    for (int i = 0; i < SLIDERS; ++i)
        if (values[i]) return 0;
    return 1;
}

/* ---- The preview song: app_dir/preview.txt, its path on the card; for a CUE track, two lines
 * more: where it starts and ends in that file, in seconds (0: the file's end), and its title ---- */

int place_read(const char *text, place_t *at) {
    double from, to;
    int ok = sscanf(text, "%lf %lf", &from, &to) == 2 && from >= 0 && from < 1e6 && to >= 0 && to < 1e6;
    *at = ok ? (place_t){ from, to, from } : (place_t){ 0 };
    return ok;
}

int preview_song(char *out, size_t room, char *title, size_t tn, place_t *at) {
    char path[PATH_N];
    snprintf(path, sizeof path, "%s/" PREVIEW_FILE, app_dir);
    char *text = text_get(path), *line[3] = { "", "", "" }, *rest = text;
    for (int i = 0; i < 3 && rest; ++i) line[i] = strsep(&rest, "\n");
    int ok = *line[0] && strlen(line[0]) < room;
    place_t place;
    if (!place_read(ok ? line[1] : "", &place)) line[2] = "";
    snprintf(out, room, "%s", ok ? line[0] : "");
    if (title) snprintf(title, tn, "%s", line[2]);
    if (at) *at = place;
    free(text);
    return ok;
}

int preview_song_set(const char *song, const char *title, const place_t *at) {
    char path[PATH_N], text[PATH_N + 400];
    snprintf(path, sizeof path, "%s/" PREVIEW_FILE, app_dir);
    int len = at->start_s > 0 || at->end_s > 0
                ? snprintf(text, sizeof text, "%s\n%.3f %.3f\n%.255s\n", song, at->start_s, at->end_s, title)
                : snprintf(text, sizeof text, "%s\n", song);
    int ok = strlen(song) < PATH_N && len < (int)sizeof text && file_put(path, text, (size_t)len, 1);
    LOG("profile: preview song %s%s", ok ? "" : "not saved: ", song);
    return ok;
}

int preview_song_clear(void) {
    char path[PATH_N];
    snprintf(path, sizeof path, "%s/" PREVIEW_FILE, app_dir);
    int ok = !unlink(path) || errno == ENOENT;
    if (ok) folder_sync(path);
    LOG("profile: no preview song%s", ok ? "" : ": not removed");
    return ok;
}

/* ---- Pod's PEQ before Ear Lab's ------------------------------------------------------------- */

#define APPLIED_MAX (256 * 1024)     /* applied.txt's size: older entries are dropped past it */
/* in the card's EQ folder, for Pod's EQ page to import: before_ear_lab.txt, "before_ear_lab 2.txt"... With
 * that many, an EQ isn't replaced: no copy is ever written over */
#define BACKUP_FILE "before_ear_lab"
#define BACKUPS_MAX 999

/* applied.txt's entries, each an EQ with its lines and the '\n' of its last, an empty line between
 * two. Gives the next entry from *pos (moving *pos past it) and its length in *len; 0 at the end. */
static const char *applied_next(const char **pos, size_t *len) {
    const char *start = *pos, *end;
    while (*start == '\n') ++start;
    if (!*start) {
        *pos = start;
        return 0;
    }
    end = strstr(start, "\n\n");
    *len = end ? (size_t)(end - start) + 1 : strlen(start);
    *pos = start + *len;
    return start;
}

/* 1 when entry (len bytes) is the EQ peq, both without the '\n' they end with */
static int same_eq(const char *entry, size_t len, const char *peq) {
    size_t pl = strlen(peq);
    if (pl && peq[pl - 1] == '\n') --pl;
    if (len && entry[len - 1] == '\n') --len;
    return len == pl && !memcmp(entry, peq, len);
}

/* 1 for an EQ nobody has set: every band off and at 0 dB, no preamp and no balance, as Q2 Pod starts out */
static int unset_eq(const char *peq) {
    for (const char *line = peq, *end; *line; line = *end ? end + 1 : end) {
        end = line + strcspn(line, "\n");
        const char *off = strstr(line, ": OFF "), *gain = strstr(line, " Gain 0 dB ");
        if (strncmp(line, "Filter ", 7) || !off || off > end || !gain || gain > end) return 0;
    }
    return 1;
}

int peq_ours(const char *peq) {
    char path[PATH_N];
    snprintf(path, sizeof path, "%s/" APPLIED_FILE, app_dir);
    char *applied = file_get(path, 0);
    const char *pos = applied, *entry;
    size_t len;
    int ours = 0;
    while (applied && !ours && (entry = applied_next(&pos, &len))) ours = same_eq(entry, len, peq);
    free(applied);
    return ours;
}

int peq_backup(const char *peq, char *saved, size_t room) {
    char path[PATH_N + 40], dir[PATH_N + 4], name[32];
    *saved = 0;
    if (unset_eq(peq)) return 1; /* nothing to keep; a PEQ with no bands can still have a preamp or a balance */
    if (peq_ours(peq)) return 1;
    snprintf(dir, sizeof dir, "%s/EQ", card_dir);
    mkdir(dir, 0755);
    /* a name of its own, so that no copy is written over: each output can have its own EQ, and Ear Lab's
     * changed on Pod's page is the user's as well. The one that holds this EQ already will do. */
    int have = 0, room_left = 0;
    for (int number = 1; number <= BACKUPS_MAX && !have; ++number) {
        if (number == 1) snprintf(name, sizeof name, BACKUP_FILE ".txt");
        else snprintf(name, sizeof name, BACKUP_FILE " %d.txt", number);
        snprintf(path, sizeof path, "%s/%s", dir, name);
        if (access(path, F_OK)) {
            room_left = 1;
            break;
        }
        char *text = file_get(path, 0);
        have = text && !strcmp(text, peq);
        free(text);
    }
    int ok = have || (room_left && file_put(path, peq, strlen(peq), 1));
    LOG("profile: Pod's PEQ before Ear Lab's %s %s", have ? "is in" : ok ? "saved to" : "couldn't be saved to", path);
    if (ok) snprintf(saved, room, "%s", name);
    return ok;
}

/* before.txt: the file's name, then the mode */
void peq_before_note(const char *name, const char *mode) {
    char path[PATH_N], text[BEFORE_NAME + 16];
    snprintf(path, sizeof path, "%s/" BEFORE_FILE, app_dir);
    int len = snprintf(text, sizeof text, "%.31s\n%.7s\n", name, mode);
    if (!file_put(path, text, (size_t)len, 1)) LOG("profile: can't write %s", path);
}

char *peq_before(char *name, char *mode) {
    char path[PATH_N + 40];
    snprintf(path, sizeof path, "%s/" BEFORE_FILE, app_dir);
    char *text = text_get(path);
    int ok = text && sscanf(text, "%31[^/\n]\n%7s", name, mode) == 2;
    free(text);
    if (!ok) return 0;
    snprintf(path, sizeof path, "%s/EQ/%s", card_dir, name);
    return text_get(path);
}

/* Records peq first in applied.txt, then the earlier entries (not peq's own) while they fit in
 * APPLIED_MAX: an entry is kept whole or dropped, from the oldest end. */
void peq_applied(const char *peq) {
    char path[PATH_N], *old, *text;
    size_t pl = strlen(peq), len, el, cap = pl + 2 > APPLIED_MAX ? pl + 2 : APPLIED_MAX;
    int nl = pl && peq[pl - 1] == '\n';
    const char *pos, *entry;
    snprintf(path, sizeof path, "%s/" APPLIED_FILE, app_dir);
    old = file_get(path, 0), pos = old;
    if (old && (entry = applied_next(&pos, &el)) && same_eq(entry, el, peq)) return free(old); /* the newest already */
    text = malloc(cap);
    if (!text) { /* no memory: peq alone */
        if (!file_put(path, peq, pl, 1)) LOG("profile: can't write %s", path);
        return free(old);
    }
    memcpy(text, peq, pl), len = pl;
    if (!nl) text[len++] = '\n';
    pos = old;
    while (old && (entry = applied_next(&pos, &el))) {
        size_t cost = el + (entry[el - 1] != '\n') + 1; /* with the empty line before it */
        if (same_eq(entry, el, peq)) continue;
        if (len + cost > APPLIED_MAX) break;
        text[len++] = '\n';
        memcpy(text + len, entry, el), len += el;
        if (entry[el - 1] != '\n') text[len++] = '\n';
    }
    free(old);
    if (!file_put(path, text, len, 1)) LOG("profile: can't write %s", path);
    free(text);
}

/* ---- The calibration ----------------------------------------------------------------------- */

/* fit: the filters fitted too, as the preset needs; without, the date, strength and matches alone */
static int calib_read_at(calib_t *cal, const char *path, int fit) {
    char *text = text_get(path);
    int bands = 0;
    memset(cal, 0, sizeof *cal);
    cal->strength = 50;
    for (char *line = text, *next; line && *line; line = next) {
        next = line + strcspn(line, "\n");
        if (*next) *next++ = 0;
        char *value = strchr(line, '=');
        if (!value) continue;
        *value++ = 0;
        if (!strcmp(line, "date")) snprintf(cal->date, sizeof cal->date, "%s", value);
        else if (!strcmp(line, "strength")) cal->strength = atoi(value);
        else if (!strcmp(line, "unheard"))
            for (char *item = value; *item; item += strcspn(item, ",") + !!item[strcspn(item, ",")]) {
                double hz = strtod(item, 0);
                for (int i = 0; i < CAL_BANDS; ++i)
                    if (fabs(hz - CAL_FC[i]) < CAL_FC[i] * 0.05) cal->unheard |= 1u << i;
            }
        else if (!strncmp(line, "match", 5)) {
            double hz = strtod(line + 5, 0), match = strtod(value, 0);
            for (int i = 0; i < CAL_BANDS; ++i)
                if (fabs(hz - CAL_FC[i]) < CAL_FC[i] * 0.05)
                    cal->match[i] = match < CAL_MIN ? CAL_MIN : match > CAL_MAX ? CAL_MAX : match, bands |= 1 << i;
        }
    }
    free(text);
    if (cal->strength < 0 || cal->strength > 100) cal->strength = 50;
    cal->strength = cal->strength / STRENGTH_STEP * STRENGTH_STEP;
    if (bands != (1 << CAL_BANDS) - 1) return memset(cal, 0, sizeof *cal), 0; /* none, or not whole */
    cal->have = cal->saved = 1;
    if (fit) calib_fit(cal);
    return 1;
}

static int calib_read(calib_t *cal, const char *name) {
    char path[PATH_N];
    file_path(name, path, sizeof path);
    return calib_read_at(cal, path, 1);
}

int calib_load_of(const char *name, calib_t *cal) {
    char path[PATH_N];
    prof_path(name, CALIB_FILE, path, sizeof path);
    return calib_read_at(cal, path, 0);
}

int calib_load_old(const char *name, calib_t *cal) {
    char path[PATH_N];
    prof_path(name, CALIB_OLD_FILE, path, sizeof path);
    return access(path, F_OK) ? calib_load_of(name, cal) : calib_read_at(cal, path, 0);
}

/* Before the calibration's first change while the old sliders have no copy yet: the one they had, for that
 * copy (empty: none). 0 when the card won't take it. */
static int calib_keep_old(void) {
    char path[PATH_N], kept[PATH_N];
    size_t len = 0;
    if (!old_owed()) return 1;
    file_path(CALIB_OLD_FILE, kept, sizeof kept), file_path(CALIB_FILE, path, sizeof path);
    if (!access(kept, F_OK)) return 1;
    char *text = file_get(path, &len);
    int ok = (text || access(path, F_OK)) && file_put(kept, text ? text : "", len, 1);
    free(text);
    return ok;
}

int calib_load(calib_t *cal) { return calib_read(cal, CALIB_FILE); }
int calib_load_prev(calib_t *cal) { return calib_read(cal, CALIB_FILE ".1"); }

typedef struct { char version[16]; prof_t profile; session_t session; heard_at_t at; } kept_t;

static void kept_path(char *path, size_t room) { snprintf(path, room, "%s/q2-ear-lab.calibrate", tmp_dir); }

/* what a session kept now says of itself */
static kept_t kept_now(void) {
    kept_t kept;
    memset(&kept, 0, sizeof kept); /* the padding too: it is written and compared whole */
    snprintf(kept.version, sizeof kept.version, "%s", VERSION);
    profile_active(&kept.profile);
    return kept;
}

int session_keep(const session_t *session, const heard_at_t *at) {
    char path[PATH_N];
    kept_t kept = kept_now();
    kept.session = *session, kept.at.volume = at->volume;
    snprintf(kept.at.output, sizeof kept.at.output, "%s", at->output);
    kept_path(path, sizeof path);
    return file_put(path, (const char *)&kept, sizeof kept, 0);
}

int session_kept(session_t *session, heard_at_t *at) {
    char path[PATH_N];
    size_t len = 0;
    kept_t kept, now = kept_now();
    kept_path(path, sizeof path);
    char *data = file_get(path, &len);
    int ok = data && len == sizeof kept;
    if (ok) memcpy(&kept, data, sizeof kept);
    free(data);
    ok = ok && !memcmp(kept.version, now.version, sizeof now.version) && !strcmp(kept.profile.name, now.profile.name) &&
         kept.session.answers > 0 && kept.session.cur >= 0 && kept.session.cur < CAL_CMPS;
    if (ok) *session = kept.session, *at = kept.at;
    return ok;
}

void session_forget(void) {
    char path[PATH_N];
    kept_path(path, sizeof path);
    unlink(path);
}

int profile_unread(void) {
    static const char *const NEED[] = { SLIDERS_FILE, CALIB_FILE };
    int bad = 0;
    for (size_t i = 0; i < sizeof NEED / sizeof *NEED && !bad; ++i) {
        char path[PATH_N], *text = 0;
        struct stat st;
        file_path(NEED[i], path, sizeof path);
        for (int tries = 0; tries < 3 && (!tries || bad); ++tries) /* a card's read can fail once */
            bad = stat(path, &st) ? errno != ENOENT : !(text = file_get(path, 0));
        free(text);
        if (bad) LOG("profile: can't read %s", path);
    }
    return bad;
}

int calib_writable(void) {
    char path[PATH_N];
    file_path(CALIB_FILE ".next.new", path, sizeof path); /* as a save cut short leaves it, should this be */
    FILE *file = fopen(path, "we");
    int ok = file && fputs("1\n", file) >= 0;
    if (file && fclose(file)) ok = 0;
    return !unlink(path) && ok;
}

int calib_save(calib_t *cal, int fresh) {
    char path[PATH_N], old[PATH_N + 4], next[PATH_N + 8], text[1024];
    file_path(CALIB_FILE, path, sizeof path);
    snprintf(old, sizeof old, "%s.1", path);
    snprintf(next, sizeof next, "%s.next", path);
    if (fresh || !cal->date[0]) {
        time_t now = time(0);
        strftime(cal->date, sizeof cal->date, "%Y-%m-%d %H:%M", localtime(&now));
    }
    size_t len = (size_t)snprintf(text, sizeof text, "date=%s\nstrength=%d\n", cal->date, cal->strength);
    for (int i = 0; i < CAL_BANDS; ++i)
        len += (size_t)snprintf(text + len, sizeof text - len, "match%.0f=%g\n", round(CAL_FC[i]), cal->match[i]);
    /* the bands not heard, by their centres: "unheard=12699" */
    for (int i = 0, first = 1; i < CAL_BANDS; ++i)
        if (cal->unheard >> i & 1)
            len += (size_t)snprintf(text + len, sizeof text - len, "%s%.0f", first ? "unheard=" : ",", round(CAL_FC[i])), first = 0;
    if (cal->unheard) len += (size_t)snprintf(text + len, sizeof text - len, "\n");
    if (!calib_keep_old()) return LOG("profile: can't write %s: the old sliders' calibration can't be kept", path), 0;
    /* a fresh one written whole first, and only then the one before moved to .1 (for comparing
     * and Discard): a full card leaves the calibration in use as it was. One not on the card yet
     * is a fresh one too, so the one in use is kept as .1 */
    int ok;
    if (fresh || !cal->saved) {
        ok = file_put(next, text, len, 1);
        int moved = ok && !rename(path, old);
        ok = ok && (moved || errno == ENOENT); /* one that can't be set aside isn't written over */
        if (moved) cal->replaced = 1;
        ok = ok && !rename(next, path);
        if (!ok && moved && !rename(old, path)) cal->replaced = 0; /* the one in use stays in use */
        /* with neither in place, the new one is left for store_recover to put there */
        if (!ok && !access(path, F_OK)) unlink(next);
        if (ok) folder_sync(path);
    } else
        ok = file_put(path, text, len, 1);
    if (!ok) LOG("profile: can't write %s", path);
    cal->have = ok || cal->have;
    if (ok) cal->saved = 1;
    return ok;
}

int calib_reset(void) {
    char path[PATH_N], old[PATH_N + 4], next[PATH_N + 8];
    file_path(CALIB_FILE, path, sizeof path);
    snprintf(old, sizeof old, "%s.1", path);
    snprintf(next, sizeof next, "%s.next", path);
    if (!access(path, F_OK) && !calib_keep_old()) return LOG("profile: calibration not reset: can't write"), -1;
    if (!access(path, F_OK)) unlink(next); /* a save cut short: store_recover would put it in the place left */
    /* kept, though nothing brings it back: Discard only undoes its own session */
    int done = !rename(path, old) ? 1 : errno == ENOENT ? 0 : -1;
    if (done > 0) folder_sync(path);
    LOG("profile: calibration %s", done > 0 ? "reset, kept as calib.txt.1" : done ? "not reset: can't write" : "not reset: none");
    return done;
}

int calib_discard(const calib_t *cal) {
    char path[PATH_N], old[PATH_N + 4], next[PATH_N + 8];
    file_path(CALIB_FILE, path, sizeof path);
    snprintf(old, sizeof old, "%s.1", path);
    snprintf(next, sizeof next, "%s.next", path);
    if (!cal->saved && !cal->replaced) { /* never in calib.txt's place: nothing to bring back */
        unlink(next); /* or store_recover would put it there, when there is no other */
        int gone = !access(path, F_OK) || access(next, F_OK);
        LOG("profile: calibration %s", gone ? "discarded, it was never saved" : "not discarded: can't write");
        return gone;
    }
    int ok = cal->replaced && !access(old, F_OK) ? !rename(old, path) : !unlink(path) || errno == ENOENT;
    if (ok) unlink(next), folder_sync(path); /* .next: left when the save failed halfway */
    LOG("profile: calibration %s", !ok ? "not discarded: can't write" : access(path, F_OK) ? "discarded, none kept" : "discarded, the one before back");
    return ok;
}

/* ---- Recovery after a power cut ------------------------------------------------------------ */

/* The first entry in profiles/ named .renaming or .renaming-<rest>, a folder: its name in out.
 * 0 when there is none. */
static int find_renaming(char *out, size_t room) {
    char dir[PATH_N];
    struct stat st;
    int found = 0;
    snprintf(dir, sizeof dir, "%s/profiles", app_dir);
    DIR *folder = opendir(dir);
    for (struct dirent *de; folder && !found && (de = readdir(folder));) {
        if (strcmp(de->d_name, ".renaming") && strncmp(de->d_name, ".renaming-", 10)) continue;
        if (!fstatat(dirfd(folder), de->d_name, &st, 0) && S_ISDIR(st.st_mode))
            snprintf(out, room, "%s", de->d_name), found = 1;
    }
    if (folder) closedir(folder);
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
    prof_t list[PROFILES_MAX];
    int count = profile_list(list, PROFILES_MAX);
    for (int i = 0; i < count; ++i) {
        char next[PATH_N], path[PATH_N];
        struct stat st;
        calib_t cal;
        prof_path(list[i].name, CALIB_FILE ".next.new", next, sizeof next);
        if (!unlink(next)) LOG("profile: %s: calib.txt.next.new removed, half written", list[i].name);
        prof_path(list[i].name, CALIB_FILE ".next", next, sizeof next);
        prof_path(list[i].name, CALIB_FILE, path, sizeof path);
        if (stat(next, &st) || !S_ISREG(st.st_mode)) continue;
        if (!access(path, F_OK)) {
            unlink(next);
            LOG("profile: %s: calib.txt.next removed, calib.txt is in place", list[i].name);
        } else if (!calib_read_at(&cal, next, 0)) {
            unlink(next);
            LOG("profile: %s: calib.txt.next removed, not whole", list[i].name);
        } else if (!rename(next, path)) {
            LOG("profile: %s: calib.txt.next put back as calib.txt", list[i].name);
        } else
            LOG("profile: %s: calib.txt.next not put back", list[i].name);
    }
}

/* Run at the server's start: finishes or undoes what a power cut left between two renames. Logs
 * each thing done. Makes nothing on a card with no profiles folder. */
void store_recover(void) {
    char dir[PATH_N];
    struct stat st;
    snprintf(dir, sizeof dir, "%s/profiles", app_dir);
    if (stat(dir, &st) || !S_ISDIR(st.st_mode)) return;
    deleted_clear();
    recover_folders();
    recover_calibs();
}

/* ---- The preset: the calibration at its strength, then Tuning's sliders ------------------------ */

void profile_bands(const calib_t *cal, const double values[SLIDERS], preset_t *preset, int keep) {
    if (cal && cal->have) calib_bands(cal, cal->strength, preset, keep);
    tuning_bands(values, preset, keep);
}

double profile_chain(const calib_t *cal, const double values[SLIDERS], int rate, int song, chain_t *out) {
    preset_t preset = { 0 };
    profile_bands(cal, values, &preset, 1);
    double pre = preset_auto_preamp(&preset, song);
    chain_make_for(&preset, rate, song, pre, out);
    return pre + loud_change(&preset, song);
}

int volume_too_high(int start, int now, int applied) { return !applied && start >= 0 && now > start; }

int profile_text(const calib_t *cal, const double values[SLIDERS], char *out, size_t room) {
    preset_t preset = { 0 };
    profile_bands(cal, values, &preset, 0);
    return preset_text(&preset, out, room) > 0;
}

const char *export_name(void) {
    static char name[PROFILE_NAME + 32];
    prof_t profile;
    profile_active(&profile);
    snprintf(name, sizeof name, "Ear Lab - %s.txt", profile.name);
    return name;
}

int profile_export(const calib_t *cal, const double values[SLIDERS]) {
    char dir[PATH_N + 4], path[PATH_N + 72], text[4096];
    snprintf(dir, sizeof dir, "%s/EQ", card_dir); /* /mnt/mmc/EQ, where Pod's EQ page imports from */
    mkdir(dir, 0755);
    snprintf(path, sizeof path, "%s/%s", dir, export_name());
    int ok = profile_text(cal, values, text, sizeof text) && file_put(path, text, strlen(text), 1);
    LOG("profile: %s %s", ok ? "exported" : "can't export", path);
    return ok;
}
