/* Adapted from q2-attune v1.2.0 (src/sound.c). */
/* The shared output (output.h). Its handling is Attune's, from q2-groovebox's audio.c (GPL-3.0),
 * which follows q2-pod's q2video: "usb" is the USB DAC's card in /proc/asound/cards; hciplayer lets
 * go of the PCM, muting the DAC, a moment after the take, so the open is retried, and on the jack
 * the DAC is unmuted after it and muted again before the end; Mono Audio and Swap L/R are Q2 Pod's
 * /tmp/q2mono and /tmp/q2swap. alsa-lib 1.1 deadlocks unless LIBASOUND_THREAD_SAFE=0. */
#include "output.h"
#include "earlab.h"
#include "fpu.h"
#include "pcmwrite.h"
#include "run.h"
#include "screen.h"
#include "sound.h"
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
#include <sys/stat.h>
#include <unistd.h>

#define DAC "/dev/shanling_dac"
#define DAC_PCM 0xc0044d1bu
#define DAC_MUTE 0xc0044d1fu
#define DAC_MUTE_MS 100 /* between a mute and what would pop, as the DAC's driver has it */
/* The device and gain handover.c was given */
extern char device[64];
extern int taken, gain_level;

static snd_pcm_t *pcm;
static int jack;
static pthread_t out_th;
static out_fill_fn fill_next;
static volatile int running;
static volatile unsigned underruns, clips;
static volatile float gain = 1;
static const char *volatile error = ""; /* fixed texts, so that neither thread sees half of one */
static volatile int delay_ms; /* what the output holds after a write, its link's delay with it on Bluetooth */
static volatile unsigned beat; /* the thread's last block, in mono_ms */
#define STALL_MS 8000 /* no block for so long: the output takes no more sound (a block is 21 ms). Bluetooth
                       * losing touch for a few seconds goes on after it. */
#define STUCK_MS 2000 /* and how long a stop waits for the last one */
static int stuck; /* the thread hasn't ended: the PCM is still its own */
static volatile int moved; /* Pod's output is another one now, or this one failed: asked before the next start */
#define FOLLOW_MS 10000    /* an output that fails again this soon after it was opened again is gone */
static long long followed = -FOLLOW_MS;
static int open_err; /* pcm_open's last failure, so the screen can say what to do about a busy output */

static void dac_set(unsigned long req, int value) {
    int fd = open(DAC, O_RDWR | O_CLOEXEC);
    if (fd < 0 || ioctl(fd, req, &value) < 0) LOG("output: the DAC: %s", strerror(errno));
    if (fd >= 0) close(fd);
}

void out_hush(void) {
    if (!strcmp(device, "plughw:0,0")) dac_set(DAC_MUTE, 1);
}

static const char *usb_device(char *out) {
    char *cards = file_get("/proc/asound/cards", 0), *usb = cards ? strstr(cards, ": USB-Audio - ") : 0;
    if (!usb) return free(cards), "plughw:1,0";
    while (usb > cards && usb[-1] != '\n') --usb;
    snprintf(out, 16, "plughw:%d,0", atoi(usb));
    free(cards);
    return out;
}

/* Q2 Pod's int switch file, read where it is: 0 until it exists */
static volatile int *flag_map(const char *name) {
    char path[PATH_N];
    snprintf(path, sizeof path, "%s/%s", tmp_dir, name);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    struct stat st;
    if (fd < 0) return 0;
    if (fstat(fd, &st) || st.st_size < (off_t)sizeof(int)) return close(fd), (volatile int *)0; /* being made */
    void *map = mmap(0, sizeof(int), PROT_READ, MAP_SHARED, fd, 0);
    close(fd);
    return map == MAP_FAILED ? 0 : map;
}

static long alsa_writei(void *handle, const short *lr, unsigned long frames) { return snd_pcm_writei(handle, lr, frames); }
static int alsa_recover(void *handle, int err) { return snd_pcm_recover(handle, err, 1); }

