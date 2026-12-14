/* Adapted from q2-attune v1.2.0 (src/sound.c). */
/* The output (sound.h): one thread that runs ab_block (ab.c) a block at a time over the excerpt in
 * memory and writes it to ALSA as S16. The output's handling is Attune's, from q2-groovebox's
 * audio.c (GPL-3.0), which follows q2-pod's q2video: "usb" is the USB DAC's card in
 * /proc/asound/cards; hciplayer lets go of the PCM, muting the DAC, a moment after the take, so the
 * open is retried, and on the jack the DAC is unmuted after it and muted again at the end; Mono
 * Audio and Swap L/R are Q2 Pod's /tmp/q2mono and /tmp/q2swap. alsa-lib 1.1 deadlocks unless
 * LIBASOUND_THREAD_SAFE=0, and the MIPS FPU traps on denormals, so the thread flushes them. */
#include "sound.h"
#include "earlab.h"
#include "pcmwrite.h"
#include <alsa/asoundlib.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#define PERIOD 1024 /* frames an output block: 21 ms, the A/B switch's fade */
#define DAC "/dev/shanling_dac"
#define DAC_PCM 0xc0044d1bu
#define DAC_MUTE 0xc0044d1fu

/* The device and gain handover.c was given */
extern char device[64];
extern int taken, gain_level;

static snd_pcm_t *pcm;
static int jack;
static pthread_t out_th;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static ab_t ab;
static ab_cfg_t cfg_next;
static volatile int running, cfg_new, side, on, restarts;
static volatile unsigned underruns, clips;
static volatile float gain = 1;
static char error[96];
static int open_err; /* pcm_open's last failure, so the screen can say what to do about a busy output */

static void flush_denormals(void) {
#if defined(__mips__)
    unsigned fcsr; /* FS, bit 24 */
    __asm__ volatile("cfc1 %0, $31" : "=r"(fcsr));
    fcsr |= 1u << 24;
    __asm__ volatile("ctc1 %0, $31" : : "r"(fcsr));
#endif
}

static void dac_set(unsigned long req, int v) {
    int fd = open(DAC, O_RDWR | O_CLOEXEC);
    if (fd < 0) return;
    ioctl(fd, req, &v);
    close(fd);
}

static const char *usb_device(char *out) {
    char *cards = file_get("/proc/asound/cards", 0), *u = cards ? strstr(cards, ": USB-Audio - ") : 0;
    if (!u) return free(cards), "plughw:1,0";
    while (u > cards && u[-1] != '\n') --u;
    snprintf(out, 16, "plughw:%d,0", atoi(u));
    free(cards);
    return out;
}

/* Q2 Pod's int switch file, read where it is: 0 until it exists */
static volatile int *flag_map(const char *name) {
    char path[PATH_N];
    snprintf(path, sizeof path, "%s/%s", tmp_dir, name);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;
    void *p = mmap(0, sizeof(int), PROT_READ, MAP_SHARED, fd, 0);
    close(fd);
    return p == MAP_FAILED ? 0 : p;
}

static long alsa_writei(void *p, const short *lr, unsigned long frames) { return snd_pcm_writei(p, lr, frames); }
static int alsa_recover(void *p, int err) { return snd_pcm_recover(p, err, 1); }

static void *out_thread(void *arg) {
    (void)arg;
    static float lr[2 * PERIOD];
    static short s16[2 * PERIOD];
    flush_denormals();
    struct sched_param sp = { .sched_priority = 40 }; /* under the kernel's IRQ threads (50) */
    pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
    volatile int *mono = 0, *swap = 0;
    int restarts_seen = 0;
    for (unsigned n = 0; running; ++n) {
        if (!(n % 50)) {
            if (!mono) mono = flag_map("q2mono");
            if (!swap) swap = flag_map("q2swap");
        }
        ab_cfg_t c, *cp = 0;
        if (cfg_new) {
            pthread_mutex_lock(&lock);
            c = cfg_next, cfg_new = 0, cp = &c;
            pthread_mutex_unlock(&lock);
        }
        int r = restarts != restarts_seen;
        restarts_seen = restarts;
        ab_block(&ab, cp, side, on, r, lr, PERIOD);
        float g = gain * 32767;
        unsigned clipped = 0;
        for (int i = 0; i < PERIOD; ++i) {
            float l = lr[2 * i] * g, rr = lr[2 * i + 1] * g;
            if (mono && *mono > 0) l = rr = (l + rr) / 2;
            if (swap && *swap > 0) {
                float t = l;
                l = rr, rr = t;
            }
            clipped += (l > 32767 || l < -32768) + (rr > 32767 || rr < -32768);
            s16[2 * i] = (short)(l > 32767 ? 32767 : l < -32768 ? -32768 : lrintf(l));
            s16[2 * i + 1] = (short)(rr > 32767 ? 32767 : rr < -32768 ? -32768 : lrintf(rr));
        }
        clips += clipped;
        unsigned u = 0;
        int err = pcm_write_all(pcm, s16, PERIOD, alsa_writei, alsa_recover, &u);
        underruns += u;
        if (err) {
            snprintf(error, sizeof error, "The output stopped");
            LOG("output: ALSA: %s", snd_strerror(err));
            break;
        }
    }
    return 0;
}

