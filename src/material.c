/* What a run plays (eqtrainer.h, material.c): the choice on the card, and pink noise. */
#include "eqtrainer.h"
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MATERIAL_FILE "material.txt"

static const char *const KEY[] = { "card", "folder", "last", "noise" };

void material_get(material_t *m) {
    char path[PATH_N], real[PATH_MAX];
    memset(m, 0, sizeof *m);
    snprintf(path, sizeof path, "%s/" MATERIAL_FILE, app_dir);
    char *s = file_get(path, 0);
    if (!s) return;
    s[strcspn(s, "\n")] = 0;
    for (int k = 0; k < 4; ++k) {
        size_t n = strlen(KEY[k]);
        if (strncmp(s, KEY[k], n) || (s[n] && s[n] != ' ')) continue;
        if (k == MAT_FOLDER && !(s[n] == ' ' && on_card(s + n + 1, real) && strlen(real) < sizeof m->dir)) break;
        m->kind = k;
        if (k == MAT_FOLDER) memcpy(m->dir, real, strlen(real) + 1); /* its length checked above */
        break;
    }
    free(s);
}

int material_set(const material_t *m) {
    char path[PATH_N], text[PATH_N + 16];
    snprintf(path, sizeof path, "%s/" MATERIAL_FILE, app_dir);
    int n = m->kind == MAT_FOLDER ? snprintf(text, sizeof text, "folder %s\n", m->dir)
                                  : snprintf(text, sizeof text, "%s\n", KEY[m->kind]);
    int ok = n > 0 && n < (int)sizeof text && file_put(path, text, (size_t)n, 1);
    LOG("material: %s%s", ok ? "" : "not saved: ", text);
    return ok;
}

const char *material_name(const material_t *m, char *out, size_t n) {
    char root[PATH_N];
    switch (m->kind) {
    case MAT_FOLDER:
        card_root(root, sizeof root);
        if (!strncmp(m->dir, root, strlen(root)) && m->dir[strlen(root)] == '/')
            snprintf(out, n, "Library: %s", m->dir + strlen(root) + 1);
        else
            snprintf(out, n, "Library: %s", m->dir);
        break;
    case MAT_LAST: snprintf(out, n, "Last song played"); break;
    case MAT_NOISE: snprintf(out, n, "Pink noise"); break;
    default: snprintf(out, n, "Library: the whole card");
    }
    return out;
}

/* the filter run over frames, from seed: its energy when lr is 0, else written at gain g */
static double pink_pass(short *lr, int frames, unsigned seed, double g) {
    double b[2][7] = { { 0 } }, e = 0;
    for (int i = 0; i < frames; ++i)
        for (int ch = 0; ch < 2; ++ch) {
            double w = (double)rand_next(&seed) / 4294967296.0 * 2 - 1, *k = b[ch];
            k[0] = 0.99886 * k[0] + w * 0.0555179, k[1] = 0.99332 * k[1] + w * 0.0750759;
            k[2] = 0.96900 * k[2] + w * 0.1538520, k[3] = 0.86650 * k[3] + w * 0.3104856;
            k[4] = 0.55000 * k[4] + w * 0.5329522, k[5] = -0.7616 * k[5] - w * 0.0168980;
            double v = k[0] + k[1] + k[2] + k[3] + k[4] + k[5] + k[6] + w * 0.5362;
            k[6] = w * 0.115926;
            if (!lr) {
                e += v * v;
                continue;
            }
            v *= g;
            lr[2 * i + ch] = (short)(v > 32767 ? 32767 : v < -32768 ? -32768 : lrint(v));
        }
    return e;
}

void pink_noise(short *lr, int frames, double rms_db, unsigned seed) {
    /* twice over from the same seed, the first time only to scale it: no float copy of 20 s */
    double e = pink_pass(0, frames, seed, 0);
    pink_pass(lr, frames, seed, pow(10, rms_db / 20) / sqrt(e / (2.0 * frames) + 1e-30) * 32767);
}
