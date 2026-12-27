/* Attune's eight sliders, which the ones in dsp.c replaced: a profile's old sound kept as a file for Pod's
 * EQ page (profile.h, old_sliders_save). Nothing else knows them, so this file can go in a later version. */
#include "earlab.h"
#include "profile.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define OLD 8
#define OLD_FILE "tuning.txt" /* in a profile's folder, "key=dB" a line; only read */

static const struct {
    const char *key;
    double min, max;
    int type;
    double fc, q;
} SL[OLD] = {
    { "tilt", -3, 3, F_HSC, 1000, 0.5 }, /* and a low shelf the other way */
    { "rumble", -6, 6, F_LSC, 60, 0.7 },
    { "body", -6, 6, F_PK, 120, 1.0 },
    { "warmth", -4, 4, F_PK, 300, 1.0 },
    { "presence", -4, 4, F_PK, 2000, 1.0 },
    { "edge", -4, 4, F_PK, 4000, 1.4 },
    { "sibilance", -9, 0, F_PK, 7000, 3.0 },
    { "air", -4, 4, F_HSC, 10000, 0.7 },
};

/* the sliders' bands after preset's, from the file's text, read as Attune read it; how many are set */
static int old_bands(char *text, preset_t *preset) {
    double values[OLD] = { 0 };
    int set = 0;
    for (char *save = 0, *line = strtok_r(text, "\n", &save); line; line = strtok_r(0, "\n", &save)) {
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        for (int i = 0; i < OLD; ++i)
            if (!strcmp(line, SL[i].key)) values[i] = fmin(fmax(round(strtod(eq + 1, 0) * 2) / 2, SL[i].min), SL[i].max);
    }
    for (int i = 0; i < OLD; ++i) {
        if (!values[i] || preset->n + 2 > BANDS_MAX) continue;
        if (!i) preset->b[preset->n++] = (band_t){ F_LSC, SL[i].fc, -values[i], SL[i].q };
        preset->b[preset->n++] = (band_t){ SL[i].type, SL[i].fc, values[i], SL[i].q };
        ++set;
    }
    return set;
}

/* one profile's: its backup, then its sliders.txt, whose being there says this is done, unless Sliders
 * saved it while the backup was still owed (SLIDERS_OWED): its values are then kept */
static int save_one(const char *name) {
    char path[PATH_N + 80], text[4096], used[1024] = "";
    snprintf(path, sizeof path, "%s/profiles/%s/" SLIDERS_FILE, app_dir, name);
    if (!access(path, F_OK)) {
        char *state = file_get(path, 0);
        int owed = state && !strncmp(state, SLIDERS_OWED "\n", sizeof SLIDERS_OWED);
        if (owed) snprintf(used, sizeof used, "%s", state + sizeof SLIDERS_OWED);
        free(state);
        if (!owed) return 1;
    }
    snprintf(path, sizeof path, "%s/profiles/%s/" OLD_FILE, app_dir, name);
    if (access(path, F_OK)) return 1; /* never had any */
    char *old = file_get(path, 0);
    if (!old) return LOG("old sliders: can't read %s: left", path), 1; /* tried again at the next start */
    LOG("old sliders: %s had %.200s", name, old);
    preset_t preset = { 0 };
    calib_t cal;
    if (calib_load_old(name, &cal)) calib_fit(&cal), calib_bands(&cal, cal.strength, &preset, 0);
    int set = old_bands(old, &preset), ok = 1;
    free(old);
    if (set) {
        snprintf(path, sizeof path, "%s/EQ", card_dir);
        mkdir(path, 0755);
        snprintf(path, sizeof path, "%s/EQ/Ear Lab old - %s.txt", card_dir, name);
        ok = preset_text(&preset, text, sizeof text) && file_put(path, text, strlen(text), 1);
        LOG("old sliders: %s's sound %s %s", name, ok ? "kept in" : "not kept: can't write", path);
    }
    snprintf(path, sizeof path, "%s/profiles/%s/" SLIDERS_FILE, app_dir, name);
    snprintf(text, sizeof text, "%s", *used ? used : set ? SLIDERS_NEW "\n" : "\n");
    if (ok && !file_put(path, text, strlen(text), 1)) ok = 0, LOG("old sliders: can't write %s", path);
    snprintf(path, sizeof path, "%s/profiles/%s/" CALIB_OLD_FILE, app_dir, name);
    if (ok) unlink(path);
    return ok;
}

int old_sliders_save(void) {
    prof_t list[PROFILES_MAX];
    int count = profile_list(list, PROFILES_MAX), ok = 1;
    for (int i = 0; i < count; ++i) ok &= save_one(list[i].name);
    return ok;
}
