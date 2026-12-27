/* What every full-screen run does alike: its start (signals, the server's lock, the screen, the
 * theme, Pod's music paused, the sound taken) and its end, and the volume on < and >. */
#ifndef RUN_H
#define RUN_H
#include "ab.h"
#include "screen.h"
#include <signal.h>

extern volatile sig_atomic_t run_quit; /* a TERM (Return held) or the run's own end (common.c) */

/* 1 when the screen is up; *sound 1 when the sound was taken too. sound 0: a silent screen, which
 * neither pauses the music nor takes the sound. */
int run_begin(const char *name, int argc, char **argv, int *sound);
void run_end(const char *name);

/* The volume: Q2 Pod's level (-1 unknown) and the box showing it after a change. */
typedef struct {
    int level, start; /* start: as it was first given */
    long long until;
} vol_t;
void vol_init(vol_t *vol);                 /* and asks Q2 Pod for the level */
void vol_set(vol_t *vol, int level);
void vol_step(vol_t *vol, int steps);    /* < and >: steps of VOL_STEP */
int vol_event(vol_t *vol, const event_t *event); /* a 'v' datagram's level and gain; 1 when it was one */
/* Drops the keys and the wheel's travel from while a run was loading, which its user couldn't see the effect
 * of; the volume's answers are kept */
void run_drain(vol_t *vol);
void vol_back(vol_t *vol, const char *name); /* to start, while the sound is still held */
int vol_boxed(const vol_t *vol);           /* the box is up, or just went: draw again */
void vol_draw(const vol_t *vol);
/* A run's Return menu over the screen, count rows with sel chosen, and the volume's keys under it when
 * Q2 Pod gives the volume */
void menu_draw(const char *const *rows, int count, int sel, const vol_t *vol);
/* The same menu while there is no sound: over it why, instead of what plays, and its footer. */
void lost_draw(const char *why, const char *const *rows, int count, int sel, const vol_t *vol);
/* The excerpt played again, on side b, after its output was lost: 0, with why, when it can't be. */
int play_again(const short *lr, int loop, const ab_cfg_t *cfg, int b, vol_t *vol, char *why, size_t room);

/* The break reminder (PLAN.md, Safe levels: fatigue lowers scores). Listening is counted across
 * runs in /tmp/q2-ear-lab.session; a pause of BREAK_GAP_S or more, between runs or in one, starts
 * the count again. break_tick while the excerpt plays; break_due at a trial's start (or any time,
 * for a run with no trials): 1 once BREAK_AFTER_S are up, the count then starting again. */
#define BREAK_AFTER_S (20 * 60)
#define BREAK_GAP_S (5 * 60)
void break_begin(void); /* a run that plays starts: the count read, or started */
void break_end(void);
void break_tick(void);
int break_due(void);
void break_draw(void); /* the reminder over the screen, and its keys in the footer */

/* How it works before a run (helpview.c): the getting-started pages the first time any run
 * starts, then key's page the first time its mode is opened, each recorded as seen. 0 when the
 * run was ended meanwhile. */
int help_first(const char *key);

/* While something plays, in the run's loop: the output followed when Pod's changed or it failed (output.h), 1
 * then, the screen to be drawn again; and its underruns and clipped samples logged when they change (at most once
 * a second). */
int out_watch(const char *name);

#endif
