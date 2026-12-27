/* Adapted from q2-attune v1.2.1 (src/eq.c). */
/* Q2 Pod's EQ for a running card app (q2-pod docs/internals.md, Q2 Shelf, Card apps, EQ): the
 * request in tmp_dir/q2-ear-lab.eq, written whole with a new seq on its first line, and the
 * answer in q2-ear-lab.eq.done. Q2 Pod reads the request every 500 ms; one replaced before it was
 * read is never answered, so there is one at a time. */
#include "eq.h"
#include "earlab.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <unistd.h>

static void eq_path(char *path, const char *ext) {
    snprintf(path, PATH_N, "%s/q2-ear-lab.eq%s", tmp_dir, ext);
}

/* A seq never used before, also across restarts (Q2 Pod takes one its .eq.done already answers
 * as done): the wall clock in ms, and a counter for two in one ms. 1 to 23 of [0-9a-z]. */
static void new_seq(char *seq, size_t room) {
    static unsigned count;
    struct timeval tv;
    gettimeofday(&tv, 0);
    snprintf(seq, room, "%llx%x", (unsigned long long)tv.tv_sec * 1000 + (unsigned)tv.tv_usec / 1000,
             count++ & 0xfff);
}

int eq_send(eq_t *eq, const char *body) {
    char path[PATH_N];
    if (eq->state == EQ_WAITING) return 0;
    size_t blen = strlen(body), len;
    char *req = malloc(blen + 32);
    if (!req) return 0;
    new_seq(eq->seq, sizeof eq->seq);
    len = (size_t)snprintf(req, 32, "%s\n", eq->seq);
    memcpy(req + len, body, blen);
    eq_path(path, "");
    int ok = file_put(path, req, len + blen, 0);
    free(req);
    if (!ok) {
        LOG("eq: can't write %s", path);
        return 0;
    }
    eq->state = EQ_WAITING, eq->sent = mono_ms(), eq->get = !strcmp(body, "get"), eq->apply = 0;
    /* a preset's first line is enough to know it by; a "get", asked for each page, goes unlogged
     * till its answer, which is one line */
    if (!eq->get)
        LOG("eq: sent %s: %.*s%s", eq->seq, (int)strcspn(body, "\r\n"), body,
            body[strcspn(body, "\r\n")] ? " ..." : "");
    return 1;
}

int eq_answer(eq_t *eq, const char *done) {
    size_t sl = strlen(eq->seq);
    if (!*eq->seq || strncmp(done, eq->seq, sl) || done[sl] != ' ') return 0;
    const char *line = done + sl + 1, *eol = line + strcspn(line, "\n");
    free(eq->text), eq->text = 0, eq->mode[0] = eq->why[0] = 0;
    if (!strncmp(line, "ok", 2) && (line + 2 == eol || line[2] == '\r')) {
        const char *mode = *eol ? eol + 1 : eol, *meol = mode + strcspn(mode, "\n");
        if (strncmp(mode, "mode ", 5)) { /* an ok without the mode is no answer of the kind asked */
            eq->state = EQ_ERROR;
            snprintf(eq->why, sizeof eq->why, "Unexpected answer");
            return 1;
        }
        snprintf(eq->mode, sizeof eq->mode, "%.*s", (int)strcspn(mode + 5, "\r\n"), mode + 5);
        eq->text = strdup(*meol ? meol + 1 : meol);
        eq->state = EQ_OK;
    } else {
        const char *why = strncmp(line, "error ", 6) ? line : line + 6;
        size_t len = (size_t)(eol - why);
        len -= len && why[len - 1] == '\r';
        eq->state = EQ_ERROR;
        snprintf(eq->why, sizeof eq->why, "%.*s", (int)len, why);
    }
    return 1;
}

/* tmp_dir/q2-ear-lab.eq.unsure: the preset's seq, or "-" when it never went (eq_unsure) */
static void unsure_clear(void) {
    char path[PATH_N];
    eq_path(path, ".unsure"), unlink(path);
}

static void unsure_note(const char *seq) {
    char path[PATH_N];
    eq_path(path, ".unsure"), file_put(path, seq, strlen(seq), 0);
}

int eq_unsure(void) {
    char path[PATH_N];
    eq_path(path, ".unsure");
    char *seq = file_get(path, 0);
    if (!seq) return 0;
    eq_path(path, ".done");
    char *done = file_get(path, 0);
    size_t len = strlen(seq);
    int took = done && !strncmp(done, seq, len) && !strncmp(done + len, " ok", 3);
    if (took) LOG("eq: %s was taken after all", seq), unsure_clear();
    free(seq), free(done);
    return !took;
}

/* An eq_apply's step, once an answer is in: after the get, keep the PEQ and send the preset;
 * after the preset, record what Pod now has. */
