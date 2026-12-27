/* Attune's data brought into Ear Lab, which took its place (profile.h, attune_import). Copied, never
 * moved: Attune's folder stays as it is. The profiles are gathered in app_dir/.attune-import and that
 * folder renamed to profiles last, so a power cut at any point leaves either no profiles, and the import
 * to do again, or all of them. */
#include "earlab.h"
#include "profile.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define GATHER "/.attune-import"
#define DIR_N (PATH_N + 320) /* a folder's path and a name of the card's in it */

static int is_dir(const char *path) {
    struct stat st;
    return !stat(path, &st) && S_ISDIR(st.st_mode);
}

/* The gathering folder removed, an earlier try's too: ours alone, folders of files. */
static void gather_clear(const char *dir, int depth) {
    char path[DIR_N];
    DIR *folder = opendir(dir);
    for (struct dirent *de; folder && (de = readdir(folder));) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        snprintf(path, sizeof path, "%.500s/%s", dir, de->d_name);
        if (is_dir(path) && depth < 2) gather_clear(path, depth + 1);
        else unlink(path);
    }
    if (folder) closedir(folder);
    rmdir(dir);
}

static int unread; /* files this import left out */

static void left_path(char *path) { snprintf(path, PATH_N, "%s/q2-ear-lab.attune-left", tmp_dir); }

int attune_left(void) {
    char path[PATH_N];
    left_path(path);
    char *text = file_get(path, 0);
    int left = text ? atoi(text) : 0;
    free(text);
    return left;
}

/* from/file to to/file, when there is one: 0 only when it can't be written. One that can't be read is
 * left out: it would never come, however often it was tried. */
static int copy(const char *from, const char *to, const char *file, int *copied) {
    char path[DIR_N];
    size_t len;
    snprintf(path, sizeof path, "%.500s/%s", from, file);
    if (access(path, F_OK)) return 1;
    char *data = 0;
    for (int tries = 0; tries < 3 && !data; ++tries) data = file_get(path, &len);
    if (!data) return LOG("import: can't read %s: left out", path), ++unread, 1;
    snprintf(path, sizeof path, "%.500s/%s", to, file);
    int ok = file_put(path, data, len, 0); /* on the card by the syncfs before the last rename */
    free(data);
    if (!ok) LOG("import: can't write %s", path);
    else if (copied) ++*copied;
    return ok;
}

/* a profile's files; a save of Attune's cut short (.next) too, for store_recover to finish */
static int copy_profile(const char *from, const char *to, int *copied) {
    static const char *const FILES[] = { TUNING_FILE, CALIB_FILE, CALIB_FILE ".1", CALIB_FILE ".next" };
    if (mkdir(to, 0755) && errno != EEXIST) return LOG("import: can't make %s", to), 0;
    for (size_t i = 0; i < sizeof FILES / sizeof *FILES; ++i)
        if (!copy(from, to, FILES[i], copied)) return 0;
    return 1;
}

static int card_sync(void) {
    int fd = open(app_dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC), ok = fd >= 0 && !syncfs(fd);
    if (fd >= 0) close(fd);
    return ok;
}

/* What has been brought, a line for each profile as it was then: a hash of its name, sliders and calibration, in
 * app_dir. What Attune changes later has another. */
#define MARKS_FILE "/attune.txt"
#define MARK_N 20

/* The line of the profile name in from: 0 when it has neither file or one can't be read. */
static int mark_of(const char *from, const char *name, char *mark) {
    static const char *const FILES[] = { TUNING_FILE, CALIB_FILE };
    unsigned long long hash = 14695981039346656037ull; /* FNV-1a */
    int have = 0;
    for (const char *c = name; *c; ++c) hash = (hash ^ (unsigned char)*c) * 1099511628211ull;
    for (size_t i = 0; i < sizeof FILES / sizeof *FILES; ++i) {
        char path[DIR_N];
        size_t len = 0;
        snprintf(path, sizeof path, "%.500s/%s", from, FILES[i]);
        char *data = 0;
        if (!access(path, F_OK)) {
            if (!(data = file_get(path, &len))) return 0;
            have = 1;
        }
        hash = (hash ^ 0xff) * 1099511628211ull; /* where the next starts: no text has this byte */
        for (size_t k = 0; k < len; ++k) hash = (hash ^ (unsigned char)data[k]) * 1099511628211ull;
        free(data);
    }
    snprintf(mark, MARK_N, "%016llx\n", hash);
    return have;
}

