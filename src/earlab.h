/* Adapted from q2-attune v1.2.0 (src/attune.h). */
/* Ear Lab, a Q2 Pod card app (PLAN.md): one binary that serves the app's page ("q2-ear-lab
 * serve DIR", started by run) and the full-screen runs Q2 Pod starts for its screen rows ($Q2_URI
 * set). This is what the parts share. */
#ifndef EARLAB_H
#define EARLAB_H
#include <stddef.h>

/* VERSION is the Makefile's, from the file VERSION. */
#define PATH_N 512

/* ---- common.c ------------------------------------------------------------------------------ */

/* Where things are. app_dir is the app's card folder (/mnt/mmc/.q2/apps/ear-lab, or
 * /mnt/mmc/.ear-lab before Q2 Pod 2.0.6), from run; tmp_dir holds Q2 Pod's files (/tmp); card_dir
 * is the card (/mnt/mmc). On the host, $EARLAB_TMP moves tmp_dir and the checks set card_dir. */
extern char app_dir[256], tmp_dir[256], card_dir[256];
void paths_init(const char *dir);

/* path's bytes, malloc'd and NUL-terminated, *n their count when n is given; 0 when it can't be
 * read or is over 1 MiB. */
char *file_get(const char *path, size_t *n);
/* A text file's, as Ear Lab writes them, also when a computer's editor saved it: without \r and a byte order mark. */
char *text_get(const char *path);
/* path written whole: path.new, then renamed over it, so a reader never sees half of it.
 * sync: fsync it first, and its folder after, for the card. 1 when it was written. */
int file_put(const char *path, const void *data, size_t n, int sync);
/* path's folder on the card for good: until then a power cut can undo a rename in it */
void folder_sync(const char *path);

/* 1 when /tmp/q2-addon.caps lists word. Firmware without the file has no words. */
int has_cap(const char *word);

long long mono_ms(void);

/* A full-screen run calls run_hold once it is up: it holds a lock on
 * tmp_dir/q2-ear-lab.screen until it ends. run_held says whether one does, so the server does
 * not end itself while the page is silent. */
void run_hold(void);
int run_held(void);

/* ---- log.c: app_dir/ear-lab.log, the only way to debug on a Q2 without a shell ----------- */

/* A line, printf-style, with the time and pid. The file is kept under LOG_MAX: past it, it moves
 * to ear-lab.log.1 (one older file kept) and a new one starts. Never fails loudly. */
#define LOG_MAX (128 * 1024)
void logf_(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
#define LOG(...) logf_(__VA_ARGS__)

/* ---- store.c: the card --------------------------------------------------------------------- */

void song_name(const char *path, char *out, size_t n); /* its file name less the extension */
int song_file(const char *name);                       /* 1 for an audio file's name */
int card_full(void);          /* 1 when the card has less than 256 KB free */
const char *write_error(void); /* why a write failed, for a toast: the card full, or not */
/* Up to k songs at random from under root (its folders WALK_DEPTH deep, hidden and system ones
 * left out; a big card sampled from what WALK_MS reads), in out, in random order; how many. */
int songs_pick(const char *root, char (*out)[PATH_N], int k, unsigned *seed);
unsigned rand_next(unsigned *seed); /* xorshift32 */
/* A folder systems keep on a card for themselves, never music: Windows' and Android's, and a disk
 * check's FOUND.000 (Attune's serve.c). */
int system_dir(const char *name);
/* path, resolved, when it is the card's root or within it, into out (PATH_MAX); 1 then. */
int on_card(const char *path, char *out);
/* Where a song lies in its file, s. A song with a file of its own: 0 and 0. A CUE track: its start
 * and end in the album's (end_s 0: the file's end). at_s: the player's place, in the file. */
typedef struct {
    double start_s, end_s, at_s;
} place_t;
/* The song the player has, playing or paused, when it's a song on the card (player=1's state):
 * its path, its title and its place (at may be 0). 1 when there is one. */
int playing_song(char *path, size_t n, char *title, size_t tn, place_t *at);

/* ---- material.c: what a run plays (PLAN.md, Program material) ------------------------------- */

enum { MAT_CARD, MAT_FOLDER, MAT_LAST, MAT_NOISE };
typedef struct {
    int kind;          /* MAT_ */
    char dir[PATH_N];  /* MAT_FOLDER's folder */
} material_t;
/* The choice in app_dir/material.txt: the whole card when there is none, or it can't be read. */
void material_get(material_t *m);
int material_set(const material_t *m); /* 1 when written */
/* m as the page and the log name it ("Pink noise", "Library: Music/Jazz"), into out. */
const char *material_name(const material_t *m, char *out, size_t n);
/* frames of stereo pink noise (Paul Kellet's filter on white noise from seed), RMS rms_db dBFS,
 * as s16 into lr: the material that reveals every band. */
void pink_noise(short *lr, int frames, double rms_db, unsigned seed);

/* ---- The full-screen runs ------------------------------------------------------------------ */

int listen_main(int argc, char **argv); /* listen.c: the A/B check, and Hear a graph ($Q2_CONTEXT "graph") */
int fixit_main(int argc, char **argv);  /* fixit.c: Spot and fix */
int help_main(int argc, char **argv);   /* helpview.c: How it works, $Q2_CONTEXT its topic */
int chart_main(int argc, char **argv);  /* chart.c: a level's progress, $Q2_CONTEXT its key */
int train_main(int argc, char **argv);  /* train.c: a training run, $Q2_CONTEXT its mode's key */
int tuning_main(int argc, char **argv);    /* tuning.c: the EQ's sliders, over the preview song */
int calibrate_main(int argc, char **argv); /* calibrate.c: the listening test */

/* ---- serve.c ------------------------------------------------------------------------------- */

#define REQ_MAX 8192    /* Q2SPOT/1: a request at most */
#define REPLY_MAX 65536 /* a reply at most */
#define ROWS_MAX 50
#define TEXT_MAX 255    /* a title or subtitle at most, cut on a character boundary */

/* Answers Q2SPOT/1 on tmp_dir/q2-ear-lab.browse.sock until TERM, or IDLE_MS without a request
 * while no full-screen run holds its lock (run_hold).
 * Its exit status is the process's: 0 ends run's loop, anything else restarts it. */
int serve_main(void);
/* One request's reply, into out (REPLY_MAX); its length. */
size_t serve_reply(const char *req, size_t n, char *out);

#endif
