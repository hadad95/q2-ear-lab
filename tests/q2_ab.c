/* make check-q2: the excerpt and the A/B output as built for the Q2, run under qemu-mipsel against
 * Q2 Pod 2.0.0's own FFmpeg and alsa-lib, playing into ALSA's file output. A song's excerpt is
 * decoded and looped, then played twice through a +12 dB peak at 1 kHz, matched in loudness: once
 * on A, once on B. What comes out must be as loud either way (BS.1770, to 0.2 dB), never silent for
 * a block until it stops, never clipped, and the heap must stay under 8 MB while it plays.
 * Then the run's source: from a folder of songs (every one but SONG too short to give an excerpt,
 * so skipped), and pink noise, whose every octave must be revealed.
 *   q2_ab OUT.raw SONG */
#include "earlab.h"
#include "excerpt.h"
#include "loud.h"
#include "output.h"
#include "sound.h"
#include "source.h"
#include "history.h"
#include "results.h"
#include <limits.h>
#include <malloc.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

extern char device[64];
extern int taken, gain_level;

#define OUT_MAX (AB_RATE * 30)
static short pcm[2 * OUT_MAX];

/* the side played into out: its loudness past the first second (the fade in, the switch), its
 * frames, its silent blocks, and the heap meanwhile */
static int play(const char *out, const excerpt_t *e, int loop, const ab_cfg_t *c, int b, double *lufs, double *heap_mb) {
    unlink(out);
    snprintf(device, sizeof device, "file:FILE=%s,FORMAT=raw", out); /* as Q2 Pod's answer */
    if (!play_start(e->lr, loop, c)) return printf("FAIL didn't start: %s\n", play_error()), -1;
    play_side(b);
    usleep(450000); /* the file output runs faster than real time: past the loop's end */
    struct mallinfo mi = mallinfo();
    *heap_mb = ((double)mi.uordblks + mi.hblkhd) / (1 << 20);
    play_stop();
    FILE *f = fopen(out, "rb");
    size_t n = f ? fread(pcm, 4, OUT_MAX, f) : 0;
    if (f) fclose(f);
    /* the stop fades out and then writes silence while it waits, which the file output runs
     * through faster than real time: up to the last block with sound */
    size_t end = n;
    for (int quiet = 1; quiet && end >= 1024; end -= quiet ? 1024 : 0) {
        quiet = 1;
        for (size_t i = end - 1024; i < end && quiet; ++i) quiet = !pcm[2 * i];
    }
    n = end > 2048 ? end - 2048 : 0; /* less the fade out */
    int silent = 0;
    for (size_t at = AB_RATE; at + 1024 <= n; at += 1024) {
        double s = 0;
        for (size_t i = at; i < at + 1024; ++i) s += (double)pcm[2 * i] * pcm[2 * i];
        silent += s < 1;
    }
    *lufs = n > 3 * AB_RATE ? loudness(pcm + 2 * AB_RATE, (int)n - 2 * AB_RATE, AB_RATE, 0).lufs : LOUD_SILENT;
    printf("     %s: %zu frames, %.2f LUFS, %d silent blocks, %u clipped, heap %.1f MB\n", b ? "B" : "A", n, *lufs, silent,
           out_clips(), *heap_mb);
    return n > 3 * AB_RATE && !silent && !out_clips() ? 0 : -1;
}

static void note_none(const char *s) { (void)s; }

