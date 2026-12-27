/* Adapted from q2-attune v1.2.1 (src/attune.h). */
/* What Tuning keeps on the card (profile.c): a profile per IEM, its sliders and calibration;
 * the preview song; and the EQs applied. */
#ifndef PROFILE_H
#define PROFILE_H
#include "earlab.h"
#include "calib.h"
#include "dsp.h"
#include <stddef.h>

/* in a profile's folder; a save's next calibration and the one before it have .next and .1 after */
#define SLIDERS_FILE "sliders.txt" /* "key=step" a line */
#define SLIDERS_NEW "new=1"        /* a line there till Sliders is opened, after old ones were kept */
#define SLIDERS_OWED "old=1" /* its first line while the old sliders still have no copy in the EQ folder */
#define TUNING_FILE "tuning.txt"   /* the sliders before those, in dB: old_sliders.c */
#define CALIB_FILE "calib.txt"
#define CALIB_OLD_FILE "calib_old.txt" /* the one the old sliders had, changed while they are still owed a copy */
/* in app_dir: the profile in use, the preview song, and the EQs Ear Lab's Applies left, newest first */
#define ACTIVE_FILE "profile.txt"
#define PREVIEW_FILE "preview.txt"
#define APPLIED_FILE "applied.txt"
#define BEFORE_FILE "before.txt"

/* Profiles, one per IEM: the sliders, calibration and export below are the active one's. */
#define PROFILES_MAX 40 /* a page of them, with its rows for New, Rename and Delete, is within ROWS_MAX */
#define PROFILE_NAME 40 /* bytes at most */
typedef struct { char name[PROFILE_NAME + 8]; } prof_t; /* its name, its folder's too */
int profile_list(prof_t *out, int max);       /* by name, case aside; how many */
int profiles_hidden(void); /* how many more folders there are: past the most, or their names too long */
int profile_active(prof_t *profile);                 /* the one in use; makes "Default" when none */
int profile_use(const char *name);             /* 1 when it's now in use; 0 no such profile, -1 can't write */
/* A name fit for the page and for a FAT folder and file name: no / \ : * ? " < > | %, control
 * characters, leading dot or doubled spaces, PROFILE_NAME bytes at most, cut on a character; 0
 * when nothing is left. */
int profile_clean_name(const char *in, char *out, size_t room);
/* A new profile, in use from now, named name (cleaned, made unique; 0: "Profile N"), its name
 * as made into made. 1; 0 when the card can't take it, -1 at PROFILES_MAX, -2 for an empty
 * name. */
int profile_new(const char *name, char *made, size_t room);
void profile_unique(char *name, size_t size); /* name as a new profile would have it: "Name 2" when it is taken */
int profile_rename(const char *old, const char *name, char *made, size_t room); /* 1; 0 can't; -2 empty */
/* Not the last one; another in use if it was. 1; 0 when it stays whole, as its folder holds something of the
 * user's (a Mac's hidden files aren't); -1 when the card can't be written. */
int profile_delete(const char *name);
/* After a power cut: a profile folder left mid-rename is put back under its name, and a
 * calib.txt.next left by a save is finished or removed. Logs each. Not while a run is up (run_held), which may be saving. */
void store_recover(void);
/* import.c: Attune's profiles and preview song copied from its folder on the card, as long
 * as Ear Lab has no profiles folder. To be called before anything here that makes one (profile_active).
 * 1 when there is nothing (more) to bring, 0 when the card couldn't take it, -1 when it couldn't be read:
 * nothing is brought then, and the next call tries again. */
int attune_import(void);
/* Attune's profiles that are new or were changed since they were brought: how many, and brought as new profiles, up
 * to one that can't be (*refused). */
int attune_changed(void);
int attune_bring(int *refused);
int attune_left(void); /* how many of its files the import left out as unreadable, till the Q2 restarts */

void tuning_load(double values[SLIDERS]);            /* all 0 when there is no file */
int tuning_save(const double values[SLIDERS]);       /* 1 when written */
int tuning_new(void); /* 1 while the profile in use has new sliders its user hasn't opened, its old sound kept */
/* eq kept in the card's EQ folder, for Pod's EQ page to import, as base.txt, or "base 2.txt" and so on when that
 * holds another: no copy is ever written over, and one that holds eq already will do. 1, its name in name. */