/* Who holds a busy "plughw:C,D", for the log: its stream's state and owner from /proc/asound, which
 * any user may read, and the owner's command line. */
static void pcm_holder(const char *dev) {
    int card = 0, d = 0;
    char path[96], *st, *cmd = 0;
    if (sscanf(dev, "plughw:%d,%d", &card, &d) != 2) return;
    snprintf(path, sizeof path, "/proc/asound/card%d/pcm%dp/sub0/status", card, d);
    if (!(st = file_get(path, 0))) return LOG("output: %s: no %s", dev, path);
    char *own = strstr(st, "owner_pid"), *state = strstr(st, "state:");
    int pid = own ? atoi(strchr(own, ':') ? strchr(own, ':') + 1 : own) : 0;
    if (pid > 0) {
        size_t n = 0;
        snprintf(path, sizeof path, "/proc/%d/cmdline", pid);
        if ((cmd = file_get(path, &n)))
            for (size_t i = 0; i + 1 < n; ++i)
                if (!cmd[i]) cmd[i] = ' ';
    }
    LOG("output: %s is held: %.*s, owner pid %d (%s)", dev, state ? (int)strcspn(state, "\n") : 6,
        state ? state : "state?", pid, cmd && *cmd ? cmd : "unknown");
    free(st), free(cmd);
}

static int pcm_open(void) {
    char usb[16];
    const char *dev = strcmp(device, "usb") ? device : usb_device(usb);
    int err = 0;
    jack = !strcmp(dev, "plughw:0,0");
    setenv("LIBASOUND_THREAD_SAFE", "0", 1);
    for (int i = 0; i < (jack ? 20 : 50) && (err = snd_pcm_open(&pcm, dev, SND_PCM_STREAM_PLAYBACK, 0)); ++i)
        pcm = 0, usleep(100000);
    open_err = err;
    if (err) return LOG("output: can't open %s: %s", dev, snd_strerror(err)), err == -EBUSY ? pcm_holder(dev) : (void)0, 0;
    for (int i = 0; (err = snd_pcm_set_params(pcm, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED,
                                              2, AB_RATE, 1, 4 * PERIOD * 1000000ll / AB_RATE)) ==
                        -EBUSY &&
                    !jack && i < 50;
         ++i)
        usleep(100000);
    if (err) return LOG("output: can't set up %s: %s", dev, snd_strerror(err)), snd_pcm_close(pcm), pcm = 0, 0;
    if (jack) dac_set(DAC_PCM, 0), dac_set(DAC_MUTE, 0);
    LOG("output: output %s", dev);
    return 1;
}

int play_start(const short *lr, int loop, const ab_cfg_t *cfg) {
    if (running || !taken) return 0;
    *error = 0, side = 0, on = 1, cfg_new = 0, restarts = 0, underruns = clips = 0;
    ab_init(&ab, lr, loop, cfg);
    play_gain(gain_level);
    /* busy: Q2 Pod's player still holds it, as after a queue played to its end; playing and pausing
     * a song lets it go (q2-pod's take stops a finished queue without freeing the output) */
    if (!pcm_open())
        return snprintf(error, sizeof error, "%s",
                        open_err == -EBUSY ? "The output is busy: play and pause a song, then try again"
                                           : "Can't open the output"),
               0;
    running = 1;
    if (pthread_create(&out_th, 0, out_thread, 0)) return running = 0, play_stop(), 0;
    return 1;
}

void play_stop(void) {
    if (running) {
        on = 0;
        usleep(2 * PERIOD * 1000000 / AB_RATE + 20000); /* the fade out, and its block written */
        running = 0;
        pthread_join(out_th, 0);
    }
    if (pcm) {
        snd_pcm_drop(pcm), snd_pcm_close(pcm), pcm = 0;
        if (jack) dac_set(DAC_MUTE, 1); /* as q2video's end: quiet till Q2 Pod takes it */
    }
}

void play_config(const ab_cfg_t *c) {
    pthread_mutex_lock(&lock);
    cfg_next = *c, cfg_new = 1;
    pthread_mutex_unlock(&lock);
}

void play_side(int b) { side = b; }
void play_pause(int p) { on = !p; }
void play_restart(void) { ++restarts; }
void play_gain(int level) { gain = level < 0 ? 1 : bt_gain(level); }
const char *play_error(void) { return error; }
unsigned play_underruns(void) { return underruns; }
unsigned play_clips(void) { return clips; }
