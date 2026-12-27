/* Adapted from q2-attune v1.2.1 (tests/q2_preview.c). */
/* make check-q2: Tuning's preview engine (preview.c, output.c) as built for the Q2, run under qemu-mipsel
 * against Q2 Pod 2.0.0's own FFmpeg and alsa-lib, playing into ALSA's file output. For each
 * song: the level of its 1 kHz tone where the preview starts (a seek into the song) must be the
 * tone's own plus the sliders' response and Auto preamp there, as Q2 Pod's EQ plays it, and
 * its pitch 1 kHz, and its heap stays under 8 MB while it plays (a leaking decoder grows past that).
 *   q2_preview OUT.raw SONG START_S TONE_DB [SLIDER=STEP ...]
 * Where it goes round: from the player's place to the end, then the whole song (or CUE track) from
 * its start; a place at or past the end is the start. SONG is silent for 3 s, then a tone.
 *   q2_preview OUT.raw SONG loop
 * And Calibrate's signals through the same output: the reference at REF_DBFS, the gaps silent,
 * the test band at its level; and on Bluetooth, the volume from one sound to the next.
 *   q2_preview OUT.raw tones
 * And the output itself: Mono Audio and Swap L/R as Pod has them, a switch file still empty, and an output
 * that takes no more sound without saying so (a pipe nobody reads).
 *   q2_preview OUT.raw output
 * And the headphone jack: muted from Pod's answer until the output is set up, and before it is closed.
 *   q2_preview OUT.raw jack
 * And a slow card: a song's first sound faded in however late it is, and leaving without waiting for it.
 *   q2_preview OUT.raw slow
 * And a damaged one: a song whose bytes from FROM to TO, shares of its file, can't be read goes on after them,
 * at least SECONDS of its tone before it starts again; and a training clip from a damaged song.
 *   q2_preview OUT.raw SONG damaged FROM TO SECONDS
 *   q2_preview OUT.raw SONG clip
 * And EQ preview off, as loud as on.
 *   q2_preview OUT.raw SONG fair */
#include "earlab.h"
#include "excerpt.h"
#include "output.h"
#include "preview.h"
#include "profile.h"
#include "run.h"
#include "screen.h"
#include "sound.h"
#include <errno.h>
#include <fcntl.h>
#include <malloc.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <unistd.h>

extern char device[64];
extern int taken, gain_level;

static double rms_db(const short *pcm, int from, int to) {
    double energy = 0;
    for (int i = from; i < to; ++i) energy += (double)pcm[2 * i] * pcm[2 * i];
    return energy ? 10 * log10(energy / (to - from)) - 20 * log10(32767) : -999;
}

static int tones(const char *out) {
    static tones_t signals;
    signals.ref = tone_burst(CAL_REF_HZ), signals.test[3] = tone_burst(CAL_FC[3]);
    if (!tones_start(&signals)) return printf("FAIL tones: didn't start: %s\n", preview_error()), 1;
    usleep(50000); /* silence first: nothing asked (the file output runs faster than real time) */
    signals.band = 3, signals.level = 3, signals.kind = T_PAIR, ++signals.req;
    usleep(PAIR_LEN * 1000000ll / TONE_RATE + 500000);
    preview_stop();
    FILE *file = fopen(out, "rb");
    static short pcm[2 * TONE_RATE * 60];
    size_t frames = file ? fread(pcm, 4, TONE_RATE * 60, file) : 0;
    if (file) fclose(file);
    size_t start = 0;
    while (start < frames && !pcm[2 * start]) ++start; /* the pair's first sound */
    start -= start % 1024; /* an ask starts with an output block (OUT_PERIOD); a ramp's first
                    * samples round to 0 */
    if (frames < start + PAIR_LEN + GAP) return printf("FAIL tones: %zu frames out, the pair at %zu\n", frames, start), 1;
    double ref = rms_db(pcm, (int)start + RAMP, (int)start + BURST - RAMP),
           gap = rms_db(pcm, (int)start + BURST, (int)start + BURST + GAP),
           test = rms_db(pcm, (int)start + BURST + GAP + RAMP, (int)start + PAIR_LEN - RAMP),
           after = rms_db(pcm, (int)start + PAIR_LEN, (int)frames);
    int ok = start > 0 && fabs(ref - REF_DBFS) < 0.2 && fabs(test - (REF_DBFS + 3)) < 0.2 && gap < -900 && after < -900;
    printf("%s tones: silence first (%zu frames), reference %.2f dB, test %.2f dB (want %.1f, %.1f), gap and after %s\n",
           ok ? "ok  " : "FAIL", start, ref, test, REF_DBFS, REF_DBFS + 3, gap < -900 && after < -900 ? "silent" : "not silent");
    return !ok;
}

/* On Bluetooth and USB the volume is Ear Lab's to apply: turned down while one sound plays, it holds for
 * the next one too, the output having been closed in between as between two training clips. */
static int volume_kept(const char *out) {
    static tones_t tones;
    static short pcm[2 * TONE_RATE * 10];
    tones.ref = tone_burst(CAL_REF_HZ);
    gain_level = 60;
    if (!tones_start(&tones)) return printf("FAIL volume: didn't start: %s\n", preview_error()), 1;
    out_gain(30, 30);
    preview_stop();
    unlink(out);
    if (!tones_start(&tones)) return printf("FAIL volume: didn't start again: %s\n", preview_error()), 1;
    tones.kind = T_REF, ++tones.req;
    usleep(BURST * 1000000ll / TONE_RATE + 500000);
    preview_stop();
    FILE *file = fopen(out, "rb");
    size_t frames = file ? fread(pcm, 4, TONE_RATE * 10, file) : 0, from = 0;
    if (file) fclose(file);
    while (from < frames && !pcm[2 * from]) ++from;
    if (frames < from + BURST) return printf("FAIL volume: %zu frames out, the sound at %zu\n", frames, from), 1;
    double got = rms_db(pcm, (int)from + RAMP, (int)from + BURST - 2 * RAMP), want = REF_DBFS + 20 * log10(bt_gain(30));
    int ok = fabs(got - want) < 0.3;
    printf("%s volume turned down on Bluetooth: the next sound at %.2f dB (want %.2f)\n", ok ? "ok  " : "FAIL", got, want);
    return !ok;
}