int eq_keep(const char *base, const char *eq, char *name, size_t room);
/* old_sliders.c: for each profile still on Attune's eight sliders, its sound as it was, the calibration
 * included, to the card's EQ/Ear Lab old - <name>.txt (eq_keep), and the new sliders at 0. Its tuning.txt stays. 0 when
 * the card couldn't take one: that profile is left for the next call. */
int old_sliders_save(void);
int calib_load_old(const char *name, calib_t *cal); /* for it: as calib_load_of, the one the old sliders had */
/* "START END" in seconds into at; 0, and at all 0s, when it isn't one */
int place_read(const char *text, place_t *at);
/* The song Tuning previews, chosen on the page: its path, 1 when one is chosen. A CUE track has its title and its
 * place in the album's file too, else "" and 0s; both may be 0 when they aren't wanted. */
int preview_song(char *out, size_t room, char *title, size_t tn, place_t *at);
int preview_song_set(const char *path, const char *title, const place_t *at);
int preview_song_clear(void); /* none chosen any more */
/* The active profile's calib.txt: 1 when there is a whole one, its filters fitted (calib_fit). */
int calib_load(calib_t *cal);
/* 1 when its sliders or its calibration are on the card but can't be read, which tuning_load and calib_load give as
 * none: not to be shown, applied or saved over as if they were. */
int profile_unread(void);
#define UNREAD_MSG "Couldn't read your sliders or calibration"
int calib_load_prev(calib_t *cal);               /* the one before it, calib.txt.1 */
/* that profile's, in use or not: its date, strength and matches, not fitted (no filters, for
 * a list) */
int calib_load_of(const char *name, calib_t *cal);
/* Written. fresh: a new session's, dated now, the one before moved to calib.txt.1; so is one not
 * on the card yet (cal->saved 0), which keeps the one in use as calib.txt.1. cal->saved is 1 once written. */
int calib_save(calib_t *cal, int fresh);
int calib_writable(void); /* 1 when the card takes a file where the calibration goes: tried */
typedef struct { int volume; char output[64]; } heard_at_t; /* -1: not known */
/* A test left halfway, with the volume it was heard at, in tmp_dir until the Q2 restarts: to go on with later, by the same profile and the same
 * version of Ear Lab. 0 when it couldn't be kept, or there is none. */
int session_keep(const session_t *session, const heard_at_t *at);
int session_kept(session_t *session, heard_at_t *at);
void session_forget(void);
/* calib.txt.1 back as calib.txt, or none. One never saved (cal->saved 0) leaves calib.txt as it is. 0 when
 * the card refuses, the files as they were. */
int calib_discard(const calib_t *cal);
/* None from now: calib.txt moved to calib.txt.1. 1 when it was, 0 when there is none, -1 when the card
 * refuses. */
int calib_reset(void);
/* What the sliders' screen plays: the preset above through the chain, at rate, for a song that is at the rate song.
 * Its level is what Apply gives: about how many dB louder than the song alone (loud_change; under 0 mostly). */
double profile_chain(const calib_t *cal, const double values[SLIDERS], int rate, int song, chain_t *out);
/* 1 when leaving the sliders should put the Q2's volume back from now to start (-1 unknown): it was
 * turned up, perhaps against the preview's preamp, and no Apply put that preamp on the music. */
int volume_too_high(int start, int now, int applied);
/* The preset: the calibration at its strength (cal may be 0), then Tuning's sliders. keep as
 * tuning_bands'. */
void profile_bands(const calib_t *cal, const double values[SLIDERS], preset_t *preset, int keep);
int profile_text(const calib_t *cal, const double values[SLIDERS], char *out, size_t room); /* APO text */
const char *export_name(void);                 /* "Ear Lab - <active profile>.txt" */
int profile_export(const calib_t *cal, const double values[SLIDERS]); /* to <card>/EQ/export_name() */

#endif