/* mark after the others in *marks, malloc'd: 0 without memory */
static int mark_add(char **marks, const char *mark) {
    size_t len = *marks ? strlen(*marks) : 0;
    char *more = realloc(*marks, len + MARK_N);
    if (!more) return 0;
    snprintf(more + len, MARK_N, "%s", mark), *marks = more;
    return 1;
}

static int marks_save(const char *marks) {
    char path[DIR_N];
    snprintf(path, sizeof path, "%.500s" MARKS_FILE, app_dir);
    return file_put(path, marks ? marks : "", marks ? strlen(marks) : 0, 1);
}

/* The profiles in Attune's folder from into gather: how many, -1 when the card can't take them, -2 when
 * they can't be read. */
static int gather_profiles(const char *from, const char *gather, char **marks) {
    char profiles[PATH_N], src[DIR_N], dst[DIR_N], mark[MARK_N];
    int count = 0, ok = 1, files = 0;
    if (mkdir(gather, 0755) && errno != EEXIST) return -1;
    snprintf(profiles, sizeof profiles, "%.480s/profiles", from);
    DIR *folder = opendir(profiles);
    if (!folder && errno != ENOENT) return LOG("import: can't read %s", profiles), -2;
    for (struct dirent *de; folder && ok; ) {
        errno = 0;
        if (!(de = readdir(folder))) {
            if (errno) return LOG("import: can't read %s", profiles), closedir(folder), -2;
            break;
        }
        /* hidden: only a rename of Attune's cut short, for store_recover to finish */
        if (de->d_name[0] == '.' && strncmp(de->d_name, ".renaming", 9)) continue;
        snprintf(src, sizeof src, "%s/%s", profiles, de->d_name);
        if (!is_dir(src)) continue;
        snprintf(dst, sizeof dst, "%.500s/%s", gather, de->d_name);
        ok = copy_profile(src, dst, 0) && (!mark_of(src, de->d_name, mark) || mark_add(marks, mark)), ++count;
    }
    if (folder) closedir(folder);
    if (ok && !count) { /* an Attune from before profiles: its files in its own folder */
        snprintf(dst, sizeof dst, "%.500s/Default", gather);
        ok = copy_profile(from, dst, &files) && (!mark_of(from, "Default", mark) || mark_add(marks, mark)), count = files > 0;
    }
    return ok ? count : -1;
}

static const char *const AT[] = { ".q2/apps/attune", ".attune" }; /* since Q2 Pod 2.0.6, and before */

int attune_import(void) {
    char profiles[PATH_N], gather[PATH_N], from[PATH_N];
    snprintf(profiles, sizeof profiles, "%s/profiles", app_dir);
    if (!access(profiles, F_OK)) return 1;
    snprintf(gather, sizeof gather, "%s" GATHER, app_dir);
    for (size_t i = 0; i < sizeof AT / sizeof *AT; ++i) {
        snprintf(from, sizeof from, "%s/%s", card_dir, AT[i]);
        if (!is_dir(from)) continue;
        gather_clear(gather, 0), unread = 0;
        char *marks = 0;
        int count = card_full() ? -1 : gather_profiles(from, gather, &marks);
        if (!count) continue; /* never used: nothing in it, and no marks */
        /* not its applied.txt: what Pod plays can differ from the sliders saved, so the first Apply keeps a copy */
        int ok = count > 0 && copy(from, app_dir, ACTIVE_FILE, 0) && copy(from, app_dir, PREVIEW_FILE, 0) &&
                 marks_save(marks) && card_sync() && !rename(gather, profiles);
        free(marks);
        if (!ok) {
            LOG("import: Attune's profiles not brought: %s", count == -2 ? "can't read them" : write_error());
            gather_clear(gather, 0);
            return count == -2 ? -1 : 0;
        }
        card_sync();
        LOG("import: %d profile%s brought from %s", count, count == 1 ? "" : "s", from);
        if (unread) {
            char left[16];
            snprintf(left, sizeof left, "%d\n", unread), left_path(from), file_put(from, left, strlen(left), 0);
        }
        store_recover();
        return 1;
    }
    gather_clear(gather, 0);
    return 1;
}