static void sides(float *lr, int frames) {
    for (int i = 0; i < frames; ++i) lr[2 * i] = 0.25f, lr[2 * i + 1] = 0.5f;
}

/* no faster than about real time: the file output would run minutes ahead */
static void sides_slowly(float *lr, int frames) { usleep(2000), sides(lr, frames); }

/* the frames of silence it starts with */
static size_t lead_in(const short *pcm, size_t frames) {
    size_t from = 0;
    while (from < frames && !pcm[2 * from] && !pcm[2 * from + 1]) ++from;
    return from;
}

/* On Bluetooth and USB: silence first, while a headset or a DAC wakes up, and the volume turned down without a click */
static int soft_volume(const char *out) {
    static short pcm[2 * TONE_RATE * 10];
    unlink(out), gain_level = 100;
    if (!out_start(sides_slowly)) return printf("FAIL volume: didn't start: %s\n", out_error()), 1;
    usleep(100000), out_gain(30, 30), usleep(100000);
    out_stop(), gain_level = -1;
    FILE *file = fopen(out, "rb");
    size_t frames = file ? fread(pcm, 4, TONE_RATE * 10, file) : 0, lead = lead_in(pcm, frames);
    if (file) fclose(file);
    int jump = 0, last = frames ? pcm[2 * frames - 2] : 0;
    for (size_t i = lead + 1; i < frames; ++i) jump = abs(pcm[2 * i] - pcm[2 * i - 2]) > jump ? abs(pcm[2 * i] - pcm[2 * i - 2]) : jump;
    int ok = lead == OUT_LEAD * OUT_PERIOD && frames > lead && pcm[2 * lead] > 8000 && jump < 100 && abs(last - (int)(0.25 * 32767 * bt_gain(30))) < 3;
    printf("%s output: %zu frames of silence first (want %d), then from %d down to %d in steps up to %d\n", ok ? "ok  " : "FAIL",
           lead, OUT_LEAD * OUT_PERIOD, frames > lead ? pcm[2 * lead] : 0, last, jump);
    return !ok;
}

static int switched(const char *out, const char *flag, int value, int size, double left, double right) {
    char path[PATH_N];
    short pcm[2] = { 0 };
    snprintf(path, sizeof path, "%s/%s", tmp_dir, flag);
    file_put(path, &value, (size_t)size, 0), unlink(out);
    if (!out_start(sides)) return printf("FAIL output: didn't start: %s\n", out_error()), 1;
    usleep(300000);
    out_stop(), unlink(path);
    FILE *file = fopen(out, "rb");
    if (file) fseek(file, 4 * (OUT_LEAD * OUT_PERIOD + 4096), SEEK_SET), fread(pcm, 2, 2, file), fclose(file);
    int ok = fabs(pcm[0] / 32767.0 - left) < 1e-3 && fabs(pcm[1] / 32767.0 - right) < 1e-3;
    printf("%s output: %s %d (%d bytes): left %.3f, right %.3f (want %.3f, %.3f)\n", ok ? "ok  " : "FAIL", flag, value, size,
           pcm[0] / 32767.0, pcm[1] / 32767.0, left, right);
    return !ok;
}

static int stalled(const char *out) {
    char pipe[PATH_N];
    snprintf(pipe, sizeof pipe, "%s.pipe", out);
    unlink(pipe), mkfifo(pipe, 0600);
    int reader = open(pipe, O_RDONLY | O_NONBLOCK);
    snprintf(device, sizeof device, "file:FILE=%s,FORMAT=raw", pipe);
    if (reader < 0 || !out_start(sides)) return printf("FAIL stall: didn't start: %s\n", out_error()), 1;
    long long from = mono_ms();
    while (!*out_error() && mono_ms() - from < 12000) usleep(50000);
    int told = *out_error() != 0;
    from = mono_ms(), out_stop();
    int ms = (int)(mono_ms() - from), ok = told && ms < 3000 && !out_start(sides);
    printf("%s output that takes no more: %s, stopped in %d ms\n", ok ? "ok  " : "FAIL", told ? "said" : "not said", ms);
    /* it takes sound again: so does the next start */
    static char drained[1 << 16];
    int again = 0;
    for (int i = 0; i < 100 && !again; ++i) {
        while (read(reader, drained, sizeof drained) > 0) {
        }
        usleep(20000), again = out_start(sides);
    }
    for (int i = 0; again && i < 20; ++i) read(reader, drained, sizeof drained), usleep(20000);
    again = again && !*out_error();
    printf("%s output back after that: %s\n", again ? "ok  " : "FAIL", again ? "plays" : "doesn't play");
    return !ok || !again;
}

/* ---- The headphone jack's DAC ---- */

/* Its driver's mute (q2-kernel's four_cs43131.c, user_mute): a mute is at once, an unmute reaches the headphones
 * 100 ms later unless it is muted again by then. Everything below goes through the link's --wrap. */
#define DAC_FD 7777
static volatile int dac_muted = 1, dac_refuses, dac_calls;
static volatile long long dac_open_at, dac_muted_at;
static volatile int set_up_heard = -1; /* whether the headphones were on as the PCM was set up, which resets the DAC */
static volatile int closed_heard = -1; /* whether they still were as it stopped, which stops the DAC's clock */
static volatile int closed_after, closed_blocks; /* how long they had been muted then, ms, and blocks played since */
static volatile int blocks;            /* written since the mute */
static const char *jack_file;          /* what "plughw:0,0" plays into */

