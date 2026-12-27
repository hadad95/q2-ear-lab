/* The output every player shares: the device Q2 Pod handed over (handover.c), and a thread that asks
 * the player for a block at a time and writes it as S16, with the volume, Mono Audio and Swap L/R
 * applied. sound.c plays an excerpt's A and B through it; preview.c a song, or Calibrate's tones. */
#ifndef OUTPUT_H
#define OUTPUT_H

#define OUT_RATE 48000
#define OUT_PERIOD 1024 /* frames a block: 21 ms */
/* Blocks of silence played first. On the jack the DAC's mute line lets go about 110 ms after the unmute
 * and its volume then ramps up, only while the PCM runs, so sound played at once comes in partway, a tick;
 * q2-pod's tests heard a whole first note with 250 ms and more (its docs/internals.md, Wired start). USB DACs
 * and Bluetooth headsets wake up in their own time too. */
#define OUT_LEAD ((300 * OUT_RATE / 1000 + OUT_PERIOD - 1) / OUT_PERIOD)

/* A player's next block: frames of interleaved float stereo into lr. On the output's thread. */
typedef void (*out_fill_fn)(float *lr, int frames);

/* The output opened on the device sound_take was given, and fill asked for block after block. 1 when
 * it runs; 0 when it already did, the sound isn't held, or it couldn't be opened (out_error). */
int out_start(out_fill_fn fill);
/* The jack muted until out_start has set the output up; nothing on Bluetooth or USB. Pod hands the jack over
 * unmuted, and with nothing playing the DAC hisses. The driver lets an unmute through after 100 ms, so
 * a mute sooner than that leaves no pop either. */
void out_hush(void);
void out_fade_wait(void); /* once a player has set its fade out: until it has been heard */
void out_stop(void);      /* the thread ended and the PCM closed; nothing when it isn't open */
int out_running(void);    /* started and not stopped yet, an output that failed included */
int out_latency(void);    /* ms from a change in what a player gives to hearing it: about 110, more on Bluetooth */
/* A 'v' datagram's: the volume, and the level to apply from now on, or OUT_JACK or OUT_DAC. One for another kind
 * of output than the one playing isn't applied: Pod's output changed (out_lost). */
#define OUT_JACK (-1) /* a headphone jack: nothing to apply */
#define OUT_DAC (-2)  /* a USB DAC that applies it */
void out_gain(int volume, int level);
/* 1 when what plays should start again on the output Pod is on now: it changed, or this one failed. out_follow
 * does that, the player going on from where it was; it can take seconds. 0: it couldn't (out_error). */
int out_lost(void);
int out_follow(void);
const char *out_name(void);  /* the output it plays on, as Pod names it: a headset by its address */
const char *out_error(void); /* not empty once the output failed */
/* Counts since out_start: ALSA underruns, and samples clipped at the output (a player's headroom
 * should leave none: a safety net, logged). */
unsigned out_underruns(void), out_clips(void);

#endif