int main(int argc, char **argv) {
    if (argc != 3) return fprintf(stderr, "usage: q2_ab OUT.raw SONG\n"), 2;
    paths_init("build"); /* the log: build/ear-lab.log */
    taken = 1, gain_level = -1;
    excerpt_t e;
    char why[96];
    unsigned seed = 1;
    volatile sig_atomic_t stop = 0;
    if (!excerpt_load(argv[2], 0, 0, &seed, &e, &stop, why, sizeof why)) return printf("FAIL %s: %s\n", argv[2], why), 1;
    int ok = e.frames == (int)(EXCERPT_S * AB_RATE) && e.start_s >= e.song_s * 0.25 &&
             e.start_s + EXCERPT_S <= e.song_s * 0.75;
    printf("%s excerpt: %d frames from %.1f s of %.1f s\n", ok ? "ok  " : "FAIL", e.frames, e.start_s, e.song_s);
    int loop = ab_loop(e.lr, e.frames, AB_LOOP_FADE);
    preset_t p = { 1, { { F_PK, 1000, 12, 1.41 } } };
    ab_match_t m;
    ab_cfg_t c = ab_config(e.lr, loop, &p, 0, 0, &m);
    double la, lb, ha, hb;
    int bad = play(argv[1], &e, loop, &c, 0, &la, &ha) | play(argv[1], &e, loop, &c, 1, &lb, &hb);
    int matched = fabs(la - lb) < 0.2;
    ok &= !bad && matched && ha < 8 && hb < 8;
    printf("%s A/B: +12 dB at 1 kHz, gains A %.2f dB, B %.2f dB: out A %.2f LUFS, B %.2f LUFS\n", ok ? "ok  " : "FAIL",
           m.a_db, m.b_db, la, lb);
    excerpt_free(&e);

    /* a CUE track, 8 to 58 s of the file: the excerpt from its own middle half; one too short: none */
    int cue = 1;
    for (int k = 0; k < 6; ++k) {
        cue &= excerpt_load(argv[2], 8, 58, &seed, &e, &stop, why, sizeof why) && e.song_s == 50 && e.start_s >= 20.5 &&
               e.start_s + EXCERPT_S <= 45.5 && e.frames == (int)(EXCERPT_S * AB_RATE);
        excerpt_free(&e);
    }
    cue &= excerpt_load(argv[2], 25, 0, &seed, &e, &stop, why, sizeof why) && fabs(e.song_s - 35) < 0.1 && e.start_s > 25;
    excerpt_free(&e);
    /* a file whose length is missing or wrong, not reaching the track: the track's own */
    cue &= excerpt_load(argv[2], 70, 130, &seed, &e, &stop, why, sizeof why) < 1 && !strstr(why, "too short");
    cue &= excerpt_load(argv[2], 70, 0, &seed, &e, &stop, why, sizeof why) < 1 && !strstr(why, "too short");
    cue &= !excerpt_load(argv[2], 10, 30, &seed, &e, &stop, why, sizeof why) && strstr(why, "too short");
    printf("%s excerpt of a CUE track\n", cue ? "ok  " : "FAIL");
    ok &= cue;

    /* the source, from the folder SONG is in, as a folder and as the whole card */
    char real[PATH_MAX];
    material_t mat = { MAT_FOLDER, "" };
    if (!realpath(argv[2], real)) return printf("FAIL no %s\n", argv[2]), 1;
    *strrchr(real, '/') = 0;
    snprintf(mat.dir, sizeof mat.dir, "%s", real);
    snprintf(card_dir, sizeof card_dir, "%s", real);
    static const char *const APP[] = { "/.q2", "/.q2/apps", "/.q2/apps/ear-lab" }; /* where Q2 Pod 2.0.6 moves it */
    for (int i = 0; i < 3; ++i) snprintf(app_dir, sizeof app_dir, "%s%s", real, APP[i]), mkdir(app_dir, 0755);
    static source_t s;
    int got;
    for (int whole = 0; whole < 2; ++whole) {
        mat.kind = whole ? MAT_CARD : MAT_FOLDER;
        material_set(&mat);
        source_free(&s), source_init(&s);
        long long t0 = mono_ms();
        /* one song of the nine is long enough, and 1 time in 81 it is in neither pick of eight */
        for (int tries = got = 0; tries < 3 && !got; ++tries) got = source_next(&s, &stop, note_none, why, sizeof why);
        int good = got && s.mat.kind == mat.kind &&
                   strstr(s.ex.path, argv[2] + (strrchr(argv[2], '/') ? strrchr(argv[2], '/') - argv[2] + 1 : 0));
        printf("%s source, %s: %s (%lld ms under qemu)\n", good ? "ok  " : "FAIL", whole ? "the whole card" : "a folder",
               got ? s.ex.path : why, mono_ms() - t0);
        ok &= good;
    }
    mat.kind = MAT_NOISE;
    material_set(&mat);
    source_free(&s), source_init(&s);
    got = source_next(&s, &stop, note_none, why, sizeof why);
    int all = got;
    for (int k = 0; got && k < THIRDS; ++k) all &= band_revealed(s.thirds, third_fc(k), third_fc(k));
    struct mallinfo mi = mallinfo();
    double heap = ((double)mi.uordblks + mi.hblkhd) / (1 << 20);
    printf("%s source, pink noise: %.1f LUFS, every third octave revealed: %s, heap %.1f MB\n", all && heap < 8 ? "ok  " : "FAIL",
           s.flat.lufs, all ? "yes" : "no", heap);
    ok &= all && heap < 8;
    source_free(&s);

    /* results: half a megabyte of history, read back (the page does it after each run) */
    char hist[PATH_MAX];
    snprintf(hist, sizeof hist, "%s/" HISTORY_FILE, app_dir);
    unlink(hist);
    unsigned rs = 7;
    for (int run = 0; run < 160; ++run) {
        const drill_t *m = &MODES[run % MODE_COUNT];
        stair_t st;
        stair_init(&st, &m->rules);
        for (int t = 0; !st.done; ++t) {
            int right = rand_next(&rs) % 100 < 75;
            trial_rec_t r = { 1700000000 + run * 3600, 1700000000 + run * 3600 + t * 20, m->csv_mode, m->csv_level, "1000",
                              st.level, m->q, "1000", right, "/mnt/mmc/Music/Some Artist/Some Album/03 Some Song.flac" };
            stair_answer(&st, right);
            history_add(&r);
        }
    }
    struct stat hs;
    stat(hist, &hs);
    static results_t res;
    long long t1 = mono_ms();
    int got_r = results_read(&res);
    long long ms = mono_ms() - t1;
    printf("%s results: %lld KB of history, %d levels read in %lld ms under qemu\n", got_r && res.n > 5 ? "ok  " : "FAIL",
           (long long)hs.st_size / 1024, res.n, ms);
    ok &= got_r && res.n > 5;
    unlink(hist);
    return !ok;
}