static void dac_mute(int mute) {
    if (!mute && dac_muted) dac_open_at = mono_ms() + 100;
    if (mute && !dac_muted) dac_muted_at = mono_ms(), blocks = 0;
    dac_muted = mute != 0;
}
static int dac_heard(void) { return !dac_muted && mono_ms() >= dac_open_at; }

int __real_open64(const char *path, int flags, ...);
int __wrap_open64(const char *path, int flags, ...) {
    va_list args;
    va_start(args, flags);
    int mode = flags & O_CREAT ? va_arg(args, int) : 0;
    va_end(args);
    if (strcmp(path, "/dev/shanling_dac")) return __real_open64(path, flags, mode);
    return dac_refuses ? errno = EACCES, -1 : DAC_FD;
}
int __real_close(int fd);
int __wrap_close(int fd) { return fd == DAC_FD ? 0 : __real_close(fd); }
int __real_ioctl(int fd, unsigned long req, ...);
int __wrap_ioctl(int fd, unsigned long req, ...) {
    va_list args;
    va_start(args, req);
    void *arg = va_arg(args, void *);
    va_end(args);
    if (fd != DAC_FD) return __real_ioctl(fd, req, arg);
    ++dac_calls;
    if (req == 0xc0044d1fu) dac_mute(*(int *)arg);
    return 0;
}
int __real_snd_pcm_open(void **pcm, const char *name, int stream, int mode);
int __wrap_snd_pcm_open(void **pcm, const char *name, int stream, int mode) {
    char file[PATH_N];
    snprintf(file, sizeof file, "file:FILE=%s,FORMAT=raw", jack_file ? jack_file : "");
    return __real_snd_pcm_open(pcm, jack_file && !strcmp(name, "plughw:0,0") ? file : name, stream, mode);
}
int __real_snd_pcm_set_params(void *pcm, int format, int access, unsigned channels, unsigned rate, int soft, unsigned latency);
int __wrap_snd_pcm_set_params(void *pcm, int format, int access, unsigned channels, unsigned rate, int soft, unsigned latency) {
    set_up_heard = dac_heard();
    return __real_snd_pcm_set_params(pcm, format, access, channels, rate, soft, latency);
}

int __real_snd_pcm_drop(void *pcm);
int __wrap_snd_pcm_drop(void *pcm) {
    closed_heard = dac_heard(), closed_after = dac_muted ? (int)(mono_ms() - dac_muted_at) : -1, closed_blocks = blocks;
    return __real_snd_pcm_drop(pcm);
}

/* ---- Pod's output changes ---- */

/* the output's writes come through here (the link's --wrap): one that is gone says so */
static volatile int broken;
long __real_snd_pcm_writei(void *pcm, const void *lr, unsigned long frames);
long __wrap_snd_pcm_writei(void *pcm, const void *lr, unsigned long frames) {
    ++blocks;
    return broken ? -ENODEV : __real_snd_pcm_writei(pcm, lr, frames);
}

static volatile int pod_on, pod_readies; /* pod_readies: it unmutes the DAC first, as its dac_take */
static char pod_answer[96];
static void *pod(void *arg) { /* answers every "game" with pod_answer */
    char path[PATH_N];
    snprintf(path, sizeof path, "%s/q2-ear-lab.audio", tmp_dir);
    for (; pod_on; usleep(20000)) {
        char *text = file_get(path, 0);
        if (text && !strcmp(text, "game\n") && pod_readies) dac_mute(0);
        if (text && !strcmp(text, "game\n")) file_put(path, pod_answer, strlen(pod_answer), 0);
        free(text);
    }
    unlink(path);
    return arg;
}

static volatile long held; /* frames an output says it holds; 0 its own word */
int __real_snd_pcm_delay(void *pcm, long *frames);
int __wrap_snd_pcm_delay(void *pcm, long *frames) {
    return held ? *frames = held, 0 : __real_snd_pcm_delay(pcm, frames);
}

static int left_at(const char *path) { /* the left sample half a second in, on a file played to */
    short pcm[2] = { 0 };
    FILE *file = fopen(path, "rb");
    if (file) fseek(file, 4 * (OUT_LEAD * OUT_PERIOD + 4096), SEEK_SET), fread(pcm, 2, 2, file), fclose(file);
    return pcm[0];
}

