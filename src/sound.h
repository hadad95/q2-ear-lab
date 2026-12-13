/* Adapted from q2-attune v1.2.0 (src/sound.h). */
/* The sound: taken from Q2 Pod (audio=2) and given back (handover.c), and the output thread that
 * plays the excerpt's A and B (ab.h) on the device Q2 Pod hands over (sound.c). */
#ifndef SOUND_H
#define SOUND_H
#include "ab.h"

/* "game" in tmp_dir/q2-eqtrainer.audio, and Q2 Pod's answer: the output device, and on Bluetooth
 * or USB the volume (q2-pod docs/internals.md, A game that switches the sound). 1 when taken;
 * the music is stopped, its place kept. */
int sound_take(void);
/* Q2 Pod's player paused when it plays (player=1's tmp_dir/q2-eqtrainer.player), before
 * sound_take, so that sound_give leaves the music paused where it was. 1 when it was paused, or
 * wasn't playing. */
int player_pause(void);
/* "music": the music plays on from its place. Stop the output first: the PCM must be closed. */
void sound_give(void);
/* The answer's text: the device, and the gain to apply (0-100, -1 none: on the jack, or hNN,
 * which the DAC applies). 1 when it is an answer. */
int sound_answer(const char *text, char *dev, int n, int *gain);
/* "LEVEL\n" or "?\n" to tmp_dir/q2-eqtrainer.volume: Q2 Pod sets the volume, or answers with a
 * 'v' datagram. */
void volume_ask(const char *text);
/* q2-groovebox's software volume for Bluetooth and USB: a level 0-100 as a linear gain. */
float bt_gain(int level);

/* ---- sound.c: the output ------------------------------------------------------------------ */

/* The excerpt lr (loop frames, its loop baked) played round and round from its start, cfg's A
 * and B, on the output sound_take was given; starts on A, playing. 1 when it plays. */
int play_start(const short *lr, int loop, const ab_cfg_t *cfg);
void play_stop(void);               /* faded out first */
void play_config(const ab_cfg_t *c); /* faded in over the next block */
void play_side(int b);              /* 1: B */
void play_pause(int on);
void play_restart(void);            /* from the excerpt's start, faded out and in */
void play_gain(int level);          /* a 'v' datagram's: the level to apply, -1 none */
const char *play_error(void);       /* not empty once the output failed */
/* Counts since play_start: ALSA underruns, and samples clipped at the output (the headroom
 * should leave none: a safety net, logged). */
unsigned play_underruns(void), play_clips(void);

#endif
