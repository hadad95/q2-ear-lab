/* A run's material (source.h). */
#include "source.h"
#include "ab.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

void source_init(source_t *s) {
    memset(s, 0, sizeof *s);
    material_get(&s->mat);
    if (s->mat.kind == MAT_LAST) {
        char title[256];
        if (!playing_song(s->last, sizeof s->last, title, sizeof title)) *s->last = 0;
        LOG("source: the last song played: %s", *s->last ? s->last : "none");
    }
    s->seed = (unsigned)time(0) ^ (unsigned)getpid() << 16;
}

void source_free(source_t *s) { excerpt_free(&s->ex); }

/* the next song to try, 0 when there's none */
static const char *next_song(source_t *s, void (*note)(const char *), char *why, size_t n) {
    char root[PATH_N];
    if (s->mat.kind == MAT_LAST) {
        if (!*s->last) snprintf(why, n, "No song on the card was playing or paused");
        return *s->last ? s->last : 0;
    }
    if (s->next >= s->npaths) {
        note("Finding music on the card\xe2\x80\xa6");
        if (s->mat.kind == MAT_FOLDER) snprintf(root, sizeof root, "%s", s->mat.dir);
        else card_root(root, sizeof root);
        s->npaths = songs_pick(root, s->paths, SOURCE_SONGS, &s->seed), s->next = 0;
        if (!s->npaths) {
            snprintf(why, n, s->mat.kind == MAT_FOLDER ? "No songs in that folder" : "No songs on the card");
            return 0;
        }
    }
    return s->paths[s->next++];
}

int source_next(source_t *s, volatile sig_atomic_t *stop, void (*note)(const char *), char *why, size_t n) {
    char line[300], skip[96];
    excerpt_free(&s->ex);
    *why = 0;
    for (int tries = 0; tries < 2 * SOURCE_SONGS && !*stop; ++tries) {
        long long t0 = mono_ms();
        if (s->mat.kind == MAT_NOISE) {
            int frames = (int)(EXCERPT_S * AB_RATE);
            note("Making pink noise\xe2\x80\xa6");
            memset(&s->ex, 0, sizeof s->ex);
            if (!(s->ex.lr = malloc(sizeof(short) * 2 * (size_t)frames))) return snprintf(why, n, "Out of memory"), 0;
            pink_noise(s->ex.lr, frames, NOISE_DB, rand_next(&s->seed));
            s->ex.frames = frames;
            snprintf(s->ex.path, sizeof s->ex.path, "pink noise");
            snprintf(s->name, sizeof s->name, "Pink noise");
        } else {
            const char *path = next_song(s, note, why, n);
            if (!path) return 0;
            song_name(path, s->name, sizeof s->name);
            snprintf(line, sizeof line, "Loading %s\xe2\x80\xa6", s->name);
            note(line);
            if (!excerpt_load(path, &s->seed, &s->ex, stop, skip, sizeof skip)) {
                LOG("source: skipped %s: %s", path, skip);
                if (s->mat.kind == MAT_LAST) return snprintf(why, n, "The last song can't be played: %s", skip), 0;
                continue;
            }
        }
        long long t1 = mono_ms();
        s->loop = ab_loop(s->ex.lr, s->ex.frames, AB_LOOP_FADE);
        s->flat = loudness(s->ex.lr, s->loop, AB_RATE, 0);
        long long t2 = mono_ms();
        bands_measure(s->ex.lr, s->loop, AB_RATE, s->thirds);
        LOG("source: %s from %.1f s of %.0f s: made in %lld ms, %.1f LUFS, peak %.1f dBFS (%lld ms), "
            "third octaves measured in %lld ms",
            s->ex.path, s->ex.start_s, s->ex.song_s, t1 - t0, s->flat.lufs, 20 * log10(s->flat.peak + 1e-12), t2 - t1,
            mono_ms() - t2);
        if (s->flat.lufs < QUIET_LUFS) {
            LOG("source: skipped %s: too quiet there (%.1f LUFS)", s->ex.path, s->flat.lufs);
            excerpt_free(&s->ex);
            continue;
        }
        return 1;
    }
    if (!*why) snprintf(why, n, *stop ? "" : "None of the songs tried could be played");
    return 0;
}