static int follows(const char *out) {
    char other[64];
    pthread_t thread;
    int bad = 0, want = (int)lrint(0.25 * 32767 * bt_gain(40));
    snprintf(other, sizeof other, "%s.b", out), unlink(other);
    snprintf(pod_answer, sizeof pod_answer, "file:FILE=%s,FORMAT=raw 40\n", other);
    pod_on = 1, pthread_create(&thread, 0, pod, 0);

    /* another kind of output: Pod is asked which, and what played goes on there, at its volume */
    if (!out_start(sides_slowly)) return printf("FAIL follow: didn't start: %s\n", out_error()), 1;
    int before = out_lost();
    out_gain(40, OUT_JACK);
    int lost = out_lost(), again = out_follow();
    usleep(300000);
    int after = out_lost();
    out_stop();
    int got = left_at(other), ok = !before && lost && again && !after && abs(got - want) < 3;
    printf("%s output: Pod's changed: %s, then %d there (want %d)\n", ok ? "ok  " : "FAIL", again ? "followed" : "not followed", got, want), bad |= !ok;

    /* how late a sound is heard is what the output says, as Bluetooth's link adds to it */
    held = 14400, ok = out_start(sides_slowly), usleep(300000);
    int late = out_latency();
    out_stop(), held = 0, ok = ok && late > 300 && late < 330;
    printf("%s output: holding 300 ms, heard %d ms after\n", ok ? "ok  " : "FAIL", late), bad |= !ok;

    /* an output that fails is asked for once, and one that fails again at once is given up */
    ok = out_start(sides_slowly), broken = 1;
    for (int i = 0; ok && i < 100 && !out_lost(); ++i) usleep(20000);
    ok = ok && *out_error() && out_lost();
    broken = 0, ok = ok && out_follow() && !*out_error();
    broken = 1;
    for (int i = 0; ok && i < 100 && !*out_error(); ++i) usleep(20000);
    ok = ok && *out_error() && !out_lost();
    out_stop(), broken = 0;
    printf("%s output: fails, asked for again, fails again: %s\n", ok ? "ok  " : "FAIL", *out_error() ? out_error() : "not said"), bad |= !ok;

    /* one that doesn't open: Return ends the wait, and the run; the volume that came meanwhile is kept */
    struct sockaddr_un addr = { .sun_family = AF_UNIX };
    snprintf(addr.sun_path, sizeof addr.sun_path, "%s/q2-ear-lab.input.sock", tmp_dir);
    snprintf(pod_answer, sizeof pod_answer, "nosuch 40\n"), snprintf(device, sizeof device, "nosuch");
    int sock = socket(AF_UNIX, SOCK_DGRAM, 0);
    event_t event;
    ok = screen_listen() && sendto(sock, "v 41 41", 7, 0, (struct sockaddr *)&addr, sizeof addr) == 7 &&
         sendto(sock, "k u 170", 7, 0, (struct sockaddr *)&addr, sizeof addr) == 7;
    long long from = mono_ms();
    ok = ok && !out_start(sides) && run_quit;
    int ms = (int)(mono_ms() - from);
    ok = ok && ms < 1500 && screen_wait(0, &event) && event.kind == 'v' && event.a == 41;
    printf("%s output that doesn't open: Return leaves in %d ms\n", ok ? "ok  " : "FAIL", ms), bad |= !ok;

    /* a key's release to be left out is, through its repeats; one that got lost doesn't cost the next press */
    static const struct { int wait; const char *msg; int heard; } KEYS[] = {
        { 0, "k d 218", 0 }, { 300, "k d 218", 0 }, { 50, "k u 218", 0 }, { 0, "k d 218", 0 }, { 0, "k u 218", 1 },
        { -1, "k d 218", 0 }, { 1200, "k d 218", 0 }, { 100, "k u 218", 1 } };
    screen_ignore(218), ok = 1;
    for (size_t i = 0; i < sizeof KEYS / sizeof *KEYS; ++i) {
        if (KEYS[i].wait < 0) screen_ignore(218);
        else usleep((unsigned)KEYS[i].wait * 1000);
        ok &= sendto(sock, KEYS[i].msg, 7, 0, (struct sockaddr *)&addr, sizeof addr) == 7;
        int heard = screen_wait(100, &event) && event.act == 'u';
        ok &= heard == KEYS[i].heard;
    }
    printf("%s a key's release left out, and a lost one\n", ok ? "ok  " : "FAIL"), bad |= !ok;
    close(sock), unlink(addr.sun_path), unlink(other);
    pod_on = 0, run_quit = 0, pthread_join(thread, 0);
    snprintf(device, sizeof device, "file:FILE=%s,FORMAT=raw", out), gain_level = -1;
    return bad;
}

static int output(const char *out) {
    int bad = switched(out, "q2mono", 0, 4, 0.25, 0.5) | switched(out, "q2mono", 1, 4, 0.375, 0.375);
    bad |= switched(out, "q2mono", 2, 4, 0.25, 0.25) | switched(out, "q2mono", 3, 4, 0.5, 0.5);
    bad |= switched(out, "q2swap", 1, 4, 0.5, 0.25) | switched(out, "q2mono", 1, 0, 0.25, 0.5);
    bad |= soft_volume(out);
    bad |= follows(out);
    return bad | stalled(out);
}

/* the seconds of sound, or of silence, from frame *at on; *at moved past them */
static double stretch(const short *pcm, size_t frames, size_t *at, int sound) {
    size_t from = *at;
    for (; *at + 480 <= frames; *at += 480) {
        int loud = 0;
        for (size_t i = *at; i < *at + 480; ++i) loud |= abs(pcm[2 * i]) > 1000;
        if (loud != sound) break;
    }
    return (double)(*at - from) / PREVIEW_RATE;
}

/* ---- EQ preview off: as loud as it was with it, whatever loud_change made of it ---- */

static int fairly(const char *out, const char *song) {
    static short pcm[2 * PREVIEW_RATE * 60];
    double values[SLIDERS] = { 0, 0, 0, 0, 40 }; /* Vocals: 5 dB at 650 Hz, 4 at the tone's 1 kHz */
    calib_t none = { 0 };
    chain_t chain;
    double louder = profile_chain(&none, values, PREVIEW_RATE, 44100, &chain);
    unlink(out), preview_chain(&chain, louder - 3); /* a guess that is 3 dB out */
    if (!preview_start(song, (place_t){ 3, 9, 3 })) return printf("FAIL fair: didn't start: %s\n", preview_error()), 1;
    struct stat st = { 0 }; /* how far it is, however fast this machine is: 5 s with the EQ, then 2 s without */
    for (int i = 0; i < 1000 && st.st_size < 4 * PREVIEW_RATE * 5; ++i) usleep(5000), stat(out, &st);
    preview_bypass(1);
    off_t from = st.st_size;
    for (int i = 0; i < 1000 && st.st_size < from + 4 * PREVIEW_RATE * 2; ++i) usleep(5000), stat(out, &st);
    preview_stop(), preview_bypass(0);
    FILE *file = fopen(out, "rb");
    size_t frames = file ? fread(pcm, 4, PREVIEW_RATE * 60, file) : 0, first = OUT_LEAD * OUT_PERIOD + 4800, at;
    if (file) fclose(file);
    double on = rms_db(pcm, (int)first, (int)first + 4800), flat = 0;
    for (at = first; at + 4800 < frames && rms_db(pcm, (int)at, (int)at + 4800) > -60;) at += 4800;
    /* a stretch well before the silence at the end: the fade out can reach into the two before it */
    if (at >= first + 5 * 4800) flat = rms_db(pcm, (int)at - 4 * 4800, (int)at - 3 * 4800);
    int ok = at < frames && fabs(flat - on) < 0.1;
    printf("%s EQ preview off: %.2f dB, with it %.2f\n", ok ? "ok  " : "FAIL", flat, on);
    return !ok;
}