static void *out_thread(void *arg) {
    (void)arg;
    static float lr[2 * OUT_PERIOD];
    static short s16[2 * OUT_PERIOD];
    flush_denormals();
    struct sched_param sp = { .sched_priority = 40 }; /* under the kernel's IRQ threads (50) */
    pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
    volatile int *mono = 0, *swap = 0;
    float was = gain; /* where the last block's volume ended: a change is a ramp, not a click */
    for (unsigned block = 0; running; ++block) {
        if (!(block % 50)) {
            if (!mono) mono = flag_map("q2mono");
            if (!swap) swap = flag_map("q2swap");
        }
        beat = (unsigned)mono_ms();
        if (block < OUT_LEAD) memset(lr, 0, sizeof lr);
        else fill_next(lr, OUT_PERIOD);
        float now = gain;
        unsigned clipped = 0;
        for (int i = 0; i < OUT_PERIOD; ++i) {
            float scale = (was + (now - was) * (float)(i + 1) / OUT_PERIOD) * 32767;
            float left = lr[2 * i] * scale, rr = lr[2 * i + 1] * scale;
            int mix = mono ? *mono : 0; /* Q2 Pod's Mono Audio: 1 both channels, 2 the left alone, 3 the right */
            if (mix > 0) left = rr = mix == 2 ? left : mix == 3 ? rr : (left + rr) / 2;
            if (swap && *swap > 0) {
                float swapped = left;
                left = rr, rr = swapped;
            }
            clipped += (left > 32767 || left < -32768) + (rr > 32767 || rr < -32768);
            s16[2 * i] = (short)(left > 32767 ? 32767 : left < -32768 ? -32768 : lrintf(left));
            s16[2 * i + 1] = (short)(rr > 32767 ? 32767 : rr < -32768 ? -32768 : lrintf(rr));
        }
        clips += clipped, was = now;
        unsigned missed = 0;
        int err = pcm_write_all(pcm, s16, OUT_PERIOD, alsa_writei, alsa_recover, &missed);
        underruns += missed;
        snd_pcm_sframes_t held;
        if ((block == OUT_LEAD || !(block % 50)) && !err && !snd_pcm_delay(pcm, &held) && held >= 0)
            delay_ms = (int)(held > OUT_RATE ? 1000 : held * 1000 / OUT_RATE);
        if (err) {
            error = "The sound stopped";
            LOG("output: ALSA: %s", snd_strerror(err));
            break;
        }
    }
    if (mono) munmap((void *)mono, sizeof *mono);
    if (swap) munmap((void *)swap, sizeof *swap);
    return 0;
}

/* Who holds a busy "plughw:C,D", for the log: its stream's state and owner from /proc/asound, which
 * any user may read, and the owner's command line. */
static void pcm_holder(const char *dev) {
    int card = 0, dev_no = 0;
    char path[96], *st, *cmd = 0;
    if (sscanf(dev, "plughw:%d,%d", &card, &dev_no) != 2) return;
    snprintf(path, sizeof path, "/proc/asound/card%d/pcm%dp/sub0/status", card, dev_no);
    if (!(st = file_get(path, 0))) return LOG("output: %s: no %s", dev, path);
    char *own = strstr(st, "owner_pid"), *state = strstr(st, "state:");
    int pid = own ? atoi(strchr(own, ':') ? strchr(own, ':') + 1 : own) : 0;
    if (pid > 0) {
        size_t len = 0;
        snprintf(path, sizeof path, "/proc/%d/cmdline", pid);
        if ((cmd = file_get(path, &len)))
            for (size_t i = 0; i + 1 < len; ++i)
                if (!cmd[i]) cmd[i] = ' ';
    }
    LOG("output: %s is held: %.*s, owner pid %d (%s)", dev, state ? (int)strcspn(state, "\n") : 6,
        state ? state : "state?", pid, cmd && *cmd ? cmd : "unknown");
    free(st), free(cmd);
}

/* before the next try. It can be 5 s of them, so Return leaves the run. */
static void open_wait(void) { run_quit |= screen_returned(100); }

static int pcm_open(void) {
    char usb[16];
    const char *dev = strcmp(device, "usb") ? device : usb_device(usb);
    int err = 0;
    jack = !strcmp(dev, "plughw:0,0");
    setenv("LIBASOUND_THREAD_SAFE", "0", 1);
    for (int i = 0; i < (jack ? 20 : 50) && !run_quit && (err = snd_pcm_open(&pcm, dev, SND_PCM_STREAM_PLAYBACK, 0)); ++i)
        pcm = 0, open_wait();
    if (!pcm && !err) err = -EINTR; /* the run is ending */
    open_err = err;
    if (err) return LOG("output: can't open %s: %s", dev, snd_strerror(err)), err == -EBUSY ? pcm_holder(dev) : (void)0, 0;
    out_hush(); /* setting it up resets the DAC, a loud pop when heard; and the driver unmutes when the jack changes */
    for (int i = 0; (err = snd_pcm_set_params(pcm, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED,
                                              2, OUT_RATE, 1, 4 * OUT_PERIOD * 1000000ll / OUT_RATE)) ==
                        -EBUSY &&
                    !jack && !run_quit && i < 50;
         ++i)
        open_wait();
    if (err) return LOG("output: can't set up %s: %s", dev, snd_strerror(err)), snd_pcm_close(pcm), pcm = 0, 0;
    if (jack) dac_set(DAC_PCM, 0), dac_set(DAC_MUTE, 0);
    LOG("output: output %s", dev);
    return 1;
}

