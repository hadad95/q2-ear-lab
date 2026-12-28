/* make check: the full-screen runs that play sound, driven as a user does. Each runs on a thread of its own with its real
 * code, over a screen that keeps the text drawn, and a sound and music that are fakes; a check presses a key,
 * waits for the run to have drawn, and reads what the page says and what history.csv holds. */
#include "bands.h"
#include "calib.h"
#include "earlab.h"
#include "eq.h"
#include "help.h"
#include "history.h"
#include "output.h"
#include "preview.h"
#include "profile.h"
#include "results.h"
#include "run.h"
#include "sound.h"
#include "source.h"
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int fails, checks;
#define CHECK(c)                                                                                   \
    do {                                                                                           \
        ++checks;                                                                                  \
        if (!(c)) ++fails, fprintf(stderr, "%s:%d: failed: %s\n    on the screen: %s\n", __FILE__, __LINE__, #c, page); \
    } while (0)

#define BUSY "Something else is using the sound. Play and pause a song, then try again"
#define NO_CLIP "The last song can't be played: ended after 3.0 s"

/* ---- The screen: the text on it, since it was last cleared ------------------------------------- */

pix canvas[VIEW_H][VIEW_W];
static char page[4096];

static int shown(const char *text) { return strstr(page, text) != 0; }

int screen_open(void) { return 1; }
void screen_close(void) {}
void screen_show(void) {}
int screen_input_ok(void) { return 1; }
int screen_returned(int ms) { return 0; }
int wheel_steps(int travel) { return travel; }
int font_open(void) { return 1; }
void blend_px(int x, int y, pix rgb, int alpha) {}
void fill(int x, int y, int w, int h, pix rgb) {
    if (w == VIEW_W && h == VIEW_H) *page = 0;
}
/* a letter 0.4 of the size wide: a little more than the Q2's font gives a sentence */
int text_w(const char *text, int px) { return (int)strlen(text) * (px & ~BOLD) * 2 / 5; }
void text_at(int x, int y, const char *text, int px, pix rgb) {
    size_t len = strlen(page);
    snprintf(page + len, sizeof page - len, "%s ", text);
}
const char *text_fit(const char *text, int px, int w, char *out, int n) {
    int len = (int)strlen(text);
    if (text_w(text, px) <= w && len < n) return strcpy(out, text);
    while (len && (text_w("\xe2\x80\xa6", px) + len * (px & ~BOLD) * 2 / 5 > w || len + 4 > n)) --len;
    snprintf(out, (size_t)n, "%.*s\xe2\x80\xa6", len, text);
    return out;
}

/* ---- The run, and its keys --------------------------------------------------------------------- */

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t moved = PTHREAD_COND_INITIALIZER;
static pthread_t thread;
static int waiting, given, ended; /* the run waits for a key; one is on its way; the run is over */
static event_t next;
static int (*run_main)(int, char **);
static event_t queue[128]; /* what was pressed while the run was busy: it finds it all at once */
static int queued, ignored;

void screen_ignore(int key) { ignored = key; }

static int left_out(const event_t *event) { /* the release of a key ignored, this once, as screen.c's */
    if (event->kind != 'k' || event->act != 'u' || event->a != ignored) return 0;
    ignored = 0;
    return 1;
}

static int unqueue(event_t *event) {
    while (queued) {
        *event = queue[0];
        memmove(queue, queue + 1, (size_t)--queued * sizeof *queue);
        if (!left_out(event)) return 1;
    }
    return 0;
}

int screen_wait(int ms, event_t *event) {
    if (unqueue(event)) return 1;
    if (!ms) return 0;
    pthread_mutex_lock(&lock);
    waiting = 1, pthread_cond_broadcast(&moved);
    while (!given) pthread_cond_wait(&moved, &lock);
    *event = next, given = waiting = 0;
    pthread_mutex_unlock(&lock);
    return event->kind != 0 && !left_out(event);
}

static void *run_thread(void *arg) {
    char *argv[] = { "q2-ear-lab", 0 };
    run_main(1, argv);
    pthread_mutex_lock(&lock);
    ended = 1, pthread_cond_broadcast(&moved);
    pthread_mutex_unlock(&lock);
    return 0;
}

static void settled(void) { /* till the run has drawn and waits, or is over */
    pthread_mutex_lock(&lock);
    while (!ended && (given || !waiting)) pthread_cond_wait(&moved, &lock);
    pthread_mutex_unlock(&lock);
}

static void send(event_t event) {
    pthread_mutex_lock(&lock);
    if (!ended) next = event, given = 1, pthread_cond_broadcast(&moved);
    pthread_mutex_unlock(&lock);
    settled();
}

static void press(int key) { send((event_t){ .kind = 'k', .act = 'u', .a = key }); }
static void wheel(int steps) { send((event_t){ .kind = 'w', .a = steps }); }
static event_t key(char act, int code) { return (event_t){ .kind = 'k', .act = act, .a = code }; }
static event_t turn(int steps) { return (event_t){ .kind = 'w', .a = steps }; }
static void nothing_pressed(void) { send((event_t){ .kind = 't', .act = 'm' }); } /* the run looks round once */

/* the clock, which a check can put forward instead of waiting (the Makefile's --wrap) */
static long long ahead;
long long __real_mono_ms(void);
long long __wrap_mono_ms(void) { return __real_mono_ms() + ahead; }
static void later(int ms) { ahead += ms, nothing_pressed(); }

static void start(int (*entry)(int, char **), const char *context) {
    run_main = entry, waiting = given = ended = queued = ignored = 0, run_quit = 0;
    setenv("Q2_CONTEXT", context, 1);
    pthread_create(&thread, 0, run_thread, 0);
    settled();
}

static void finish(void) {
    run_quit = 1;
    nothing_pressed();
    pthread_join(thread, 0);
}

static void menu_choose(int row) {
    press(KEY_RETURN), wheel(row), press(KEY_CENTRE);
}
enum { RESUME, FROM_START, ANOTHER_CLIP, END };

/* ---- The sound, and the music ------------------------------------------------------------------ */

static const char *output_error = ""; /* why nothing plays */

static int sound_kept; /* Q2 Pod doesn't let go of it */
int sound_take(void) { return !sound_kept; }
void sound_give(void) {}
int sound_where(void) { return 0; }
int player_pause(void) { return 1; }
static int volume_asked;
void volume_ask(const char *text) { ++volume_asked; }
int play_start(const short *lr, int loop, const ab_cfg_t *cfg) { return !*output_error; }
void play_stop(void) {}
void play_config(const ab_cfg_t *cfg) {}
void play_side(int b) {}
void play_pause(int on) {}
void play_restart(void) {}
const char *play_error(void) { return output_error; }
static tones_t *tones_asked;
int tones_start(tones_t *signals) { return tones_asked = signals, !*output_error; }
void preview_stop(void) {}
static const char *song_error = ""; /* the preview song's own */
const char *preview_error(void) { return *song_error ? song_error : output_error; }
const char *out_error(void) { return output_error; }
int out_latency(void) { return 0; }

/* Pod's output changes: the run opens the new one, and finds then what was pressed meanwhile */
static event_t meanwhile[16];
static int meanwhile_count, output_changed;
static const char *output_gone = ""; /* why it doesn't open again */
int out_lost(void) { return output_changed; }
int out_follow(void) {
    memcpy(queue, meanwhile, sizeof meanwhile), queued = meanwhile_count;
    output_changed = 0, output_error = output_gone;
    return !*output_error;
}
static void change_output(int count, const event_t *pressed) {
    memcpy(meanwhile, pressed, (size_t)count * sizeof *pressed), meanwhile_count = count, output_changed = 1;
    nothing_pressed();
}
#define CHANGE_OUTPUT(...) change_output((int)(sizeof((event_t[]){ __VA_ARGS__ }) / sizeof(event_t)), (event_t[]){ __VA_ARGS__ })

static char previewed[8][PATH_N]; /* the songs Tuning has started */
static place_t previewed_at;
static int previews, bad_songs, preview_paused; /* bad_songs: the next so many can't be read */
int preview_start(const char *path, place_t at) {
    if (previews < 8) snprintf(previewed[previews], PATH_N, "%s", path);
    ++previews, previewed_at = at, preview_paused = 0;
    song_error = bad_songs ? --bad_songs, "Can't read this song" : "";
    return 1;
}
void preview_chain(const chain_t *chain, double louder) {}
void preview_bypass(int on) {}
void preview_pause(int on) { preview_paused = on; }
int preview_rate(void) { return 0; }
void out_gain(int volume, int level) {}
unsigned out_underruns(void) { return 0; }
unsigned out_clips(void) { return 0; }
const char *out_name(void) { return "plughw:0,0"; }

static int no_clip;          /* none can be loaded */
static double top_hz = 2e4;  /* the clips have no sound above this */
static unsigned music_seed = 1;

void source_init(source_t *source) { memset(source, 0, sizeof *source), source->seed = music_seed; }
void source_free(source_t *source) { free(source->ex.lr), source->ex.lr = 0; }
int source_next(source_t *source, volatile sig_atomic_t *stop, void (*note)(const char *), char *why, size_t n) {
    source_free(source);
    if (no_clip) return snprintf(why, n, NO_CLIP), 0;
    source->ex.frames = source->loop = AB_RATE / 10;
    source->ex.lr = malloc(sizeof(short) * 2 * (size_t)source->loop);
    for (int i = 0; i < 2 * source->loop; ++i) source->ex.lr[i] = (short)(rand_next(&source->seed) % 8000 - 4000);
    source->flat = loudness(source->ex.lr, source->loop, AB_RATE, 0);
    for (int k = 0; k < THIRDS; ++k) source->thirds[k] = third_fc(k) > top_hz ? -90 : -30;
    snprintf(source->name, sizeof source->name, "Song"), snprintf(source->ex.path, sizeof source->ex.path, "/song.flac");
    return 1;
}

/* ---- The history ------------------------------------------------------------------------------- */

static void history_path(char *path) { snprintf(path, PATH_N, "%s/" HISTORY_FILE, app_dir); }

static void history_clear(void) {
    char path[PATH_N];
    history_path(path), remove(path);
}

/* the latest run of key's in it; trials 0 when there is none */
static run_sum_t latest(const char *key) {
    static results_t results;
    results_read(&results);
    const level_sum_t *level = results_find(&results, key);
    return level ? level->run[level->runs - 1] : (run_sum_t){ .trials = 0 };
}

/* No change is always answered, which is wrong but for the no-change trials: from the biggest change there is, the
 * run soon stops there. Left on the feedback of the answer that ended it. */
static void lose_a_run(void) {
    for (int guard = 0; guard < 40; ++guard) {
        wheel(5), press(KEY_CENTRE); /* from 1 kHz, the middle of ten bands, to No change */
        if (latest("peakoct").done) return;
        press(KEY_CENTRE);
    }
}

/* ---- The checks -------------------------------------------------------------------------------- */

/* Another clip after the answer that ended a run is no way to one more question */
static void check_clip_after_the_end(void) {
    history_clear();
    start(train_main, "peakoct");
    wheel(5), press(KEY_CENTRE);
    CHECK(shown("Trial 1 ") && shown("Centre: next"));
    menu_choose(ANOTHER_CLIP); /* not the end yet: the next question */
    CHECK(shown("Trial 2 ") && shown("Centre: answer"));
    lose_a_run();
    int trials = latest("peakoct").trials;
    CHECK(trials == 3 && shown("Centre: next"));
    menu_choose(ANOTHER_CLIP);
    CHECK(shown("Over +12.0 dB") && shown("3 trials"));
    wheel(1), press(KEY_CENTRE); /* run again */
    CHECK(shown("Trial 1 ") && latest("peakoct").trials == trials);
    finish();
}

/* No clip to go on with: the run's result is still to be seen */
static void check_no_clip(int (*entry)(int, char **), const char *key, const char *result, const char *first) {
    history_clear();
    no_clip = 1;
    start(entry, key);
    CHECK(shown("Can't play") && shown(NO_CLIP) && shown("Leave") && !shown("See your result"));
    press(KEY_CENTRE);
    CHECK(ended);
    finish();
    for (int bare = 0; bare < 2; ++bare) { /* none that loads; or only ones with too little sound to ask about */
        history_clear(); /* a run is known by its second */
        no_clip = 0, top_hz = 2e4;
        start(entry, key);
        wheel(2), press(KEY_CENTRE);
        CHECK(shown("Centre: next") && latest(key).trials == 1);
        no_clip = !bare, top_hz = bare ? 35 : 2e4;
        menu_choose(ANOTHER_CLIP);
        CHECK(shown("Can't play") && shown(bare ? "This music has too little sound" : NO_CLIP) && shown("See your result"));
        press(bare ? KEY_CENTRE : KEY_RETURN);
        CHECK(!ended && shown(result) && shown("Centre: run again"));
        press(KEY_CENTRE); /* run again: a clip is looked for, and there is none yet */
        CHECK(!ended && shown("Can't play"));
        press(KEY_CENTRE);
        no_clip = 0, top_hz = 2e4;
        press(KEY_CENTRE);
        CHECK(!ended && shown(first));
        finish();
    }
}

/* Spot and fix, Another clip in a try: the change stays when the clip has sound there, else it is another */
static void check_clip_in_a_try(void) {
    int high = 0;
    for (music_seed = 1; music_seed <= 40; ++music_seed) {
        history_clear();
        top_hz = 2e4;
        start(fixit_main, "");
        top_hz = 1000;
        menu_choose(ANOTHER_CLIP), wheel(2), press(KEY_CENTRE);
        CHECK(shown("It was a ") && shown("Try 1 "));
        char path[PATH_N], *text;
        double band = 0;
        history_path(path), text = file_get(path, 0);
        if (text) sscanf(text + strlen(HISTORY_HEAD), "%*[^,],%*[^,],fixit,octave,%lf", &band);
        free(text);
        CHECK(band > 0);
        high += band > 1500;
        finish();
    }
    CHECK(!high);
    top_hz = 2e4, music_seed = 1;
    start(fixit_main, "");
    press(KEY_CENTRE), wheel(3), press(KEY_CENTRE); /* the frequency set */
    CHECK(shown("1.41 kHz"));
    menu_choose(ANOTHER_CLIP);
    CHECK(shown("1.41 kHz") && shown("Try 1 "));
    finish();
}

/* Under the break reminder the wheel is nobody's */
static void check_wheel_in_a_break(void) {
    char path[PATH_N], text[64];
    long long now = mono_ms() / 1000 + 100000;
    setenv("EARLAB_CLOCK_S", "100000", 1);
    snprintf(path, sizeof path, "%s/q2-ear-lab.session", tmp_dir);
    snprintf(text, sizeof text, "%lld %lld\n", now - BREAK_AFTER_S - 5, now - 5);
    CHECK(file_put(path, text, strlen(text), 0));
    start(train_main, "peakoct");
    CHECK(shown("Time for a break"));
    wheel(2);
    CHECK(shown("Time for a break"));
    press(KEY_CENTRE);
    CHECK(!shown("Time for a break") && shown(" 1 kHz "));
    wheel(1);
    CHECK(shown(" 2 kHz "));
    finish();
    unsetenv("EARLAB_CLOCK_S"), unlink(path);
}

/* The output lost: the menu says all of why, and Resume goes on */
static void check_output_lost(void) {
    start(train_main, "peakoct");
    output_error = BUSY, nothing_pressed();
    CHECK(shown("No sound") && shown(BUSY) && shown("Resume"));
    press(KEY_CENTRE);
    CHECK(shown("No sound") && shown(BUSY));
    output_error = "", press(KEY_CENTRE);
    CHECK(shown("Trial 1 ") && !shown("No sound"));
    finish();
    start(calibrate_main, "");
    wheel(1), press(KEY_CENTRE);
    CHECK(shown("How was the test?"));
    output_error = BUSY, nothing_pressed();
    CHECK(shown("No sound") && shown(BUSY) && shown("Resume"));
    output_error = "";
    finish();
}

/* An answer the card wouldn't take is said, till one is saved */
static void check_unsaved(int (*entry)(int, char **), const char *key) {
    char path[PATH_N];
    history_clear(), history_path(path);
    CHECK(!mkdir(path, 0755)); /* no file can be written there */
    start(entry, key);
    wheel(2), press(KEY_CENTRE);
    CHECK(shown("Not saved in the history") && !shown("Centre: next"));
    CHECK(!rmdir(path));
    press(KEY_CENTRE), wheel(2), press(KEY_CENTRE);
    CHECK(!shown("Not saved in the history") && shown("Centre: next") && latest(key).trials == 1);
    finish();
}

/* What is pressed while the output is opened again, under the message that says so, does nothing: nobody saw what it
 * would do. The volume's answers are kept, and keys work again after it. */
static void check_pressed_meanwhile(void) {
    const event_t centre = key('u', KEY_CENTRE), back = key('u', KEY_RETURN), play = key('u', KEY_PLAY);
    history_clear();
    start(train_main, "peakoct");
    send((event_t){ .kind = 'v', .a = 60, .b = -1 });
    CHANGE_OUTPUT(turn(1), centre, { .kind = 'v', .a = 40, .b = -1 });
    CHECK(shown(" 1 kHz ") && shown("Centre: answer") && !latest("peakoct").trials && shown("Volume 40"));
    CHANGE_OUTPUT(back);
    CHECK(shown("Centre: answer") && !shown("Another clip"));
    CHANGE_OUTPUT(key('d', KEY_CENTRE)); /* held on: its release comes after, and is no answer either */
    press(KEY_CENTRE);
    CHECK(shown("Centre: answer") && !latest("peakoct").trials);
    wheel(1), press(KEY_CENTRE);
    CHECK(shown("Centre: next") && latest("peakoct").trials == 1);
    CHANGE_OUTPUT(centre);
    CHECK(shown("Trial 1 ") && shown("Centre: next"));
    press(KEY_CENTRE);
    CHECK(shown("Trial 2 "));
    output_gone = BUSY;
    CHANGE_OUTPUT(turn(3), centre); /* it doesn't open: nor do they choose in the menu that says so */
    CHECK(!ended && shown("No sound") && shown(BUSY) && shown("Resume"));
    output_gone = output_error = "", press(KEY_CENTRE);
    CHECK(shown("Trial 2 ") && shown("Centre: answer"));
    finish();

    history_clear();
    start(fixit_main, "");
    CHANGE_OUTPUT(centre, turn(3), centre, turn(2), centre);
    CHECK(shown("Try 1 ") && shown("Frequency 1 kHz") && shown("Centre: change it") && !latest("fixit").trials);
    press(KEY_CENTRE), wheel(3);
    CHECK(shown("Frequency 1.41 kHz") && shown("Centre: done"));
    CHANGE_OUTPUT(turn(-3), centre);
    CHECK(shown("Frequency 1.41 kHz") && shown("Centre: done"));
    finish();

    start(listen_main, "");
    CHECK(shown("No change (B = A)"));
    CHANGE_OUTPUT(turn(1), back);
    CHECK(shown("No change (B = A)") && !shown("Another clip"));
    wheel(1);
    CHECK(shown("Peak +6 dB at 1 kHz"));
    finish();

    start(calibrate_main, "");
    wheel(1), press(KEY_CENTRE);
    CHANGE_OUTPUT(key('u', KEY_NEXT), back);
    CHECK(shown("How was the test?") && !shown("Start over") && !shown("Wait for"));
    press(KEY_RETURN);
    CHECK(shown("Start over"));
    finish();

    start(tuning_main, "");
    press(KEY_CENTRE);
    CHECK(shown("Temperature 1/10") && shown(" 0 dB "));
    CHANGE_OUTPUT(turn(3), play, back);
    CHECK(shown("Temperature 1/10") && shown(" 0 dB ") && !shown("Paused"));
    wheel(3);
    CHECK(shown("Temperature 1/10") && !shown(" 0 dB "));
    wheel(-3), press(KEY_RETURN);
    CHECK(shown("Tuning sliders ") && !shown("Temperature 1/10"));
    send(key('d', KEY_PLAY));
    CHANGE_OUTPUT(play); /* let go of meanwhile: neither a pause, nor the start of a hold */
    CHECK(!shown("Paused") && !shown("Reset all sliders"));
    later(450); /* past REPEAT_MS */
    send(key('d', KEY_PLAY)), press(KEY_PLAY);
    CHECK(shown("Paused") && !shown("Reset all sliders"));
    later(450), send(key('d', KEY_PLAY));
    for (int i = 0; i < 8; ++i) later(100), send(key('d', KEY_PLAY)); /* held, HOLD_MS and more */
    press(KEY_PLAY);
    CHECK(shown("Reset all sliders"));
    finish();
}

/* Spot and fix: the score is that of what is set, however fast Check follows it. The perfect correction is set and
 * checked in one go, for each of several hidden changes. */
static void check_score_of_what_is_set(void) {
    for (music_seed = 1; music_seed <= 12; ++music_seed) {
        char path[PATH_N], *text;
        double hz = 0, gain = 0;
        history_clear(), history_path(path);
        start(fixit_main, ""), wheel(2), press(KEY_CENTRE), finish(); /* what is hidden, with this music */
        text = file_get(path, 0);
        if (text) sscanf(text + strlen(HISTORY_HEAD), "%*[^,],%*[^,],fixit,octave,%lf,%lf", &hz, &gain);
        free(text);
        CHECK(hz > 0 && gain != 0);
        int left[2] = { (int)lround(6 * log2(hz / 1000)), (int)lround(-gain * 2) }; /* steps of the frequency, then the gain */
        start(fixit_main, "");
        for (int box = 0; box < 2; ++box) {
            while (left[box]) { /* three steps an edit at most: more would be a fast turn */
                int steps = left[box] > 3 ? 3 : left[box] < -3 ? -3 : left[box];
                queue[queued++] = key('u', KEY_CENTRE), queue[queued++] = turn(steps), queue[queued++] = key('u', KEY_CENTRE);
                left[box] -= steps;
            }
            queue[queued++] = turn(1); /* to the gain, then to Check */
        }
        queue[queued++] = key('u', KEY_CENTRE);
        nothing_pressed();
        CHECK(shown("100% removed") && shown(": fixed"));
        finish();
    }
    music_seed = 1;
}

/* A whole listening test, by someone who hears every test tone alike from 1 to 3 dB: left on its result */
static void calibrate_through(void) {
    start(calibrate_main, "");
    wheel(-2), wheel(1), press(KEY_CENTRE);
    CHECK(shown("How was the test?") && shown("0% done"));
    for (int guard = 0; guard < 300 && !shown("Calibrated"); ++guard) {
        later(600), later(5000); /* the pair plays by itself, to its end */
        press(tones_asked->level > 3 ? KEY_NEXT : tones_asked->level < 1 ? KEY_PREV : KEY_CENTRE);
    }
    CHECK(shown("Calibrated") && shown("Strength") && shown("Not applied") && shown("Discard"));
}

/* Q2 Pod's side of an EQ request: answered when there is one, as src/eq.h says */
static void pod_answers(void) {
    char path[PATH_N], *asked, answer[200];
    snprintf(path, sizeof path, "%s/q2-ear-lab.eq", tmp_dir);
    asked = file_get(path, 0);
    CHECK(asked != 0);
    if (!asked) return;
    snprintf(answer, sizeof answer, "%.*s ok\nmode peq\nPreamp: -1 dB\n", (int)strcspn(asked, "\n"), asked);
    free(asked);
    snprintf(path, sizeof path, "%s/q2-ear-lab.eq.done", tmp_dir);
    CHECK(file_put(path, answer, strlen(answer), 0));
    nothing_pressed();
}

/* Calibrate's Discard asks: Centre again is a yes only while the question is up, and anything else a no */
static void check_discard_asks(void) {
    enum { TO_APPLY = 1, TO_DISCARD = 3 };
    calib_t cal;
    prof_t profile;
    char folder[PATH_N];
    profile_active(&profile);
    snprintf(folder, sizeof folder, "%s/profiles/%s", app_dir, profile.name);
    CHECK(!calib_load(&cal));
    calibrate_through();
    CHECK(shown("Your first calibration") && calib_load(&cal));
#define ASKED (!ended && shown("Press again to discard it") && calib_load(&cal))
#define NOT_ASKED (!ended && !shown("Press again") && shown("Calibrated") && calib_load(&cal))
    wheel(TO_DISCARD), press(KEY_CENTRE);
    CHECK(ASKED && shown("You'd have no calibration"));
    wheel(-1); /* to Done, and back: each a no */
    CHECK(NOT_ASKED);
    wheel(1), press(KEY_CENTRE);
    CHECK(ASKED);
    press(KEY_RETURN); /* a no too, and nothing more */
    CHECK(NOT_ASKED);
    press(KEY_CENTRE);
    CHECK(ASKED);
    press(KEY_PLAY);
    CHECK(NOT_ASKED);
    press(KEY_CENTRE), later(10000); /* no answer */
    CHECK(NOT_ASKED);
    press(KEY_CENTRE);
    CHECK(ASKED);
    CHECK(!chmod(folder, 0555));
    press(KEY_CENTRE); /* yes, but the card refuses: said, and asked anew */
    CHECK(!ended && shown("Couldn't write to the card") && !shown("Press again"));
    CHECK(!chmod(folder, 0755));
    press(KEY_CENTRE);
    CHECK(ASKED);
    send((event_t){ .kind = 'v', .a = 40, .b = -1 }), send(key('d', KEY_CENTRE)); /* neither is an answer */
    CHECK(ASKED);
    press(KEY_CENTRE);
    CHECK(ended && !calib_load(&cal));
    finish();

    /* with one before: it comes back, and closing the run at the question keeps the new one */
    calib_t before = { .have = 1, .strength = 30, .match = { 0, -2, -4 } };
    CHECK(calib_save(&before, 1));
    calibrate_through();
    wheel(TO_DISCARD), press(KEY_CENTRE);
    CHECK(ASKED && shown("Your last calibration comes back") && cal.match[2] != -4);
    finish();
    CHECK(calib_load(&cal) && cal.match[2] != -4 && calib_reset() == 1 && calib_save(&before, 1));
    calibrate_through();
    /* Q2 Pod's answer to an Apply takes the question's place: Centre then is no yes */
    wheel(TO_APPLY), press(KEY_CENTRE);
    CHECK(shown("Applying"));
    later(2900), wheel(TO_DISCARD - TO_APPLY), press(KEY_CENTRE);
    CHECK(ASKED);
    later(200);
    CHECK(!ended && !shown("Press again") && shown("didn't answer"));
    press(KEY_CENTRE);
    CHECK(ASKED);
    press(KEY_CENTRE);
    CHECK(ended && calib_load(&cal) && cal.match[2] == -4 && cal.strength == 30);
    finish();

    /* one that is on Pod's EQ: that is said, and any key then leaves */
    calibrate_through();
    wheel(TO_APPLY), press(KEY_CENTRE), pod_answers(), pod_answers();
    CHECK(shown("Applied "));
    wheel(TO_DISCARD - TO_APPLY), press(KEY_CENTRE);
    CHECK(ASKED);
    press(KEY_CENTRE);
    CHECK(!ended && shown("Discarded, but still on Pod's EQ") && calib_load(&cal) && cal.match[2] == -4);
    press(KEY_CENTRE);
    CHECK(ended && calib_load(&cal) && cal.match[2] == -4);
    finish();
    /* Done, without Discard: the new one stays, at the Strength set */
    calibrate_through();
    press(KEY_CENTRE), wheel(1), press(KEY_CENTRE), wheel(2), press(KEY_CENTRE);
    CHECK(ended && calib_load(&cal) && cal.match[2] != -4 && cal.strength > 30);
    finish();
}

/* Tuning's Reset all sliders, the card after Apply: Centre again is a yes only while its question is up */
static double slider_kept(int which) { /* what the card holds */
    double values[SLIDERS];
    tuning_load(values);
    return values[which];
}
static void sliders_set(void) {
    double values[SLIDERS] = { 0 };
    values[0] = 5, values[SLIDERS - 1] = -7;
    CHECK(tuning_save(values));
}
static void play_held(void) {
    later(450), send(key('d', KEY_PLAY));
    for (int i = 0; i < 8; ++i) later(100), send(key('d', KEY_PLAY));
    press(KEY_PLAY);
}
static void check_reset_all(void) {
    enum { TO_APPLY = SLIDERS, TO_RESET = SLIDERS + 1, OPTION_RESET = 2 }; /* no slider's own among the options there */
    char folder[PATH_N];
    prof_t profile;
    profile_active(&profile);
    snprintf(folder, sizeof folder, "%s/profiles/%s", app_dir, profile.name);
#define QUESTION "Press again to reset all sliders"
#define KEPT (slider_kept(0) == 5 && slider_kept(SLIDERS - 1) == -7)
#define ZEROED (!slider_kept(0) && !slider_kept(SLIDERS - 1))
    calib_reset(); /* a check before leaves one */
    calib_t cal;
    CHECK(!calib_load(&cal));
    sliders_set();
    start(tuning_main, "");
    CHECK(!shown("Reset all sliders"));
    wheel(TO_APPLY);
    CHECK(shown("Apply to Pod's EQ"));
    wheel(1);
    CHECK(shown("Apply to Pod's EQ") && shown("Reset all sliders") && !shown("Press again"));
    wheel(5), wheel(-1), wheel(1); /* it is the last */
    press(KEY_CENTRE);
    CHECK(shown(QUESTION) && KEPT);
    static const int NO[] = { KEY_RETURN, KEY_PLAY, KEY_PREV, KEY_NEXT };
    for (int i = 0; i < 4; ++i) { /* each a no, and nothing more */
        press(NO[i]);
        CHECK(!ended && !shown("Press again") && !shown("Paused") && shown("Reset all sliders") && KEPT);
        press(KEY_CENTRE);
        CHECK(shown(QUESTION) && KEPT);
    }
    wheel(-1), wheel(1);
    CHECK(!shown("Press again"));
    press(KEY_CENTRE), later(10000); /* no answer */
    CHECK(!shown("Press again"));
    press(KEY_CENTRE), send((event_t){ .kind = 'v', .a = 40, .b = -1 }), send(key('d', KEY_CENTRE)); /* neither is an answer */
    CHECK(shown(QUESTION) && KEPT);
    play_held(); /* the options instead */
    CHECK(shown("Options") && !shown("Press again"));
    press(KEY_RETURN), press(KEY_CENTRE);
    CHECK(shown(QUESTION) && KEPT);
    press(KEY_CENTRE);
    CHECK(!ended && shown("All sliders at 0") && ZEROED);
    later(10000), press(KEY_CENTRE); /* nothing to reset: nothing to ask */
    CHECK(!shown("Press again") && shown("All sliders at 0"));
    finish();

    /* from the options it asks too, over them */
    sliders_set();
    start(tuning_main, "");
    wheel(TO_APPLY), play_held(), wheel(OPTION_RESET), press(KEY_CENTRE);
    CHECK(shown("Options") && shown(QUESTION) && KEPT);
    wheel(1), press(KEY_RETURN);
    CHECK(!shown("Press again") && !shown("Options") && KEPT);
    play_held(), wheel(OPTION_RESET), press(KEY_CENTRE);
    CHECK(shown(QUESTION));
    play_held(); /* closes them, and is a no */
    CHECK(!shown("Press again") && !shown("Options") && KEPT);
    play_held(), wheel(OPTION_RESET), press(KEY_CENTRE), press(KEY_CENTRE);
    CHECK(!shown("Options") && shown("All sliders at 0") && ZEROED);
    finish();

    /* and on a slider's own page, which the yes closes */
    sliders_set();
    start(tuning_main, "");
    press(KEY_CENTRE), play_held(), wheel(OPTION_RESET + 1), press(KEY_CENTRE);
    CHECK(shown(QUESTION) && KEPT);
    press(KEY_CENTRE);
    CHECK(shown("Tuning sliders ") && !shown("Temperature 1/10") && ZEROED);
    finish();

    /* Q2 Pod's answer to an Apply takes the question's place: Centre then is no yes */
    sliders_set();
    start(tuning_main, "");
    wheel(TO_APPLY), press(KEY_CENTRE);
    CHECK(shown("Applying"));
    later(2900), wheel(1), press(KEY_CENTRE);
    CHECK(shown(QUESTION));
    later(200);
    CHECK(!shown("Press again") && shown("didn't answer"));
    press(KEY_CENTRE);
    CHECK(shown(QUESTION) && KEPT);
    finish(); /* closed at the question: a no */
    CHECK(KEPT);

    /* a card that refuses: said, and leaving says it again */
    start(tuning_main, "");
    wheel(TO_RESET), press(KEY_CENTRE);
    CHECK(!chmod(folder, 0555));
    press(KEY_CENTRE);
    CHECK(shown("Not saved") && !shown("Press again") && KEPT);
    later(10000), press(KEY_RETURN);
    CHECK(!ended && shown("Press again to leave without saving"));
    CHECK(!chmod(folder, 0755));
    press(KEY_RETURN);
    CHECK(ended && ZEROED);
    finish();

    /* with a calibration, one card more; its Strength isn't a slider and stays */
    cal = (calib_t){ .have = 1, .strength = 70, .match = { 0, -2, -4 } };
    CHECK(calib_save(&cal, 1));
    sliders_set();
    start(tuning_main, "");
    CHECK(shown("Calibration") && shown("70%"));
    wheel(1 + TO_RESET);
    CHECK(shown("Apply to Pod's EQ") && shown("Reset all sliders"));
    press(KEY_CENTRE), press(KEY_CENTRE);
    CHECK(shown("All sliders at 0") && ZEROED && calib_load(&cal) && cal.strength == 70);
    finish();
    CHECK(calib_reset() == 1);
}

/* What Tuning sliders play: the song chosen, else the one that was on, else any of the card's */
static void card_song(const char *name, int there) {
    char path[PATH_N];
    snprintf(path, sizeof path, "%s/%s", card_dir, name);
    CHECK(there ? file_put(path, "x", 1, 0) : !unlink(path));
}
static void player_says(const char *status, const char *name) {
    char path[PATH_N], text[2 * PATH_N];
    snprintf(path, sizeof path, "%s/q2-player", tmp_dir);
    snprintf(text, sizeof text, "status=%s\npath=%s/%s\ntitle=Zed\nsec=31\n", status, card_dir, name);
    CHECK(file_put(path, text, strlen(text), 0));
}
static void sliders_open(void) {
    previews = volume_asked = 0, song_error = "";
    memset(previewed, 0, sizeof previewed);
    start(tuning_main, "");
}
#define ANY "Playing a random song"
static void check_preview_song(void) {
    char path[PATH_N], song[PATH_N];
    snprintf(path, sizeof path, "%s/q2-addon.caps", tmp_dir);
    CHECK(file_put(path, "screen audio2 volume eq player\n", 31, 0));
    snprintf(song, sizeof song, "%s/song.flac", card_dir);
    sliders_open(); /* the one chosen, with nothing said */
    CHECK(previews == 1 && !strcmp(previewed[0], song) && !shown("Pick your own") && volume_asked == 1);
    finish();

    /* none chosen: the one on, playing or paused, from where it was */
    CHECK(preview_song_clear());
    static const char *const ON[] = { "playing", "paused" };
    for (int i = 0; i < 2; ++i) {
        player_says(ON[i], "song.flac");
        sliders_open();
        CHECK(previews == 1 && !strcmp(previewed[0], song) && previewed_at.at_s == 31);
        CHECK(shown("Playing the song you had on") && !shown(ANY));
        finish();
    }
    /* that one unreadable: said, and no other put in its place */
    bad_songs = 1, sliders_open(), later(3000), later(3000);
    CHECK(previews == 1 && shown("No preview: Can't read this song"));
    finish();

    /* none on, or one that isn't on the card: any, from its start */
    static const char *const OFF[][2] = { { "stopped", "song.flac" }, { "playing", "../elsewhere.flac" }, { "playing", "" } };
    for (int i = 0; i < 3; ++i) {
        player_says(OFF[i][0], OFF[i][1]);
        sliders_open();
        CHECK(previews == 1 && !strcmp(previewed[0], song) && !previewed_at.at_s && shown(ANY) && volume_asked == 1);
        later(10000);
        CHECK(!shown(ANY) && !shown("No ") && previews == 1);
        press(KEY_PLAY);
        CHECK(shown("Paused") && preview_paused);
        finish();
    }

    /* one that can't be played: another, once each, and all else as it was */
    static const char *const MORE[] = { "a.flac", "b.mp3", "c.wav", "d.ogg", "e.flac", "f.flac", "g.flac" };
    for (int i = 0; i < 7; ++i) card_song(MORE[i], 1);
    bad_songs = 2, sliders_open();
    press(KEY_CENTRE), wheel(3), later(10000), later(1000);
    CHECK(previews == 3 && !shown("No preview") && !shown("None of") && shown("Temperature 1/10") && volume_asked == 1);
    CHECK(strcmp(previewed[0], previewed[1]) && strcmp(previewed[1], previewed[2]) && strcmp(previewed[0], previewed[2]));
    press(KEY_PLAY);
    CHECK(shown("Paused"));
    song_error = "Can't read this song", nothing_pressed(); /* fails while paused: the next waits, paused */
    CHECK(previews == 4 && shown("Paused") && preview_paused);
    finish();

    /* none of them can: said once six have been tried, and Tuning goes on */
    bad_songs = 100, sliders_open();
    for (int i = 0; i < 12; ++i) later(3000);
    CHECK(previews == 6 && !ended && shown("None of the songs tried could be played"));
    press(KEY_PLAY);
    CHECK(previews == 6 && !shown("Paused") && shown("None of the songs tried could be played"));
    finish(), bad_songs = 0;

    /* the output's fault, not the song's: the next would do no better */
    sliders_open(), output_error = BUSY, later(3000), later(3000);
    CHECK(previews == 1 && shown("No preview: Something else is using the sound"));
    finish(), output_error = "";

    /* the sound not given: no song is looked for */
    sound_kept = 1, sliders_open();
    CHECK(!previews && shown("No preview: Q2 Pod didn't hand over the sound") && !shown(ANY));
    finish(), sound_kept = 0;

    /* no song at all: said, the sliders still there, and gone when there is one again */
    for (int i = 0; i < 7; ++i) card_song(MORE[i], 0);
    card_song("song.flac", 0), sliders_open();
    CHECK(!previews && shown("No songs on the card") && shown("Temperature"));
    press(KEY_PLAY);
    CHECK(!shown("Paused") && shown("No songs on the card"));
    press(KEY_RETURN);
    CHECK(ended);
    finish();
    card_song("song.flac", 1), sliders_open();
    CHECK(previews == 1 && shown(ANY));
    finish();
}

/* An Apply's message, at its longest, is all in the box */
static void check_popup(void) {
    eq_t applied = { .state = EQ_OK, .was_3eq = 1 };
    char said[200];
    snprintf(applied.backed_up, sizeof applied.backed_up, "before_ear_lab 12.txt");
    eq_outcome(&applied, "Moondrop Blessing 3 with Foam Tips XXL A", 0, said, sizeof said);
    *page = 0, popup(said);
    CHECK(shown("with Foam Tips XXL A") && shown("EQ/before_ear_lab 12.txt") && shown("Simple (3EQ) is now off"));
}

int main(void) {
    static char dir[] = "/tmp/ear-lab-runs.XXXXXX";
    char path[PATH_N], command[PATH_N];
    if (!mkdtemp(dir)) return perror("mkdtemp"), 1;
    setenv("EARLAB_TMP", dir, 1);
    snprintf(card_dir, sizeof card_dir, "%s", dir);
    paths_init(dir);
    snprintf(path, sizeof path, "%s/q2-addon.caps", dir);
    CHECK(file_put(path, "screen audio2 volume eq\n", 24, 0));
    snprintf(path, sizeof path, "%s/song.flac", dir);
    CHECK(file_put(path, "x", 1, 0) && preview_song_set(path, "", &(place_t){ 0 }));
    static const char *const SEEN[] = { HELP_INTRO, "peak", "fixit", "listen" };
    for (int i = 0; i < 4; ++i) CHECK(help_mark(SEEN[i]));
    check_clip_after_the_end();
    check_no_clip(train_main, "peakoct", "No score", "Trial 1 ");
    check_no_clip(fixit_main, "fixit", "of the change removed, on average", "Try 1 ");
    check_clip_in_a_try();
    check_wheel_in_a_break();
    check_output_lost();
    check_unsaved(train_main, "peakoct");
    check_unsaved(fixit_main, "fixit");
    check_pressed_meanwhile();
    check_score_of_what_is_set();
    check_discard_asks();
    check_reset_all();
    check_preview_song();
    check_popup();
    snprintf(command, sizeof command, "rm -rf '%s'", dir);
    if (system(command)) fprintf(stderr, "%s is left\n", dir);
    printf("%d checks of the runs, %d failed\n", checks, fails);
    return fails != 0;
}