/* ---- A damaged card: bytes bad_from to bad_to of the song can't be read ---- */

static const char *volatile bad_song; /* its name, 0 none */
static long bad_from, bad_to;
/* FFmpeg's reads come here too: the program's own symbol goes before libc's */
ssize_t read(int fd, void *into, size_t len) {
    if (bad_song && fd > 2) {
        char link[64], path[PATH_N];
        snprintf(link, sizeof link, "/proc/self/fd/%d", fd);
        ssize_t got = readlink(link, path, sizeof path - 1);
        long at = lseek(fd, 0, SEEK_CUR);
        path[got > 0 ? got : 0] = 0;
        if (strstr(path, bad_song) && at < bad_to && at + (long)len > bad_from) {
            if (at >= bad_from) return errno = EIO, -1;
            len = (size_t)(bad_from - at);
        }
    }
    return syscall(SYS_read, fd, into, len);
}

/* The song's tone lasts from 3 s to 9 s, and the part from FROM to TO of the file, in its middle, can't be read:
 * from 4 s on, the tone before it and the tone after it, before the 3 s of silence it starts again with. */
static int damaged(const char *out, const char *song, double from, double to, double want) {
    static short pcm[2 * PREVIEW_RATE * 60];
    struct stat st;
    chain_t chain = { .n = 0, .g = 1 };
    if (stat(song, &st)) return printf("FAIL damaged %s: not there\n", song), 1;
    unlink(out), preview_chain(&chain, 0);
    bad_from = (long)(from * (double)st.st_size), bad_to = (long)(to * (double)st.st_size), bad_song = song;
    if (!preview_start(song, (place_t){ 0, 0, 4 })) return printf("FAIL damaged %s: didn't start: %s\n", song, preview_error()), 1;
    sleep(1);
    preview_stop(), bad_song = 0;
    FILE *file = fopen(out, "rb");
    size_t frames = file ? fread(pcm, 4, PREVIEW_RATE * 60, file) : 0, at = OUT_LEAD * OUT_PERIOD;
    if (file) fclose(file);
    double tone = 0, quiet = 0;
    int peak = 0; /* the tone's is 8230: read from the middle of a sample it would be noise, up to full scale */
    for (size_t i = 0; i < frames; ++i) peak = abs(pcm[2 * i]) > peak ? abs(pcm[2 * i]) : peak;
    while (quiet < 1 && at + 480 <= frames) {
        double some = stretch(pcm, frames, &at, 1);
        tone += some, quiet = stretch(pcm, frames, &at, 0);
    }
    int ok = quiet >= 1 && tone > want && tone < 5 && peak < 12000;
    printf("%s damaged %s: %.2f s of tone before it starts again (want over %.1f), peak %d%s\n", ok ? "ok  " : "FAIL", song, tone, want, peak, preview_error());
    return !ok;
}

/* a clip comes from random places of a song with a bad part in them: some decode, and those that
 * don't are told from a song that can't be played at all */
static int damaged_clip(const char *song) {
    struct stat st;
    volatile sig_atomic_t stop = 0;
    unsigned seed = 1;
    char why[96];
    int got[3] = { 0 };
    if (stat(song, &st)) return printf("FAIL damaged %s: not there\n", song), 1;
    bad_from = st.st_size * 30 / 100, bad_to = st.st_size * 34 / 100, bad_song = song;
    for (int i = 0; i < 12; ++i) {
        excerpt_t ex;
        ++got[1 + excerpt_load(song, 0, 0, &seed, &ex, &stop, why, sizeof why)];
        excerpt_free(&ex);
    }
    bad_song = 0;
    int ok = got[0] && got[2] && !got[1];
    printf("%s damaged %s: of 12 clips %d decoded, %d were at the damage\n", ok ? "ok  " : "FAIL", song, got[2], got[0]);
    return !ok;
}

/* ---- A slow card: the song is a pipe, which gives it as late as each check needs ---- */

#define SLOW_S 2 /* a 1 kHz tone at -12 dBFS from its first sample on, as WAV */
static struct { const char *pipe; int wait_ms, step, step_ms; } slow;

static void *slow_card(void *arg) {
    static unsigned char wav[44 + 4 * PREVIEW_RATE * SLOW_S];
    const unsigned head[] = { 0x46464952, sizeof wav - 8, 0x45564157, 0x20746d66, 16, 0x20001, PREVIEW_RATE,
                              4 * PREVIEW_RATE, 0x100004, 0x61746164, sizeof wav - 44 };
    memcpy(wav, head, sizeof head);
    for (int i = 0; i < PREVIEW_RATE * SLOW_S; ++i) {
        short sample = (short)(0.2511886 * 32767 * sin(2 * M_PI * i / 48)), both[2] = { sample, sample };
        memcpy(wav + 44 + 4 * i, both, 4);
    }
    int fd = open(slow.pipe, O_WRONLY);
    usleep((useconds_t)slow.wait_ms * 1000);
    for (size_t at = 0; at < sizeof wav;) {
        size_t some = slow.step && sizeof wav - at > (size_t)slow.step ? (size_t)slow.step : sizeof wav - at;
        ssize_t put = write(fd, wav + at, some);
        if (put <= 0) break; /* the reader left */
        at += (size_t)put;
        if (slow.step) usleep((useconds_t)slow.step_ms * 1000);
    }
    close(fd);
    return arg;
}

