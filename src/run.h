/* What every full-screen run does alike: its start (signals, the server's lock, the screen, the
 * theme, Pod's music paused, the sound taken) and its end, and the volume on < and >. */
#ifndef RUN_H
#define RUN_H
#include "screen.h"
#include <signal.h>

extern volatile sig_atomic_t run_quit; /* a TERM (Return held) or the run's own end */

/* 1 when the screen is up; *sound 1 when the sound was taken too. */
int run_begin(const char *name, int argc, char **argv, int *sound);
void run_end(const char *name);

/* The volume: Q2 Pod's level (-1 unknown) and the box showing it after a change. */
typedef struct {
    int level;
    long long until;
} vol_t;
void vol_init(vol_t *v);                 /* and asks Q2 Pod for the level */
void vol_step(vol_t *v, int d);          /* < and >: d steps of VOL_STEP */
int vol_event(vol_t *v, const event_t *e); /* a 'v' datagram's level and gain; 1 when it was one */
int vol_boxed(const vol_t *v);           /* the box is up, or just went: draw again */
void vol_draw(const vol_t *v);

/* The output's underruns and clipped samples, logged when they change (at most once a second). */
void out_watch(const char *name);

#endif
