#ifndef PCMWRITE_H
#define PCMWRITE_H

/* The ALSA calls pcm_write_all makes, as snd_pcm_writei and snd_pcm_recover (silent) take them, so
 * the checks can feed it short writes and errors without a device. */
typedef long (*pcm_writei_fn)(void *pcm, const short *lr, unsigned long frames);
typedef int (*pcm_recover_fn)(void *pcm, int err);

#define PCM_RECOVER_MAX 2 /* recoveries in a row with no frame written, before giving up */
#define PCM_IDLE_MAX 100  /* writes of 0 frames in a row, 1 ms apart, before giving up */

/* Writes all of the stereo frames in lr, in order: a short write goes on from the first frame not
 * taken, and after a recovered error the same frames are written again. 0 when all were written,
 * else the error that ended it. Each -EPIPE adds one to *underruns. */
int pcm_write_all(void *pcm, const short *lr, unsigned frames, pcm_writei_fn writei, pcm_recover_fn recover,
                  unsigned *underruns);

#endif