static pthread_t slow_begin(const char *path, int wait_ms, int step, int step_ms) {
    pthread_t thread;
    unlink(path), mkfifo(path, 0600);
    slow.pipe = path, slow.wait_ms = wait_ms, slow.step = step, slow.step_ms = step_ms;
    pthread_create(&thread, 0, slow_card, 0);
    return thread;
}

static volatile sig_atomic_t gone;
static void *leave(void *arg) {
    usleep(300000), gone = 1;
    return arg;
}

static int slow_checks(const char *out) {
    static short pcm[2 * PREVIEW_RATE * 10];
    char pipe[PATH_N], why[96];
    chain_t chain = { .n = 0, .g = 1 };
    snprintf(pipe, sizeof pipe, "%s.pipe", out);
    signal(SIGPIPE, SIG_IGN);

    /* its first sound comes after blocks of silence: faded in, and faded out where it ends */
    unlink(out);
    pthread_t card = slow_begin(pipe, 700, 0, 0);
    preview_chain(&chain, 0);
    if (!preview_start(pipe, (place_t){ 0 })) return printf("FAIL slow: didn't start: %s\n", preview_error()), 1;
    sleep(2);
    preview_stop(), pthread_join(card, 0);
    FILE *file = fopen(out, "rb");
    size_t frames = file ? fread(pcm, 4, PREVIEW_RATE * 10, file) : 0, from = 0, to;
    if (file) fclose(file);
    while (from < frames && !pcm[2 * from]) ++from;
    for (to = from; to < frames && to < from + PREVIEW_RATE * SLOW_S; ++to) {} /* the song, less its last fade */
    while (to > from && !pcm[2 * to - 2]) --to;
    int first = 0, last = 0, peak = 0;
    for (size_t i = from; i < from + 48 && i < to; ++i) first = abs(pcm[2 * i]) > first ? abs(pcm[2 * i]) : first;
    for (size_t i = to > from + 24 ? to - 24 : from; i < to; ++i) last = abs(pcm[2 * i]) > last ? abs(pcm[2 * i]) : last;
    for (size_t i = from; i < to; ++i) peak = abs(pcm[2 * i]) > peak ? abs(pcm[2 * i]) : peak;
    int ok = peak > 8000 && first < peak / 8 && last < peak / 8 && from >= OUT_LEAD * OUT_PERIOD + 2048;
    printf("%s slow card: silence for %zu frames, then the first ms up to %d of %d, the last half up to %d\n", ok ? "ok  " : "FAIL", from, first, peak, last);
    int bad = !ok;

    /* left while it still opens */
    card = slow_begin(pipe, 0, 16, 20);
    if (!preview_start(pipe, (place_t){ 0 })) return printf("FAIL slow: didn't start: %s\n", preview_error()), 1;
    usleep(300000);
    long long start = mono_ms();
    preview_stop();
    int took = (int)(mono_ms() - start);
    pthread_join(card, 0);
    ok = took < 600 && !*preview_error();
    printf("%s slow card: left while the song opens, in %d ms%s\n", ok ? "ok  " : "FAIL", took, preview_error()), bad |= !ok;

    pthread_t leaver;
    unsigned seed = 1;
    excerpt_t ex;
    card = slow_begin(pipe, 0, 16, 20);
    pthread_create(&leaver, 0, leave, 0);
    start = mono_ms();
    ok = !excerpt_load(pipe, 0, 0, &seed, &ex, &gone, why, sizeof why);
    took = (int)(mono_ms() - start);
    pthread_join(card, 0), pthread_join(leaver, 0), unlink(pipe);
    ok &= took < 700;
    printf("%s slow card: left while a clip loads, in %d ms (%s)\n", ok ? "ok  " : "FAIL", took, why);
    return bad | !ok;
}

static int loops(const char *out, const char *song) {
    /* the tone lasts from 3 s to 9 s, or to end_s: first what is left of it, then silence, then all of it */
    static const struct { place_t at; double left, silent, tone; } CASE[] = {
        { { 0, 5, 4.5 }, 0.5, 3, 2 }, { { 2, 4, 3.8 }, 0.2, 1, 1 }, { { 0, 0, 8.5 }, 0.5, 3, 6 },
        { { 0, 4, 4 }, 0, 3, 1 },     { { 1, 4, 6 }, 0, 2, 1 },     { { 0, 0, 9 }, 0, 3, 6 } };
    static short pcm[2 * PREVIEW_RATE * 60];
    int bad = 0;
    for (size_t i = 0; i < sizeof CASE / sizeof *CASE; ++i) {
        chain_t chain = { .n = 0, .g = 1 };
        unlink(out);
        preview_chain(&chain, 0);
        if (!preview_start(song, CASE[i].at)) return printf("FAIL loop: didn't start: %s\n", preview_error()), 1;
        sleep(1);
        preview_stop();
        FILE *file = fopen(out, "rb");
        size_t frames = file ? fread(pcm, 4, PREVIEW_RATE * 60, file) : 0, at = OUT_LEAD * OUT_PERIOD;
        if (file) fclose(file);
        double left = stretch(pcm, frames, &at, 1), silent = stretch(pcm, frames, &at, 0);
        double tone = stretch(pcm, frames, &at, 1);
        double late = 0.02; /* a track's end isn't at the end of the decoder's frame it is in, 0.1 s of FLAC */
        int ok = left > CASE[i].left - 0.02 && left < CASE[i].left + late && fabs(silent - CASE[i].silent) < 0.05 &&
                 ((tone > CASE[i].tone - 0.02 && tone < CASE[i].tone + late) ||
                  (at + 2 * 4800 > frames && tone > 0.1 && tone < CASE[i].tone));
        printf("%s loop %g to %g s from %g: tone %.2f s, silence %.2f, tone %.2f (want %g, %g, %g)%s\n", ok ? "ok  " : "FAIL",
               CASE[i].at.start_s, CASE[i].at.end_s, CASE[i].at.at_s, left, silent, tone, CASE[i].left, CASE[i].silent, CASE[i].tone, preview_error());
        bad |= !ok;
    }
    return bad;
}

