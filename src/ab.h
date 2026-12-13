/* A against B (PLAN.md, Playback and A/B): the excerpt played in a loop, both versions computed for
 * every block (A flat, B through the trial's filter), the output on one of them and faded over a
 * block when it switches; their gains matched in loudness. Pure: the output thread (sound.c) and
 * the checks drive it alike. */
#ifndef AB_H
#define AB_H
#include "dsp.h"

#define AB_RATE 48000
#define AB_LOOP_FADE (AB_RATE / 20) /* 50 ms: the loop point's crossfade */
#define AB_HEADROOM_DB (-1.0)       /* the louder side's peak at most this, dBFS */

/* The excerpt's loop point crossfaded in place: its last fade frames are mixed into its first,
 * equal power (the music either side is unrelated), so playing frames [0, loop) round and round
 * runs on without a join. The loop's length: frames - fade, or frames when it is too short. */
int ab_loop(short *lr, int frames, int fade);

/* What plays: B's chain (its bands and its gain) and A's gain. */
typedef struct {
    chain_t b;
    float ga;
} ab_cfg_t;

/* The two gains that match B to A: the louder turned down, never the quieter up, then both
 * lowered alike if either side's peak would pass AB_HEADROOM_DB, and by head_db (<= 0) at least:
 * a run passes the turn-down it has reached, so A's level never rises from one trial to the next.
 * From the loudness and peaks BS.1770 gives each side at unity gain. */
typedef struct {
    double a_db, b_db;      /* the gains */
    double head_db;         /* the turn-down both have in them: the next trial's head_db */
    double a_lufs, b_lufs;  /* as measured, at unity */
} ab_match_t;
ab_match_t ab_match_of(double a_lufs, double a_peak, double b_lufs, double b_peak, double head_db);
/* p at AB_RATE over the loop, measured and matched: the config to play, and the match in m. a:
 * A's loudness over the same loop when it's known (it doesn't change with p), else 0. */
struct loud;
ab_cfg_t ab_config(const short *lr, int loop, const preset_t *p, const struct loud *a, double head_db, ab_match_t *m);

typedef struct {
    const short *lr; /* the excerpt, its loop baked (ab_loop) */
    int loop, pos;   /* frames in the loop, and the next to play */
    ab_cfg_t cfg;
    chain_mem_t mem;
    float side;      /* 0 A, 1 B: where the last block ended */
    float level;     /* 0 silent, 1 playing: likewise */
    int restarting;  /* fading out to go back to the start */
} ab_t;

void ab_init(ab_t *s, const short *lr, int loop, const ab_cfg_t *cfg);
/* One block of frames (4096 at most) of float stereo into out. cfg: a new config, faded in over the
 * block (0: the same); b: 1 for B; on: 0 fades out and holds the place; restart: fade out, then
 * play from the start (taken once). Silence costs nothing and doesn't move the place. */
void ab_block(ab_t *s, const ab_cfg_t *cfg, int b, int on, int restart, float *out, int frames);

#endif
