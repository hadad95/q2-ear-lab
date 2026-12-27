/* Adapted from q2-attune v1.2.1 (src/attune.h). */
/* Q2 Pod's EQ, read and set for the page's Tuning list (q2-pod docs/internals.md, Q2 Shelf, Card
 * apps, EQ). */
#ifndef EQ_H
#define EQ_H
#include <stddef.h>

/* One request at a time: tmp_dir/q2-ear-lab.eq, a new seq on line 1 then the body; the answer in
 * q2-ear-lab.eq.done, "<seq> ok" then the mode and the PEQ, or "<seq> error <why>". */
enum { EQ_IDLE, EQ_WAITING, EQ_OK, EQ_ERROR, EQ_TIMEOUT };
#define EQ_WAIT_MS 3000 /* Q2 Pod reads the file every 500 ms and answers within the same pass */
/* a run leaving waits this long: Q2 Pod KILLs a run 3 s after its TERM (Return held), and each
 * of an Apply's two round trips takes up to 500 ms */
#define EQ_FINISH_MS 2000

typedef struct {
    int state;          /* EQ_ */
    char seq[24];       /* the request out, or answered last */
    long long sent;     /* mono_ms when it went out */
    char why[128];      /* EQ_ERROR's reason, as Q2 Pod gave it */
    char mode[8];       /* EQ_OK: "peq", "3eq" or "off" */
    char *text;         /* EQ_OK: the PEQ as preset text, malloc'd */
    int get;            /* the request out is "get": its answer logged in one line, no PEQ */
    int apply;          /* an eq_apply under way: its get, then its preset */
    char *pending;      /* eq_apply's preset, sent once its get is answered */
    int was_3eq;        /* the EQ an eq_apply replaces was Pod's Simple (3EQ), which only Pod can turn on again */
    int back;           /* an eq_put_back: the EQ sent is the user's, not to be taken for Ear Lab's */
    int then_off;       /* and it wasn't on: turned off again once it is there */
    char backed_up[32]; /* the file in the card's EQ folder with Pod's PEQ before eq_apply's; "" none */
} eq_t;

/* Sends body ("get", "on", "off" or a preset). 0 when one is still waiting or the file can't be
 * written. */
int eq_send(eq_t *eq, const char *body);
/* Looks for the answer; returns eq->state. A wait past EQ_WAIT_MS becomes EQ_TIMEOUT. */
int eq_poll(eq_t *eq);
/* Apply: preset to Pod's EQ, keeping the PEQ it replaces. A "get" first; when the PEQ it answers
 * isn't one Ear Lab applied (applied.txt), it is saved in the card's EQ folder
 * (eq->backed_up), and only then is the preset sent, all within eq_poll's EQ_WAITING. One that
 * can't be saved leaves Pod's EQ as it was: EQ_ERROR. 0 when it can't be asked. */
int eq_apply(eq_t *eq, const char *preset);
/* The EQ that the last Apply to replace one of the user's found, sent back as it was: Q2 Pod keeps an app's
 * Preamp: line, which its own import doesn't, and it is turned off when it was off. 0 when there is none or it can't
 * be asked. Simple (3EQ) no request turns on. */
int eq_put_back(eq_t *eq);
/* An Apply whose preset hasn't gone out yet is dropped: 1, and Pod's EQ stays as it was. 0 when there is
 * none, or it has gone. */
int eq_cancel(eq_t *eq);
/* What a screen says of an Apply's outcome (EQ_OK, EQ_ERROR or EQ_TIMEOUT), the profile being the one
 * applied; unsaved: why its sliders or calibration aren't on the card, 0 when they are. */
void eq_outcome(const eq_t *eq, const char *profile, const char *unsaved, char *out, size_t room);
/* Before a run exits: polls until the answer (an Apply's preset too) is in, or EQ_FINISH_MS has
 * passed, so the preset isn't left unsent. An Apply without an ok by then is noted for the page. */
void eq_finish(eq_t *eq);
/* 1 while the last Apply, its run gone, isn't known to be on Pod: till Q2 Pod's ok to it, or the next Apply's.
 * Asked before anything else is sent, which replaces the answer. */
int eq_unsure(void);
/* The keeping, in profile.c: peq_backup saves peq as EQ/before_ear_lab.txt, or "before_ear_lab 2.txt" and
 * so on when that holds another EQ, unless it is one of the EQs peq_applied recorded or is empty: 1, the
 * file's name in saved ("" none); peq_applied records a PEQ an Apply sends, or Pod's answer to it, ahead
 * of the earlier ones. */
int peq_backup(const char *peq, char *saved, size_t room);
void peq_applied(const char *peq);
int peq_ours(const char *peq); /* 1 for one in there */
/* That EQ, noted by its file in the card's EQ folder and Pod's mode then: its text, malloc'd; 0 when there is none,
 * its file is gone or can't be read. */
#define BEFORE_NAME 32
char *peq_before(char *name, char *mode); /* BEFORE_NAME bytes and 8 */
void peq_before_note(const char *name, const char *mode);
/* Parses an answer's text into eq (the part of eq_poll a check can drive). 1 when it answers
 * eq->seq. */
int eq_answer(eq_t *eq, const char *done);

/* The PEQ's bands in use (ON filters) and whether its preamp is Auto (no Preamp: line). */
int peq_bands_on(const char *text);
int peq_auto_preamp(const char *text);

/* The server's EQ state, which the page shows (the checks set it). */
extern eq_t serve_eq;

#endif