/* 1 when the headphones were never on in ms */
static int silent_for(int ms) {
    int heard = 0;
    for (long long end = mono_ms() + ms; mono_ms() < end; usleep(2000)) heard |= dac_heard();
    return !heard;
}

static int jack(const char *out) {
    pthread_t thread;
    int bad = 0, ok;
    jack_file = out, snprintf(pod_answer, sizeof pod_answer, "plughw:0,0\n");
    pod_on = pod_readies = 1, pthread_create(&thread, 0, pod, 0);

    ok = sound_take() && silent_for(500);
    printf("%s jack: silent from Pod's answer, while a song loads\n", ok ? "ok  " : "FAIL"), bad |= !ok;

    ok = out_start(sides) && !set_up_heard;
    printf("%s jack: muted as the output is set up\n", ok ? "ok  " : "FAIL"), bad |= !ok;
    usleep(250000), ok = dac_heard();
    printf("%s jack: heard once it plays\n", ok ? "ok  " : "FAIL"), bad |= !ok;
    out_stop(), ok = dac_muted && !closed_heard && closed_after >= 95 && closed_blocks > 1;
    printf("%s jack: muted before it is closed, by %d ms, %d blocks played meanwhile\n", ok ? "ok  " : "FAIL", closed_after, closed_blocks), bad |= !ok;
    ok = silent_for(300);
    printf("%s jack: and stays muted\n", ok ? "ok  " : "FAIL"), bad |= !ok;

    /* left within the 100 ms the unmute takes: it never comes through */
    ok = out_start(sides), out_stop(), ok = ok && !closed_heard && silent_for(300);
    printf("%s jack: closed as soon as it opened: never heard\n", ok ? "ok  " : "FAIL"), bad |= !ok;

    /* the other jack's plug, in while a song loads: the driver unmutes by itself */
    dac_mute(0), usleep(150000);
    ok = dac_heard() && out_start(sides) && !set_up_heard;
    usleep(250000), ok = ok && dac_heard(), out_stop();
    printf("%s jack: unmuted meanwhile: muted again before the output is set up\n", ok ? "ok  " : "FAIL"), bad |= !ok;

    /* a DAC that can't be reached is in the log, and the sound goes on */
    char log[PATH_N];
    snprintf(log, sizeof log, "%s/ear-lab.log", app_dir);
    dac_refuses = 1, ok = out_start(sides), out_stop(), dac_refuses = 0;
    char *text = file_get(log, 0);
    ok = ok && text && strstr(text, "output: the DAC: Permission denied"), free(text);
    printf("%s jack: a DAC that refuses is logged\n", ok ? "ok  " : "FAIL"), bad |= !ok;

    /* Bluetooth: the DAC isn't ours to touch */
    snprintf(pod_answer, sizeof pod_answer, "plug:bluealsa 40\n"), pod_readies = 0, dac_calls = 0;
    ok = sound_take() && !dac_calls;
    printf("%s jack: left alone on Bluetooth\n", ok ? "ok  " : "FAIL"), bad |= !ok;
    pod_on = 0, pthread_join(thread, 0);
    return bad;
}