int out_start(out_fill_fn fill) {
    if (stuck && !pthread_tryjoin_np(out_th, 0)) stuck = 0, out_stop(); /* it came back: closed now */
    if (running || stuck || !taken) return 0;
    char tried[sizeof device];
    int ok;
    if (moved) sound_where();
    do { /* an output that doesn't open may have just gone, and Pod be on another: then that one */
        error = "", underruns = clips = 0, fill_next = fill;
        gain = gain_level < 0 ? 1 : bt_gain(gain_level);
        snprintf(tried, sizeof tried, "%s", device);
        ok = pcm_open();
    } while (!ok && !run_quit && sound_where() && strcmp(tried, device));
    moved = !ok;
    /* busy: Q2 Pod's player still holds it, as after a queue played to its end; playing and pausing
     * a song lets it go (q2-pod's take stops a finished queue without freeing the output) */
    if (!ok)
        return error = open_err == -EBUSY ? "Something else is using the sound. Play and pause a song, then try again"
                                          : "Can't open the output",
               0;
    running = 1, delay_ms = 4 * OUT_PERIOD * 1000 / OUT_RATE, beat = (unsigned)mono_ms();
    if (pthread_create(&out_th, 0, out_thread, 0)) return running = 0, out_stop(), 0;
    return 1;
}

/* The fade is in the block after next at the latest (one computed, one waiting for room), and is heard
 * once the buffer ahead of it has played; closing sooner cuts the sound mid-level, a tick. */
void out_fade_wait(void) {
    snd_pcm_uframes_t buffer = 0, period = 0;
    if (!pcm || snd_pcm_get_params(pcm, &buffer, &period) < 0 || !buffer) buffer = 4 * OUT_PERIOD;
    if (buffer > OUT_RATE / 2) buffer = OUT_RATE / 2; /* never a stop that feels stuck */
    usleep((useconds_t)((buffer + 2 * OUT_PERIOD) * 1000 / OUT_RATE * 1000 + 20000));
}

void out_stop(void) {
    if (pcm && jack) { /* closing it stops the DAC's clock, a pop when heard: muted first, with the sound still going */
        dac_set(DAC_MUTE, 1);
        if (running) usleep(DAC_MUTE_MS * 1000);
    }
    if (running) {
        running = 0;
        /* a write can wait for ever on an output that is gone without an error, as Bluetooth out of reach */
        long long end = mono_ms() + STUCK_MS;
        while ((stuck = pthread_tryjoin_np(out_th, 0) != 0) && mono_ms() < end) usleep(5000);
        if (stuck) LOG("output: its last block hasn't ended: left till it does, or the run's end");
    }
    if (pcm && !stuck) {
        snd_pcm_drop(pcm), snd_pcm_close(pcm), pcm = 0; /* the jack stays quiet till Q2 Pod takes it */
    }
}

int out_running(void) { return running; }
int out_latency(void) { return delay_ms + OUT_PERIOD * 1000 / OUT_RATE + 1; }

int out_lost(void) {
    return running && !stuck && (moved || (*out_error() && mono_ms() - followed >= FOLLOW_MS));
}

int out_follow(void) {
    int failed = *error != 0;
    LOG("output: %s: asking Q2 Pod for the output again", failed ? "it failed" : "Q2 Pod's output changed");
    moved = 1;
    out_stop();
    int ok = out_start(fill_next);
    if (failed) followed = mono_ms();
    return ok;
}

/* Pod's output can change under a run: out_lost says so. A level for another kind of output isn't this one's: a
 * soft volume would jump to full. (Bluetooth's own is 100 while the headset keeps the volume; a USB DAC's in
 * software is always the volume shown.) */
void out_gain(int volume, int level) {
    int usb = !strcmp(device, "usb");
    if (level == OUT_JACK ? strcmp(device, "plughw:0,0") != 0 : level == OUT_DAC ? !usb : gain_level < 0 || (usb && level != volume)) {
        moved = 1;
        return;
    }
    if (level < 0) return; /* the DAC has applied it */
    gain_level = level; /* the next out_start's too: Q2 Pod says a level only when it changes */
    gain = bt_gain(level);
}
const char *out_error(void) {
    /* signed: the thread can set beat after the time is read here, and it is then a little ahead */
    if (running && !*error && (int)((unsigned)mono_ms() - beat) > STALL_MS)
        error = "The sound stopped", LOG("output: no block taken for %d ms", STALL_MS);
    return error;
}
unsigned out_underruns(void) { return underruns; }
unsigned out_clips(void) { return clips; }
const char *out_name(void) { return device; }