static void apply_next(eq_t *eq) {
    char *preset = eq->pending;
    eq->pending = 0;
    if (!eq->get) { /* the preset's answer */
        eq->apply = 0;
        if (eq->state == EQ_OK && eq->then_off) { /* it plays till Pod reads this, half a second at most */
            eq->then_off = 0, eq->state = EQ_IDLE;
            if (eq_send(eq, "off")) eq->apply = 1;
            else eq->state = EQ_ERROR, snprintf(eq->why, sizeof eq->why, "couldn't be asked");
            return;
        }
        if (eq->state == EQ_OK) unsure_clear();
        if (eq->state == EQ_OK && !eq->back) peq_applied(eq->text); /* as Pod gives it, should that differ from what went */
        return;
    }
    if (eq->state == EQ_OK && preset) {
        eq->was_3eq = !strcmp(eq->mode, "3eq");
        if (!peq_backup(eq->text, eq->backed_up, sizeof eq->backed_up)) {
            eq->state = EQ_ERROR, eq->apply = 0;
            snprintf(eq->why, sizeof eq->why, "unchanged, as a copy of it couldn't be saved");
        } else {
            eq->state = EQ_IDLE;
            /* recorded before it goes: a run that leaves before Pod answers would otherwise find it at
             * the next Apply as the user's, and save it over the user's own */
            if (!eq->back) peq_applied(preset);
            if (!eq->back && *eq->backed_up) peq_before_note(eq->backed_up, eq->mode);
            if (eq_send(eq, preset)) eq->apply = 1;
            else eq->state = EQ_ERROR, snprintf(eq->why, sizeof eq->why, "couldn't be asked");
        }
    } else
        eq->apply = 0; /* the get failed: nothing sent */
    free(preset);
}

static int apply_send(eq_t *eq, const char *preset, int back, int then_off) {
    char *copy = strdup(preset);
    if (!copy || !eq_send(eq, "get")) return free(copy), 0;
    eq->back = back, eq->then_off = then_off;
    free(eq->pending), eq->pending = copy, eq->apply = 1, eq->was_3eq = 0, eq->backed_up[0] = 0;
    return 1;
}

int eq_apply(eq_t *eq, const char *preset) { return apply_send(eq, preset, 0, 0); }

int eq_put_back(eq_t *eq) {
    char name[BEFORE_NAME], mode[8], *text = peq_before(name, mode);
    int ok = text && apply_send(eq, text, 1, !strcmp(mode, "off"));
    if (ok) LOG("eq: %s goes back, as it was: %s", name, mode);
    free(text);
    return ok;
}

int eq_cancel(eq_t *eq) {
    if (eq->state != EQ_WAITING || !eq->apply || !eq->get) return 0;
    free(eq->pending), eq->pending = 0, eq->apply = 0, eq->state = EQ_IDLE;
    LOG("eq: the Apply dropped before it went");
    return 1;
}

void eq_outcome(const eq_t *eq, const char *profile, const char *unsaved, char *out, size_t room) {
    int len;
    if (eq->state == EQ_ERROR) len = snprintf(out, room, "Pod's EQ: %s", eq->why);
    else if (eq->state == EQ_TIMEOUT) len = snprintf(out, room, "Q2 Pod didn't answer");
    /* three lines at most: the profile's name, which can take two, gives way to why it isn't saved */
    else if (*eq->backed_up)
        len = snprintf(out, room, "Applied%s%s\nOld EQ saved: EQ/%s", unsaved ? "" : " ", unsaved ? "" : profile, eq->backed_up);
    else len = snprintf(out, room, "Applied %s to Pod's EQ", unsaved ? "it" : profile);
    if (!unsaved && eq->state == EQ_OK && eq->was_3eq) unsaved = "Simple (3EQ) is now off";
    if (unsaved && len > 0 && (size_t)len < room) snprintf(out + len, room - (size_t)len, "\n%s", unsaved);
}

int eq_poll(eq_t *eq) {
    char path[PATH_N];
    if (eq->state != EQ_WAITING) return eq->state;
    eq_path(path, ".done");
    char *done = file_get(path, 0);
    if (done && eq_answer(eq, done)) {
        if (eq->state == EQ_OK) /* the whole PEQ for an Apply's answer alone */
            LOG("eq: %s %s ok, mode %s, %d bands on, preamp %s, after %lld ms%s%s", eq->seq, eq->get ? "get" : "set",
                eq->mode, peq_bands_on(eq->text), peq_auto_preamp(eq->text) ? "Auto" : "set", mono_ms() - eq->sent,
                eq->get ? "" : ":\n", eq->get ? "" : eq->text);
        else
            LOG("eq: %s error: %s", eq->seq, eq->why);
    } else if (mono_ms() - eq->sent > EQ_WAIT_MS) {
        eq->state = EQ_TIMEOUT;
        LOG("eq: %s not answered in %d ms", eq->seq, EQ_WAIT_MS);
    }
    free(done);
    if (eq->apply && eq->state != EQ_WAITING) apply_next(eq);
    return eq->state;
}

void eq_finish(eq_t *eq) {
    long long end = mono_ms() + EQ_FINISH_MS;
    int apply = eq->state == EQ_WAITING && eq->apply;
    while (eq_poll(eq) == EQ_WAITING && mono_ms() < end) usleep(20000);
    if (eq->state == EQ_WAITING) LOG("eq: %s left unanswered as the run ends", eq->seq);
    if (apply && eq->state != EQ_OK) unsure_note(eq->state == EQ_WAITING && !eq->get ? eq->seq : "-");
}

int peq_bands_on(const char *text) {
    int count = 0;
    for (const char *line = text; line && *line; line += strcspn(line, "\n"), line += *line == '\n') {
        line += strspn(line, " \t");
        if (!strncmp(line, "Filter", 6) && strstr(line, ": ON ") &&
            strstr(line, ": ON ") < line + strcspn(line, "\n"))
            ++count;
    }
    return count;
}

int peq_auto_preamp(const char *text) {
    for (const char *line = text; line && *line; line += strcspn(line, "\n"), line += *line == '\n') {
        line += strspn(line, " \t");
        if (!strncmp(line, "Preamp:", 7)) return 0;
    }
    return 1;
}