int main(int argc, char **argv) {
    double values[SLIDERS] = { 0 };
    if (argc == 4 && !strcmp(argv[3], "loop")) {
        paths_init("build");
        snprintf(device, sizeof device, "file:FILE=%s,FORMAT=raw", argv[1]);
        taken = 1, gain_level = -1;
        return loops(argv[1], argv[2]);
    }
    if (argc == 4 && !strcmp(argv[3], "fair")) {
        paths_init("build");
        snprintf(device, sizeof device, "file:FILE=%s,FORMAT=raw", argv[1]);
        taken = 1, gain_level = -1;
        return fairly(argv[1], argv[2]);
    }
    if (argc == 4 && !strcmp(argv[3], "clip")) return paths_init("build"), damaged_clip(argv[2]);
    if (argc == 7 && !strcmp(argv[3], "damaged")) {
        paths_init("build");
        snprintf(device, sizeof device, "file:FILE=%s,FORMAT=raw", argv[1]);
        taken = 1, gain_level = -1;
        return damaged(argv[1], argv[2], atof(argv[4]), atof(argv[5]), atof(argv[6]));
    }
    if (argc == 3 && !strcmp(argv[2], "slow")) {
        paths_init("build");
        snprintf(device, sizeof device, "file:FILE=%s,FORMAT=raw", argv[1]);
        taken = 1, gain_level = -1;
        setvbuf(stdout, 0, _IOLBF, 0); /* what is known already, should one hang */
        return slow_checks(argv[1]);
    }
    if (argc == 3 && !strcmp(argv[2], "tones")) {
        paths_init("build");
        unlink(argv[1]);
        snprintf(device, sizeof device, "file:FILE=%s,FORMAT=raw", argv[1]);
        taken = 1, gain_level = -1;
        int bad = tones(argv[1]); /* first: the other leaves a volume set */
        return volume_kept(argv[1]) | bad;
    }
    if (argc == 3 && !strcmp(argv[2], "output")) {
        char tmp[] = "build/output.XXXXXX"; /* the switch files' folder */
        if (!mkdtemp(tmp)) return perror("mkdtemp"), 1;
        paths_init("build"), snprintf(tmp_dir, sizeof tmp_dir, "%s", tmp);
        setvbuf(stdout, 0, _IOLBF, 0); /* what is known already, should it crash */
        snprintf(device, sizeof device, "file:FILE=%s,FORMAT=raw", argv[1]);
        taken = 1, gain_level = -1;
        int bad = output(argv[1]);
        rmdir(tmp), fflush(stdout), _exit(bad); /* the stalled output's thread never ends */
    }
    if (argc == 3 && !strcmp(argv[2], "jack")) {
        char tmp[] = "build/jack.XXXXXX"; /* the handover's folder, and a log of its own */
        if (!mkdtemp(tmp)) return perror("mkdtemp"), 1;
        paths_init(tmp), snprintf(tmp_dir, sizeof tmp_dir, "%s", tmp);
        setvbuf(stdout, 0, _IOLBF, 0);
        int bad = jack(argv[1]);
        char log[PATH_N];
        snprintf(log, sizeof log, "%s/ear-lab.log", tmp), unlink(log), rmdir(tmp);
        return bad;
    }
    if (argc < 5) return fprintf(stderr, "usage: q2_preview OUT.raw SONG START_S TONE_DB [key=step ...]\n"), 2;
    for (int arg = 5; arg < argc; ++arg)
        for (int i = 0; i < SLIDERS; ++i)
            if (!strncmp(argv[arg], SLIDER[i].key, strlen(SLIDER[i].key)) && argv[arg][strlen(SLIDER[i].key)] == '=')
                values[i] = slider_clamp(atof(argv[arg] + strlen(SLIDER[i].key) + 1));
    paths_init("build"); /* the log: build/ear-lab.log */
    unlink(argv[1]);
    snprintf(device, sizeof device, "file:FILE=%s,FORMAT=raw", argv[1]); /* as Q2 Pod's answer */
    taken = 1, gain_level = -1;

    preset_t kept = { 0 }, plain = { 0 };
    chain_t chain;
    tuning_bands(values, &kept, 1), tuning_bands(values, &plain, 0);
    chain_make(&kept, PREVIEW_RATE, preset_auto_preamp(&kept, PREVIEW_RATE), &chain);
    preview_chain(&chain, 0);
    if (!preview_start(argv[2], (place_t){ atof(argv[3]), 0, atof(argv[3]) })) return printf("FAIL %s: didn't start: %s\n", argv[2], preview_error()), 1;
    sleep(2);
    struct mallinfo mi = mallinfo(); /* the heap while the song plays: a leak grows it per frame */
    double heap_mb = ((double)mi.uordblks + mi.hblkhd) / (1 << 20);
    preview_stop();
    if (*preview_error()) return printf("FAIL %s: %s\n", argv[2], preview_error()), 1;

    FILE *file = fopen(argv[1], "rb");
    static short pcm[2 * PREVIEW_RATE * 60];
    if (file) fseek(file, 4 * OUT_LEAD * OUT_PERIOD, SEEK_SET);
    size_t frames = file ? fread(pcm, 4, PREVIEW_RATE * 60, file) : 0; /* frames */
    if (file) fclose(file);
    /* the stop fades out and then writes silence while it waits: up to the last block with sound,
     * less the fade */
    for (int quiet = 1; quiet && frames >= 1024; frames -= quiet ? 1024 : 0)
        for (size_t i = frames - 1024; i < frames && quiet; ++i) quiet = !pcm[2 * i];
    frames = frames > 2048 ? frames - 2048 : 0;
    if (frames < PREVIEW_RATE / 2) return printf("FAIL %s: %zu frames out\n", argv[2], frames), 1;
    /* the tone from the first block on (the seek put it there), its level by RMS past the
     * filters' settling, and no silent block among them (the output never ran ahead) */
    double sum = 0;
    int silent = 0;
    for (size_t block = 0; block + 1024 <= frames; block += 1024) {
        double energy = 0;
        for (size_t i = block; i < block + 1024; ++i) energy += (double)pcm[2 * i] * pcm[2 * i];
        silent += energy < 1;
    }
    for (size_t i = frames / 4; i < frames; ++i)
        sum += (double)pcm[2 * i] * pcm[2 * i] + (double)pcm[2 * i + 1] * pcm[2 * i + 1];
    double got = 10 * log10(sum / (2 * (double)(frames - frames / 4)) * 2) - 20 * log10(32767);
    double want = atof(argv[4]) + preset_db(&plain, 1000, PREVIEW_RATE) + preset_auto_preamp(&plain, PREVIEW_RATE);
    int cycles = 0, up = 0; /* the tone's full swings: off by 70 Hz if 48 kHz plays as 44.1 */
    for (size_t i = 0; i < frames; ++i)
        if (up ? pcm[2 * i] < -1000 : pcm[2 * i] > 1000) cycles += up = !up;
    double hz = cycles * (double)PREVIEW_RATE / (double)frames;
    int rate = strstr(argv[2], "96") ? 96000 : 44100;
    int ok = fabs(got - want) < 0.2 && fabs(hz - 1000) < 20 && !silent && heap_mb < 8;
    if (preview_rate() != rate && !strstr(argv[2], "rate")) ok = 0, printf("its rate: %d, want %d\n", preview_rate(), rate);
    printf("%s %s from %s s: %zu frames, tone %.0f Hz, %.2f dB, want %.2f, %d silent blocks, heap %.1f MB\n",
           ok ? "ok  " : "FAIL", argv[2], argv[3], frames, hz, got, want, silent, heap_mb);
    return !ok;
}
