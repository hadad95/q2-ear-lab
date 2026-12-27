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
void out_fade_wait(void); /* once a player has set its fade out: until it has been heard */
void out_stop(void);      /* the thread ended and the PCM closed; nothing when it isn't open */
int out_running(void);    /* started and not stopped yet, an output that failed included */
/* A 'v' datagram's: the volume, and the level to apply from now on (-1 none), unless it is for another output
 * than the one playing */
void out_gain(int volume, int level);
const char *out_error(void); /* not empty once the output failed */
/* Counts since out_start: ALSA underruns, and samples clipped at the output (a player's headroom
 * should leave none: a safety net, logged). */
unsigned out_underruns(void), out_clips(void);

#endif