/* The profile in from, when it isn't one of *marks: 1, and with bring copied first as one of its own, never over
 * another, then noted. 0 when it is one, -1 when it can't be copied. */
static int bring_one(const char *from, const char *name, char **marks, int bring) {
    char gather[PATH_N], src[DIR_N], dst[DIR_N], mark[MARK_N], made[PROFILE_NAME + 8];
    if (!mark_of(from, name, mark) || (*marks && strstr(*marks, mark))) return 0;
    if (!bring) return 1;
    prof_t list[PROFILES_MAX];
    if (profile_list(list, PROFILES_MAX) >= PROFILES_MAX) return -1;
    snprintf(made, sizeof made, "%.40s", name), profile_unique(made, sizeof made);
    snprintf(gather, sizeof gather, "%s" GATHER, app_dir);
    gather_clear(gather, 0);
    snprintf(src, sizeof src, "%.500s/%s", gather, made);
    snprintf(dst, sizeof dst, "%.500s/profiles/%s", app_dir, made);
    int ok = !card_full() && !mkdir(gather, 0755) && copy_profile(from, src, 0) && card_sync() && !rename(src, dst);
    gather_clear(gather, 0);
    if (!ok) return LOG("import: Attune's %s not brought: %s", name, write_error()), -1;
    LOG("import: Attune's %s brought as %s", name, made);
    /* a power cut before this is on the card: it is offered again, and comes twice */
    return mark_add(marks, mark) && marks_save(*marks) && card_sync() ? 1 : -1;
}

/* Each of Attune's profiles that is new or changed since it was brought: how many, up to one that can't be
 * brought (*refused). */
static int bring_all(int bring, int *refused) {
    char path[DIR_N], profiles[PATH_N], from[PATH_N];
    int count = 0, found = 0;
    *refused = 0;
    snprintf(path, sizeof path, "%.500s" MARKS_FILE, app_dir);
    char *marks = file_get(path, 0);
    if (!marks && !access(path, F_OK)) return 0; /* can't tell what is new */
    for (size_t i = 0; i < sizeof AT / sizeof *AT && !found; ++i) {
        snprintf(from, sizeof from, "%s/%s", card_dir, AT[i]);
        snprintf(profiles, sizeof profiles, "%.480s/profiles", from);
        DIR *folder = opendir(profiles);
        for (struct dirent *de; folder && !*refused && (de = readdir(folder));) {
            snprintf(path, sizeof path, "%.500s/%s", profiles, de->d_name);
            if (de->d_name[0] == '.' || !is_dir(path)) continue;
            int done = bring_one(path, de->d_name, &marks, bring);
            found = 1, count += done > 0, *refused = done < 0;
        }
        if (folder) closedir(folder);
        else if (errno == ENOENT) { /* from before profiles */
            int done = bring_one(from, "Default", &marks, bring);
            char mark[MARK_N];
            found = mark_of(from, "Default", mark), count += done > 0, *refused = done < 0;
        }
    }
    free(marks);
    return count;
}

int attune_changed(void) {
    int refused;
    return bring_all(0, &refused);
}

int attune_bring(int *refused) { return bring_all(1, refused); }
