/* The history (history.h). Appended a row at a time, in append mode: a crash loses at most the
 * row being written. */
#include "history.h"
#include "earlab.h"
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct {
    char *out;
    int n, k; /* room, and how much is written; k > n - 1 once something didn't fit */
} buf_t;

static void put(buf_t *b, char c) {
    if (b->k < b->n - 1) b->out[b->k] = c;
    ++b->k;
}

static void add(buf_t *b, const char *s, int quote) {
    if (quote) put(b, '"');
    for (; *s; ++s) {
        if (quote && *s == '"') put(b, '"');
        put(b, *s);
    }
    if (quote) put(b, '"');
}
static void text(buf_t *b, const char *s) { add(b, s, 0); }
static void field(buf_t *b, const char *s) { add(b, s, strpbrk(s, ",\"\r\n") != 0); }

static void iso(time_t t, char *out, size_t n) {
    struct tm tm;
    localtime_r(&t, &tm);
    strftime(out, n, "%Y-%m-%dT%H:%M:%S", &tm);
}

int history_row(const trial_rec_t *t, char *out, int n) {
    char run[32], now[32], num[96];
    buf_t b = { out, n, 0 };
    iso(t->run, run, sizeof run), iso(t->time, now, sizeof now);
    text(&b, run), text(&b, ","), text(&b, now), text(&b, ",");
    field(&b, t->mode), text(&b, ","), field(&b, t->level), text(&b, ","), field(&b, t->band);
    snprintf(num, sizeof num, ",%.6g,%.6g,", t->gain, t->q);
    text(&b, num), field(&b, t->answer), text(&b, t->correct ? ",1," : ",0,"), field(&b, t->material), text(&b, "\n");
    if (b.k > n - 1) return 0;
    out[b.k] = 0;
    return b.k;
}

int history_add(const trial_rec_t *t) {
    char path[PATH_N], row[2 * PATH_N];
    struct stat st;
    int n = history_row(t, row, sizeof row);
    snprintf(path, sizeof path, "%s/" HISTORY_FILE, app_dir);
    off_t size = stat(path, &st) ? 0 : st.st_size;
    int fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    if (fd < 0 || !n) {
        if (fd >= 0) close(fd);
        LOG("history: can't add a row: %s", fd < 0 ? write_error() : "too long");
        return 0;
    }
    int ok = (size || write(fd, HISTORY_HEAD, strlen(HISTORY_HEAD)) == (ssize_t)strlen(HISTORY_HEAD)) &&
             write(fd, row, (size_t)n) == (ssize_t)n;
    /* a full card takes a part of it, which the next row would go on from */
    if (!ok && ftruncate(fd, size)) LOG("history: a part of a row is left");
    if (close(fd)) ok = 0;
    if (!ok) LOG("history: a row not written: %s", write_error());
    return ok;
}
