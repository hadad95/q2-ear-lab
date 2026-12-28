/* make check: Ear Lab's host checks, under ASan and UBSan. The page, log, socket, idle and
 * handover checks are adapted from q2-attune v1.2.0's tests/check.c. */
#include "ab.h"
#include "bands.h"
#include "calib.h"
#include "earlab.h"
#include "fix.h"
#include "eq.h"
#include "help.h"
#include "history.h"
#include "loud.h"
#include "results.h"
#include "run.h"
#include "modes.h"
#include "profile.h"
#include "pcmwrite.h"
#include "words.h"
#include "screen.h"
#include "sound.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

static int fails, checks;
#define CHECK(c)                                                                                   \
    do {                                                                                           \
        ++checks;                                                                                  \
        if (!(c)) ++fails, fprintf(stderr, "%s:%d: failed: %s\n", __FILE__, __LINE__, #c);        \
    } while (0)
/* inside loops: one count however many times it runs, every failure reported */
#define CHECK_QUIET(c)                                                                             \
    do {                                                                                           \
        if (!(c)) ++fails, fprintf(stderr, "%s:%d: failed: %s\n", __FILE__, __LINE__, #c);       \
    } while (0)
#define NEAR(a, b, tol) (fabs((a) - (b)) <= (tol))
#define PI 3.14159265358979323846

static char dir[256];
static char reply[REPLY_MAX + 1];

static void put(const char *name, const char *text) {
    char path[PATH_N];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    CHECK(file_put(path, text, strlen(text), 0));
}

static int holds(const char *folder, const char *file, const char *text); /* the file has just that text */

static const char *ask(const char *req) {
    size_t n = serve_reply(req, strlen(req), reply);
    reply[n] = 0;
    return reply;
}

/* a card that fails: rename() below */
static int rename_fails; /* a card that fails instead: this many renames from now, 1 the next, one doesn't happen */
static int unsynced;     /* a rename whose folder hasn't been synced since: a power cut can undo it */
static int rename_more;  /* and this many right after it don't either */

/* ---- The page, the log, the server ------------------------------------------------------------- */

static void check_caps(void) {
    char path[PATH_N];
    snprintf(path, sizeof path, "%s/q2-addon.caps", dir);
    unlink(path);
    CHECK(!has_cap("screen"));
    put("q2-addon.caps", "playlist screenx audio2\n");
    CHECK(!has_cap("screen"));
    CHECK(has_cap("audio2") && !has_cap("audio"));
    put("q2-addon.caps", "screen");
    CHECK(has_cap("screen") && !has_cap(""));
}

static void check_requests(void) {
    CHECK(!strcmp(ask("nonsense"), "Q2SPOT/1\n0\tbad\tBad request\t\n"));
    CHECK(!strcmp(ask("Q2SPOT/1\nx1\tmenu\n"), "Q2SPOT/1\n0\tbad\tBad request\t\n"));
    CHECK(!strcmp(ask("Q2SPOT/1\n7\tdance\n"), "Q2SPOT/1\n7\tunsupported\tNot supported\t\n"));
    CHECK(!strcmp(ask("Q2SPOT/1\n8\tabout\tx\n"), "Q2SPOT/1\n8\tbad\tBad request\t\n"));
    CHECK(!strcmp(ask("Q2SPOT/1\n9\tme%ZZnu\n"), "Q2SPOT/1\n0\tbad\tBad request\t\n"));
    ask("Q2SPOT/1\n3\tabout\n");
    CHECK(!strncmp(reply, "Q2SPOT/1\n3\tok\t\t\ninfo\t\tEar Lab\tVersion " VERSION "\t\t\n", 40));
    CHECK(strstr(reply, "Not a hearing test") && strstr(reply, "BS.1770") && strstr(reply, "Levitt 1971") &&
          strstr(reply, "GPL-3.0"));
}

/* the reply's rows are these, "OP TITLE" each, in this order and no others */
static int rows_are(const char *const *want, int count) {
    const char *line = strchr(reply, '\n'); /* past Q2SPOT/1, then the head */
    int at = 0;
    for (line = line ? strchr(line + 1, '\n') : 0; line && line[1]; line = strchr(line + 1, '\n'), ++at) {
        char kind[16], op[32], title[128], got[200];
        if (sscanf(line + 1, "%15[^\t]\t%31[^\t]\t%127[^\t]", kind, op, title) != 3) return 0;
        snprintf(got, sizeof got, "%s %s", op, title);
        if (at >= count || strcmp(got, want[at])) return fprintf(stderr, "row %d is \"%s\"\n", at, got), 0;
    }
    return at == count;
}
#define ROWS_ARE(...) rows_are((const char *const[]){ __VA_ARGS__ }, (int)(sizeof((const char *const[]){ __VA_ARGS__ }) / sizeof(char *)))

static void check_menu(void) {
    put("q2-addon.caps", "screen audio2");
    ask("Q2SPOT/1\n4\tmenu\n");
    CHECK(strstr(reply, "info\t\tNeeds a newer Q2 Pod\t") && !strstr(reply, "screen\tlisten"));
    put("q2-addon.caps", "screen audio2 volume player");
    ask("Q2SPOT/1\n5\tmenu\n");
    CHECK(!strncmp(reply, "Q2SPOT/1\n5\tok\t\t\n", 16) && !strstr(reply, "Needs a newer"));
    /* three rows, in this order */
    const char *tu = strstr(reply, "\nlist\ttune\tTuning\t"), *tr = strstr(reply, "\nlist\ttraining\tTraining\t"),
               *ab = strstr(reply, "\nlist\tabout\tAbout\t");
    int lines = 0;
    for (const char *s = reply; (s = strchr(s, '\n')); ++s) ++lines;
    CHECK(tu && tr && ab && tu < tr && tr < ab && lines == 5); /* and the reply's own two */
    ask("Q2SPOT/1\n6\ttraining\n");
    CHECK(ROWS_ARE("ranges Find the range", "words Name the change", "fixit " FIXIT_TITLE, "listening Just listen",
                   "results Results", "material Sound source", "howto How it works"));
    ask("Q2SPOT/1\n7\tranges\n");
    CHECK(ROWS_ARE("train Peak or dip?", "peaks Find the peak", "dips Find the dip"));
    ask("Q2SPOT/1\n8\tlistening\n");
    CHECK(ROWS_ARE("listen Hear a graph", "listen A/B check"));
}

static void check_log(void) {
    char path[PATH_N], *s;
    snprintf(path, sizeof path, "%s/ear-lab.log", dir);
    unlink(path);
    LOG("hello %d", 42);
    CHECK((s = file_get(path, 0)) && strstr(s, "] hello 42\n"));
    free(s);
    /* past LOG_MAX it moves aside, and a new file starts */
    char big[2000];
    memset(big, 'x', sizeof big - 1), big[sizeof big - 1] = 0;
    for (int i = 0; i < LOG_MAX / 900; ++i) LOG("%s", big);
    LOG("after");
    struct stat st;
    CHECK(!stat(path, &st) && st.st_size < LOG_MAX);
    snprintf(path, sizeof path, "%s/ear-lab.log.1", dir);
    CHECK(!stat(path, &st) && st.st_size > LOG_MAX);
}

/* The server itself: a child serving the socket, asked over it as Q2 Pod asks. */
static void check_socket(void) {
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    CHECK(snprintf(a.sun_path, sizeof a.sun_path, "%s/q2-ear-lab.browse.sock", dir) < (int)sizeof a.sun_path);
    unlink(a.sun_path);
    setenv("EARLAB_IDLE_MS", "1500", 1);
    pid_t pid = fork();
    if (!pid) _exit(serve_main());
    int fd = -1;
    for (int i = 0; i < 100; ++i, usleep(20000)) {
        fd = socket(AF_UNIX, SOCK_STREAM, 0);
        if (!connect(fd, (struct sockaddr *)&a, sizeof a)) break;
        close(fd), fd = -1;
    }
    CHECK(fd >= 0);
    if (fd >= 0) {
        const char *req = "Q2SPOT/1\n11\tabout\n";
        CHECK(write(fd, req, strlen(req)) == (ssize_t)strlen(req));
        shutdown(fd, SHUT_WR);
        size_t n = 0;
        ssize_t k;
        while ((k = read(fd, reply + n, sizeof reply - 1 - n)) > 0) n += (size_t)k;
        reply[n] = 0;
        close(fd);
        CHECK(!strncmp(reply, "Q2SPOT/1\n11\tok\t", 15) && strstr(reply, "Ear Lab"));
    }
    int status = 0;
    waitpid(pid, &status, 0); /* ends itself once idle */
    CHECK(WIFEXITED(status) && !WEXITSTATUS(status) && access(a.sun_path, F_OK));
}

/* the server ends itself once idle, but not while a full-screen run holds its lock */
static void check_idle(void) {
    setenv("EARLAB_IDLE_MS", "600", 1);
    pid_t run = fork(); /* a run holds the lock; the parent must not, or the children inherit it */
    if (!run) run_hold(), pause(), _exit(0);
    for (int i = 0; i < 100 && !run_held(); ++i) usleep(20000);
    CHECK(run_held());
    pid_t pid = fork();
    if (!pid) _exit(serve_main());
    usleep(1800000); /* three idle periods */
    int status = 0, r = waitpid(pid, &status, WNOHANG);
    CHECK(r == 0);
    kill(run, SIGKILL), waitpid(run, &status, 0);
    CHECK(!run_held());
    for (int i = 0; i < 150 && !(r = waitpid(pid, &status, WNOHANG)); ++i) usleep(20000);
    CHECK(r == pid && WIFEXITED(status) && !WEXITSTATUS(status));
    if (!r) kill(pid, SIGKILL), waitpid(pid, &status, 0);
    setenv("EARLAB_IDLE_MS", "1500", 1);
}

/* Q2 Pod's side of the handover, played by a child: it answers "game" with answer, and removes
 * the file on "music". */
static int hushes; /* what sound_take mutes, on the jack, is output.c's to know (make check-q2-jack) */
void out_hush(void) { ++hushes; }

static pid_t fake_pod(const char *answer) {
    pid_t pid = fork();
    if (pid) return pid;
    char path[PATH_N];
    snprintf(path, sizeof path, "%s/q2-ear-lab.audio", dir);
    for (long long end = mono_ms() + 3000; mono_ms() < end; usleep(20000)) {
        char *s = file_get(path, 0);
        if (s && !strcmp(s, "game\n") && answer) file_put(path, answer, strlen(answer), 0);
        if (s && !strcmp(s, "music\n")) unlink(path), free(s), _exit(0);
        free(s);
    }
    _exit(1);
}

static void check_handover(void) {
    char dev[64];
    int g;
    CHECK(sound_answer("plughw:0,0\n", dev, sizeof dev, &g) && !strcmp(dev, "plughw:0,0") && g == -1);
    CHECK(sound_answer("plug:bluealsa 40", dev, sizeof dev, &g) && !strcmp(dev, "plug:bluealsa") && g == 40);
    CHECK(sound_answer("usb h40\n", dev, sizeof dev, &g) && !strcmp(dev, "usb") && g == -1);
    CHECK(!sound_answer("game\n", dev, sizeof dev, &g) && !sound_answer("", dev, sizeof dev, &g) &&
          !sound_answer(0, dev, sizeof dev, &g));
    CHECK(NEAR(bt_gain(100), 1, 1e-6) && NEAR(bt_gain(50), 0.1, 1e-6) && bt_gain(-5) == 0);
    int status;
    pid_t pod = fake_pod("plug:bluealsa 35\n");
    CHECK(sound_take() && hushes == 1);
    sound_give();
    waitpid(pod, &status, 0);
    CHECK(WIFEXITED(status) && !WEXITSTATUS(status));
    char path[PATH_N];
    snprintf(path, sizeof path, "%s/q2-ear-lab.audio", dir);
    CHECK(access(path, F_OK)); /* Q2 Pod removed it: the music has the sound */
}

/* ---- The card ---------------------------------------------------------------------------------- */

static void mk(const char *rel, int is_dir) {
    char path[PATH_N];
    snprintf(path, sizeof path, "%s/card/%s", dir, rel);
    if (is_dir) CHECK_QUIET(!mkdir(path, 0755));
    else CHECK_QUIET(file_put(path, "x", 1, 0));
}

static void check_songs(void) {
    char root[PATH_N], out[8][PATH_N];
    CHECK(song_file("a.FLAC") && song_file("b.mp3") && song_file("c.opus") && !song_file("d.txt") &&
          !song_file(".hidden.flac") && !song_file("flac"));
    song_name("/mnt/mmc/Music/Some Song.flac", root, sizeof root);
    CHECK(!strcmp(root, "Some Song"));

    /* a card: songs at three depths, and what must be left out */
    static const char *const DIRS[] = { "", "Music", "Music/A", "Music/A/Deep", ".ear-lab", "LOST.DIR", "FOUND.000",
                                        "Music/A/Deep/1", "Music/A/Deep/1/2", "Music/A/Deep/1/2/3", "Music/A/Deep/1/2/3/4",
                                        "Music/A/Deep/1/2/3/4/5", "Music/A/Deep/1/2/3/4/5/6", "Music/A/Deep/1/2/3/4/5/6/7" };
    for (size_t i = 0; i < sizeof DIRS / sizeof *DIRS; ++i) mk(DIRS[i], 1);
    static const char *const SONG[] = { "top.flac", "Music/a.mp3", "Music/b.m4a", "Music/A/c.opus", "Music/A/Deep/d.wv" };
    for (size_t i = 0; i < sizeof SONG / sizeof *SONG; ++i) mk(SONG[i], 0);
    static const char *const NOT[] = { "Music/cover.jpg", ".ear-lab/x.flac", "LOST.DIR/y.flac", "FOUND.000/z.mp3",
                                       "Music/.hidden.flac", "Music/A/Deep/1/2/3/4/5/6/7/too-deep.flac" };
    for (size_t i = 0; i < sizeof NOT / sizeof *NOT; ++i) mk(NOT[i], 0);
    snprintf(root, sizeof root, "%s/card", dir);
    unsigned seed = 7;
    int n = songs_pick(root, out, 8, &seed);
    CHECK(n == 5);
    int found[5] = { 0 };
    for (int i = 0; i < n; ++i)
        for (int j = 0; j < 5; ++j) {
            char want[2 * PATH_N];
            snprintf(want, sizeof want, "%s/%s", root, SONG[j]);
            found[j] += !strcmp(out[i], want);
        }
    CHECK(found[0] == 1 && found[1] == 1 && found[2] == 1 && found[3] == 1 && found[4] == 1);
    /* fewer than there are: each song about as likely, over many picks */
    int count[5] = { 0 }, picks = 2000;
    for (int t = 0; t < picks; ++t) {
        CHECK_QUIET(songs_pick(root, out, 2, &seed) == 2 && strcmp(out[0], out[1]));
        for (int j = 0; j < 5; ++j) {
            char want[2 * PATH_N];
            snprintf(want, sizeof want, "%s/%s", root, SONG[j]);
            count[j] += !strcmp(out[0], want) + !strcmp(out[1], want);
        }
    }
    for (int j = 0; j < 5; ++j) CHECK_QUIET(NEAR(count[j], 2.0 * picks / 5, 0.1 * 2.0 * picks / 5));
    snprintf(root, sizeof root, "%s/nothing-here", dir);
    CHECK(songs_pick(root, out, 8, &seed) == 0);
}

/* ---- The filters ------------------------------------------------------------------------------- */

static double one_db(band_t b, double f) {
    preset_t p = { 1, { b } };
    return preset_db(&p, f, 48000);
}

static void check_biquads(void) {
    /* the RBJ cookbook's own points: a peak's gain at its centre, a shelf's half-gain at its
     * frequency and its full gain far from it */
    CHECK(NEAR(one_db((band_t){ F_PK, 1000, 6, 1 }, 1000), 6, 1e-9));
    CHECK(NEAR(one_db((band_t){ F_PK, 2000, -4, 3 }, 2000), -4, 1e-9));
    CHECK(NEAR(one_db((band_t){ F_PK, 1000, 6, 1 }, 20), 0, 0.05));
    CHECK(NEAR(one_db((band_t){ F_LSC, 60, 6, 0.7 }, 60), 3, 1e-9));
    CHECK(NEAR(one_db((band_t){ F_LSC, 60, 6, 0.7 }, 1), 6, 0.01));
    CHECK(NEAR(one_db((band_t){ F_LSC, 60, 6, 0.7 }, 20000), 0, 0.01));
    CHECK(NEAR(one_db((band_t){ F_HSC, 10000, -4, 0.7 }, 10000), -2, 1e-9));
    CHECK(NEAR(one_db((band_t){ F_HSC, 10000, -4, 0.7 }, 23999), -4, 0.1));
    /* Q 1.41 is an octave wide: the half-gain (in dB) points an octave apart, about the centre */
    double lo = 1000 / sqrt(2), hi = 1000 * sqrt(2);
    CHECK(NEAR(one_db((band_t){ F_PK, 1000, 12, 1.41 }, lo), one_db((band_t){ F_PK, 1000, 12, 1.41 }, hi), 0.1));
    /* identity: 0 dB, and a centre past Nyquist */
    coeff_t k = band_coeff(&(band_t){ F_PK, 1000, 0, 1 }, 48000);
    CHECK(k.b0 == 1 && !k.b1 && !k.b2 && !k.a1 && !k.a2);
    k = band_coeff(&(band_t){ F_PK, 30000, 6, 1 }, 48000);
    CHECK(k.b0 == 1 && !k.a1);
    /* a cascade's dB is the sum of its bands' */
    preset_t p = { 3, { { F_PK, 300, 3, 1 }, { F_LSC, 100, -2, 0.7 }, { F_HSC, 8000, 4, 0.7 } } };
    for (double f = 30; f < 20000; f *= 1.7)
        CHECK_QUIET(NEAR(preset_db(&p, f, 48000), one_db(p.b[0], f) + one_db(p.b[1], f) + one_db(p.b[2], f), 1e-9));
    /* the chain plays what the response says: a sine's level through it, past its settling */
    static float x[2 * 48000];
    chain_t c;
    chain_mem_t m = { 0 };
    chain_make(&p, 48000, -3, &c);
    for (int i = 0; i < 48000; ++i) x[2 * i] = x[2 * i + 1] = (float)(0.25 * sin(2 * PI * 440 * i / 48000));
    chain_run(&c, &m, x, 48000);
    double e = 0;
    for (int i = 24000; i < 48000; ++i) e += (double)x[2 * i] * x[2 * i];
    CHECK(NEAR(10 * log10(e / 24000 * 2 / (0.25 * 0.25)), preset_db(&p, 440, 48000) - 3, 0.02));
}

/* ---- Tuning's sliders and the chain (q2-attune v1.2.1's checks) -------------------------------- */

/* what q2-pod's peq_parse accepts, for our own lines: Filter N: ON|OFF PK|LSC|HSC Fc <Hz> Hz
 * Gain <dB> dB Q <q>, 20..20000 Hz, -24..24 dB, Q 0.1..10, at most 30 bands and 16 KB */
static int pod_accepts(const char *text) {
    int n = 0;
    if (strlen(text) > 16384) return 0;
    for (const char *l = text; *l; l += strcspn(l, "\n"), l += *l == '\n') {
        char on[4], type[4];
        double fc, gain, q;
        int num, used = 0;
        if (sscanf(l, "Filter %d: %3s %3s Fc %lf Hz Gain %lf dB Q %lf%n", &num, on, type, &fc, &gain, &q,
                   &used) != 6 ||
            (l[used] && l[used] != '\n'))
            return 0;
        if (num != ++n || (strcmp(on, "ON") && strcmp(on, "OFF")) ||
            (strcmp(type, "PK") && strcmp(type, "LSC") && strcmp(type, "HSC")))
            return 0;
        if (fc < 20 || fc > 20000 || gain < -24 || gain > 24 || q < 0.1 || q > 10) return 0;
    }
    return n >= 1 && n <= 30;
}

static void check_sliders(void) {
    /* Auto preamp: minus the peak, never a boost */
    preset_t peak = { 1, { { F_PK, 1000, 6, 1 } } }, cut = { 1, { { F_PK, 1000, -6, 1 } } };
    CHECK(NEAR(preset_auto_preamp(&peak, 48000), -6, 1e-9));
    CHECK(preset_auto_preamp(&cut, 48000) == 0);
    double v[SLIDERS] = { 0 }, lo[SLIDERS], hi[SLIDERS];
    preset_t p = { 0 };
    char text[4096];
    tuning_bands(v, &p, 0);
    CHECK(p.n == 0 && preset_text(&p, text, sizeof text) && pod_accepts(text) &&
          strstr(text, ": OFF "));
    p.n = 0, tuning_bands(v, &p, 1);
    CHECK(p.n == SLIDERS + 3); /* Temperature's four */

    /* each slider's filters and dB a step (HiBy's MSEB, by TUNING's table): +40, -40; 0 adds none */
    static const struct { const char *key; int type; double fc, q, step; } WANT[SLIDERS] = {
        { "temp", F_HSC, 33, 0.4425, -0.06 },        { "extension", F_LSC, 70, 0.7289, 0.25 },
        { "texture", F_PK, 100, 0.8571, 0.2 },       { "thickness", F_PK, 200, 0.6667, 0.12 },
        { "vocals", F_PK, 650, 0.4041, 0.125 },      { "overtones", F_PK, 3000, 1.414, 0.1 },
        { "sib_low", F_PK, 5800, 0.9991, 0.1 },      { "sib_high", F_PK, 9200, 0.9991, 0.1 },
        { "impulse", F_PK, 7500, 0.4041, 0.1 },      { "air", F_HSC, 10000, 0.7289, 0.25 },
    };
    static const double TEMP_FC[] = { 33, 231, 1617, 11319 };
    for (int i = 0; i < SLIDERS; ++i)
        for (int end = -40; end <= 40; end += 80) {
            double one[SLIDERS] = { 0 };
            one[i] = end, p.n = 0, tuning_bands(one, &p, 0);
            CHECK(!strcmp(SLIDER[i].key, WANT[i].key) && p.n == (i ? 1 : 4));
            for (int k = 0; k < p.n; ++k)
                CHECK(p.b[k].type == WANT[i].type && p.b[k].fc == (i ? WANT[i].fc : TEMP_FC[k]) && p.b[k].q == WANT[i].q &&
                      NEAR(p.b[k].gain, end * WANT[i].step, 1e-12));
        }
    /* Temperature: + is warmer, about 4 dB more bass and 4 dB less treble than at 600 Hz */
    v[0] = 40, p.n = 0, tuning_bands(v, &p, 0);
    CHECK(NEAR(preset_db(&p, 20, 48000) - preset_db(&p, 600, 48000), 4.0, 0.1) &&
          NEAR(preset_db(&p, 16000, 48000) - preset_db(&p, 600, 48000), -4.2, 0.1));
    /* a sweep, its coefficients worked out once, gives each point's response exactly */
    {
        double f[40], db[40];
        int same = 1;
        for (int i = 0; i < 40; ++i) f[i] = 20 * pow(1000, i / 39.0);
        preset_response(&p, 48000, f, db, 40);
        for (int i = 0; i < 40; ++i) same &= db[i] == preset_db(&p, f[i], 48000);
        CHECK(same);
    }

    for (int i = 0; i < SLIDERS; ++i) lo[i] = -SLIDER_END, hi[i] = SLIDER_END;
    p.n = 0, tuning_bands(hi, &p, 0);
    CHECK(p.n == 13 && preset_text(&p, text, sizeof text) && pod_accepts(text));
    p.n = 0, tuning_bands(lo, &p, 0);
    CHECK(preset_text(&p, text, sizeof text) && pod_accepts(text));
    CHECK(strstr(text, "Filter 5: ON LSC Fc 70 Hz Gain -10 dB Q 0.7289\n"));
    /* whole steps, -40 to 40 */
    CHECK(slider_clamp(1.6) == 2 && slider_clamp(99) == 40 && slider_clamp(-99) == -40 && slider_clamp(NAN) == 0 &&
          !signbit(slider_clamp(-0.1)));
}

/* A sine through the preview's chain: its level after the transient is the preset's response
 * plus the Auto preamp, as Q2 Pod's EQ plays it once applied. */
static double chain_level(const chain_t *c, double f) {
    static float lr[2 * 48000];
    chain_mem_t m = { 0 };
    for (int i = 0; i < 48000; ++i) lr[2 * i] = lr[2 * i + 1] = (float)sin(2 * M_PI * f * i / 48000);
    for (int i = 0; i < 48000; i += 1024) chain_run(c, &m, lr + 2 * i, 48000 - i < 1024 ? 48000 - i : 1024);
    double sum = 0; /* RMS over whole cycles: a sample's peak misses a sine near Nyquist */
    for (int i = 24000; i < 48000; ++i) sum += (double)lr[2 * i] * lr[2 * i];
    return 10 * log10(2 * sum / 24000);
}

static void check_chain(void) {
    double v[SLIDERS] = { 20, -12, 15, -10, 30, 10, -40, 25, -8, 16 };
    preset_t kept = { 0 }, plain = { 0 };
    chain_t c;
    tuning_bands(v, &kept, 1), tuning_bands(v, &plain, 0);
    chain_make(&kept, 48000, preset_auto_preamp(&kept, 48000), &c);
    double pre = preset_auto_preamp(&plain, 48000);
    CHECK(NEAR(20 * log10(c.g), pre, 1e-4) && pre < 0);
    static const double F[] = { 50, 200, 1000, 3000, 7000, 12000 };
    for (int i = 0; i < 6; ++i) {
        double got = chain_level(&c, F[i]), want = preset_db(&plain, F[i], 48000) + pre;
        if (!NEAR(got, want, 0.05)) fprintf(stderr, "%g Hz: %g dB, want %g\n", F[i], got, want);
        CHECK(NEAR(got, want, 0.05));
    }

    /* a song at 96 or 192 kHz: as Pod's EQ sounds there, to 20 kHz, though the chain runs at 48 */
    static const double SONG[] = { 88200, 96000, 176400, 192000, 352800 };
    unsigned seed = 5;
    double worst = 0, plain_worst = 0;
    for (int run = 0; run < 100; ++run) {
        preset_t p = { 0 };
        double song = SONG[run % 5], hz[60], want[60];
        for (int i = 0; i < SLIDERS; ++i) v[i] = run < 2 ? (run ? 40 : -40) : (int)(rand_next(&seed) % 81) - 40;
        tuning_bands(v, &p, 0);
        for (int i = 0; i < 8; ++i) /* and a calibration's filters */
            p.b[p.n++] = (band_t){ F_PK, 1000 + rand_next(&seed) % 11700, (int)(rand_next(&seed) % 9) - 6, 0.7 + (rand_next(&seed) % 34) / 10.0 };
        for (int i = 0; i < 60; ++i) hz[i] = 20 * pow(1000, i / 59.0);
        preset_response(&p, song, hz, want, 60);
        chain_make_for(&p, 48000, song, -6, &c);
        CHECK(NEAR(20 * log10(c.g), -6, 1e-4));
        for (int i = 0; i < 60; ++i) {
            worst = fmax(worst, fabs(10 * log10(power_all(c.c, c.n, hz[i], 48000)) - want[i]));
            plain_worst = fmax(plain_worst, fabs(preset_db(&p, hz[i], 48000) - want[i]));
        }
    }
    CHECK(worst < 0.5 && plain_worst > 2);
    if (worst >= 0.5) fprintf(stderr, "high rates: %.2f dB off, plainly %.2f\n", worst, plain_worst);
    /* one at 22.05 kHz: a band past what it holds does nothing, as in Pod */
    preset_t high = { 2, { { F_PK, 12000, 6, 1 }, { F_PK, 1000, 6, 1 } } };
    chain_make_for(&high, 48000, 22050, 0, &c);
    CHECK(c.c[0].b0 == 1 && !c.c[0].b1 && !c.c[0].a1 && c.c[1].b0 != 1);

    /* a slider's step, faded over one block: no jump bigger than the sine's own steps */
    double w[SLIDERS] = { 0 };
    preset_t a = { 0 }, b = { 0 };
    chain_t ca, cb;
    tuning_bands(w, &a, 1), w[2] = 20, tuning_bands(w, &b, 1);
    chain_make(&a, 48000, preset_auto_preamp(&a, 48000), &ca), chain_make(&b, 48000, preset_auto_preamp(&b, 48000), &cb);
    static float lr[2 * 4096];
    chain_mem_t m = { 0 };
    for (int i = 0; i < 4096; ++i) lr[2 * i] = lr[2 * i + 1] = (float)(0.5 * sin(2 * M_PI * 120 * i / 48000));
    chain_run(&ca, &m, lr, 2048);
    chain_fade(&ca, &cb, &m, lr + 2 * 2048, 1024);
    chain_run(&cb, &m, lr + 2 * 3072, 1024);
    double jump = 0;
    for (int i = 1; i < 4096; ++i) jump = fmax(jump, fabs(lr[2 * i] - lr[2 * i - 2]));
    CHECK(jump < 0.5 * 2 * M_PI * 120 / 48000 * 1.6 * 1.5); /* +4 dB is 1.6 times the sine */
}

/* ---- Calibrate (q2-attune v1.2.1's checks) ------------------------------------------------------------------------------- */

/* power of x's first n samples at f, by a Hann-windowed DFT bin */
static double tone_power(const float *x, int n, double f) {
    double re = 0, im = 0;
    for (int i = 0; i < n; ++i) {
        double w = 0.5 - 0.5 * cos(2 * M_PI * i / (n - 1)), a = 2 * M_PI * f * i / TONE_RATE;
        re += w * x[i] * cos(a), im -= w * x[i] * sin(a);
    }
    return re * re + im * im;
}

static void check_signals(void) {
    float *a = tone_burst(4000), *b = tone_burst(4000), *c = tone_burst(16000);
    CHECK(a && b && c && !memcmp(a, b, sizeof(float) * BURST)); /* the same each time */
    double sum = 0, peak = 0;
    for (int i = RAMP; i < BURST - RAMP; ++i) sum += (double)a[i] * a[i], peak = fmax(peak, fabs(a[i]));
    double rms = sqrt(sum / (BURST - 2 * RAMP));
    CHECK(NEAR(rms, 1, 0.01) && peak <= CREST); /* the loudest test (+12 dB) within PEAK_MAX */
    CHECK(pow(10, (REF_DBFS + CAL_MAX) / 20) * CREST <= PEAK_MAX);
    CHECK(fabs(a[0]) < 1e-6 && fabs(a[BURST - 1]) < 1e-3 && fabs(a[RAMP / 4]) < 0.2);
    /* its power at its frequency, a hundred times what a third of an octave off has; none at the
     * octave below */
    double at = 0, off = 0;
    for (double d = -0.02; d <= 0.02; d += 0.005) at += tone_power(a + 4000, 16000, 4000 * (1 + d));
    for (double d = -0.02; d <= 0.02; d += 0.005)
        off += tone_power(a + 4000, 16000, 4000 * pow(2, 1.0 / 3) * (1 + d)) + tone_power(a + 4000, 16000, 4000 * pow(2, -1.0 / 3) * (1 + d));
    CHECK(at > 100 * off);
    CHECK(tone_power(c + 4000, 16000, 16000) > 1000 * tone_power(c + 4000, 16000, 8000));
    /* the warble: its pitch moves, so its own frequency holds less than all of it */
    CHECK(tone_power(a + 4000, 16000, 4000) < 0.8 * at);
    /* nothing until asked; the reference alone; the pair; silence after each */
    tones_t t = { 0 };
    static float lr[2 * (PAIR_LEN + 2000)];
    t.ref = a, t.test[3] = b;
    tones_fill(&t, lr, 1000);
    double e = 0;
    for (int i = 0; i < 1000; ++i) e += fabs(lr[2 * i]);
    CHECK(e == 0 && t.playing == T_NONE);
    t.kind = T_REF, ++t.req;
    tones_fill(&t, lr, BURST + 2000);
    double ref_e = 0, after = 0;
    int nb = BURST - 2 * RAMP;
    for (int i = RAMP; i < BURST - RAMP; ++i) ref_e += (double)lr[2 * i] * lr[2 * i];
    for (int i = BURST; i < BURST + 2000; ++i) after += fabs(lr[2 * i]);
    CHECK(NEAR(10 * log10(ref_e / nb), REF_DBFS, 0.3) && after == 0 && t.playing == T_NONE);
    t.kind = T_PAIR, t.band = 3, t.against = 0, t.level = 6, ++t.req;
    tones_fill(&t, lr, PAIR_LEN + 2000);
    double gap_e = 0, test_e = 0, big = 0;
    ref_e = after = 0;
    for (int i = 0; i < PAIR_LEN + 2000; ++i) {
        double v = lr[2 * i];
        big = fmax(big, fabs(v));
        CHECK_QUIET(lr[2 * i] == lr[2 * i + 1]);
        if (i >= RAMP && i < BURST - RAMP) ref_e += v * v;
        else if (i >= BURST && i < BURST + GAP) gap_e += v * v;
        else if (i >= BURST + GAP + RAMP && i < PAIR_LEN - RAMP) test_e += v * v;
        else if (i >= PAIR_LEN) after += fabs(v);
    }
    CHECK(NEAR(10 * log10(ref_e / nb), REF_DBFS, 0.3) && gap_e == 0 && after == 0);
    CHECK(NEAR(10 * log10(test_e / nb), REF_DBFS + 6, 0.3) && big <= PEAK_MAX);
    /* a level set after the ask waits for the next */
    t.level = -12, ++t.req;
    tones_fill(&t, lr, BURST + GAP);
    t.level = 0;
    tones_fill(&t, lr, BURST);
    test_e = 0;
    for (int i = RAMP; i < BURST - RAMP; ++i) test_e += (double)lr[2 * i] * lr[2 * i];
    CHECK(NEAR(10 * log10(test_e / nb), REF_DBFS - 12, 0.3));
    /* against a band: that band first, at the reference's level */
    t.test[2] = c, t.against = 3, t.level = 0, ++t.req;
    tones_fill(&t, lr, BURST);
    CHECK(NEAR(lr[2 * 5000], c[5000] * pow(10, REF_DBFS / 20), 1e-6));
    t.test[2] = 0, t.against = 0;
    /* quiet drops the ask, and a new ask the one before, faded out: no step in the sound, wherever in
     * the burst it is, and in the quietest and loudest test too; then silence, or the new one's start */
    double steady = 0, step = 0;
    t.kind = T_REF, ++t.req;
    tones_fill(&t, lr, BURST);
    for (int i = 1; i < BURST; ++i) steady = fmax(steady, fabs(lr[2 * i] - lr[2 * i - 2]));
    for (int cut = 0; cut < 200; ++cut) {
        int at = 5000 + 7 * cut, again = cut & 1;
        t.kind = T_REF, ++t.req;
        tones_fill(&t, lr, at);
        double last = lr[2 * at - 2];
        if (again) ++t.req;
        else t.quiet = 1;
        tones_fill(&t, lr, 1024);
        step = fmax(step, fabs(lr[0] - last));
        for (int i = 1; i < 1024; ++i) step = fmax(step, fabs(lr[2 * i] - lr[2 * i - 2]));
        if (again) CHECK_QUIET(t.playing == T_REF && t.at == 1024 - CUT && NEAR(lr[2 * (CUT + RAMP / 2)], a[RAMP / 2] * pow(10, REF_DBFS / 20), 1e-6));
        else CHECK_QUIET(t.playing == T_NONE && lr[2 * CUT] == 0 && lr[2 * 1023] == 0);
        tones_fill(&t, lr, BURST);
        t.quiet = 0;
    }
    CHECK(step < 1.1 * steady);
    t.kind = T_PAIR, ++t.req;
    tones_fill(&t, lr, 1000);
    t.quiet = 1;
    tones_fill(&t, lr, 100); /* a block shorter than the fade: faded over the block */
    CHECK(fabs(lr[198]) < 0.02 && t.playing == T_NONE);
    t.quiet = 0;
    tones_fill(&t, lr, 100);
    CHECK(lr[0] == 0 && t.playing == T_NONE); /* nothing asked since */
    free(a), free(b), free(c);
}

/* The listener's error: each answer judged off by a random amount, a normal spread of this
 * standard deviation, dB (0: a perfect listener). Its own generator, so a run is repeatable. */
static double listen_sd, listen_same = 0.75;
static unsigned long long listen_seed = 88172645463325252ULL;

static double listen_error(void) {
    double u[2];
    for (int i = 0; i < 2; ++i) {
        listen_seed ^= listen_seed << 13, listen_seed ^= listen_seed >> 7, listen_seed ^= listen_seed << 17;
        u[i] = ((double)(listen_seed >> 11) + 0.5) / 9007199254740992.0;
    }
    return listen_sd * sqrt(-2 * log(u[0])) * cos(2 * M_PI * u[1]);
}

/* a listener whose band k sounds as loud as 1 kHz at m[k] dB: for a comparison, the test sounds
 * as loud as what it is against at m[test] - m[against]; "same" within listen_same of that,
 * else louder above it and quieter below; bias shifts one comparison's truth (a misjudged one), and
 * listen_sd blurs every answer */
static int listener(const session_t *s, const double *m, int odd, double bias) {
    const cmp_t *c = &CAL_CMP[s->cur];
    double truth = m[c->test] - (c->against < 0 ? 0 : m[c->against]) + (s->cur == odd ? bias : 0) +
                   (listen_sd ? listen_error() : 0);
    double l = s->c[s->cur].level;
    return fabs(l - truth) < listen_same ? ANS_SAME : l > truth ? ANS_LOUDER : ANS_QUIETER;
}

static int run_session(session_t *s, unsigned seed, const double *m, int odd, double bias, double *got) {
    double d[CAL_CMPS];
    int n = 0, done = 0;
    session_init(s, seed);
    while (!done && n < 600) done = session_answer(s, listener(s, m, odd, bias)), ++n;
    for (int c = 0; c < CAL_CMPS; ++c) d[c] = session_diff(s, c);
    session_solve(d, 0, got);
    return done ? n : -1;
}

/* Calibrate redraws when an ask's phase changes, and sleeps until then */
static void check_phases(void) {
    static const int PAIR[][2] = { { P_BEFORE, 0 }, { P_REF, 500 }, { P_GAP, 650 }, { P_TEST, 1150 } };
    int next;
    for (int i = 0; i < 4; ++i) { /* up to each phase's end, and over it */
        CHECK(tones_phase(T_PAIR, PAIR[i][1] - 1, &next) == PAIR[i][0] && next == 1);
        CHECK(tones_phase(T_PAIR, PAIR[i][1], &next) == PAIR[i][0] + 1);
    }
    CHECK(tones_phase(T_PAIR, 1150, &next) == P_OVER && next == -1);
    CHECK(tones_phase(T_REF, -110, &next) == P_BEFORE && next == 110);
    CHECK(tones_phase(T_REF, 0, &next) == P_REF && next == 500);
    CHECK(tones_phase(T_REF, 500, &next) == P_OVER && next == -1);
    CHECK(tones_phase(T_NONE, -1, &next) == P_OVER && next == -1);
    int seen = 0; /* sleeping each time until the change: 4 of them, then no more */
    for (long long ms = -110; tones_phase(T_PAIR, ms, &next) != P_OVER; ms += next) ++seen;
    CHECK(seen == 4);
}

static void check_session(void) {
    static const double M[CAL_BANDS] = { 0, -2.5, -6, -3, 0.5, 1, 4, 2, -5.5 };
    session_t s;
    double got[CAL_BANDS];
    session_init(&s, 12345);
    for (int i = 0; i < CAL_CMPS; ++i)
        CHECK_QUIET(fabs(fabs(s.c[i].level) - CAL_START) <= 1 && s.c[i].level * s.c[i].side > 0);
    CHECK(s.cur >= 0 && s.cur < CAL_CMPS && session_progress(&s) == 0);
    /* every band in the chain, every chain link anchored back to 1 kHz */
    int seen[CAL_BANDS] = { 0 }, anchors = 0;
    for (int c = 0; c < CAL_CMPS; ++c) seen[CAL_CMP[c].test]++, anchors += CAL_CMP[c].against < 0;
    for (int i = 0; i < CAL_BANDS; ++i) CHECK_QUIET(seen[i] >= 1);
    CHECK(anchors >= 2);
    /* the solve: exact differences give the matches back */
    double d[CAL_CMPS];
    for (int c = 0; c < CAL_CMPS; ++c) d[c] = M[CAL_CMP[c].test] - (CAL_CMP[c].against < 0 ? 0 : M[CAL_CMP[c].against]);
    session_solve(d, 0, got);
    for (int i = 0; i < CAL_BANDS; ++i) CHECK_QUIET(NEAR(got[i], M[i], 1e-9));
    /* a whole session by a listener who says "same" within 0.75 dB: each comparison as close as
     * that, each band within twice it (the chain's small misses add, the anchors bound them) */
    int n = run_session(&s, 12345, M, -1, 0, got);
    CHECK(n > 0 && n == s.answers && n <= CAL_CMPS * 8 && session_progress(&s) == 1);
    for (int i = 0; i < CAL_BANDS; ++i) CHECK_QUIET(NEAR(got[i], M[i], 1.5));
    printf("staircases: %d answers for %d comparisons\n", n, CAL_CMPS);
    double worst = 0;
    for (unsigned seed = 1; seed < 40; ++seed) { /* any order and start */
        run_session(&s, seed, M, -1, 0, got);
        for (int i = 0; i < CAL_BANDS; ++i) worst = fmax(worst, fabs(got[i] - M[i]));
    }
    CHECK(worst <= 1.5);
    /* one link misjudged by 4 dB: spread, not carried whole up the chain */
    run_session(&s, 3, M, 4, 4, got);
    worst = 0;
    for (int i = 0; i < CAL_BANDS; ++i) worst = fmax(worst, fabs(got[i] - M[i]));
    CHECK(worst < 3.5); /* less than the 4 dB, which the chain alone would carry whole */
    printf("one link 4 dB off: worst band %.1f dB off\n", worst);
    /* a real listener: every answer off by a random amount (1.5 dB sd, as the user's two sessions
     * suggest), over many sessions; how many answers, how close a band, how far the worst */
    listen_sd = 1.5;
    double se = 0, worst_sum = 0, answers = 0;
    int runs = 300, unfinished = 0, misheard = 0; /* misheard: a band heard marked unheard */
    for (int r = 0; r < runs; ++r) {
        int k = run_session(&s, 1 + (unsigned)r * 7919, M, -1, 0, got);
        unfinished += k < 0, answers += k, misheard += session_unheard(&s) != 0;
        double w = 0;
        for (int i = 0; i < CAL_BANDS; ++i) se += (got[i] - M[i]) * (got[i] - M[i]), w = fmax(w, fabs(got[i] - M[i]));
        worst_sum += w;
    }
    listen_sd = 0;
    double rms = sqrt(se / runs / CAL_BANDS);
    CHECK(!unfinished && !misheard && answers / runs <= 68 && rms <= 1.4 && worst_sum / runs <= 2.5);
    printf("a listener 1.5 dB off an answer: %.0f answers, %.2f dB a band, worst band %.1f dB (%d sessions)\n",
           answers / runs, rms, worst_sum / runs, runs);
    /* a listener who can't tell 1 to 4 dB apart gets as close: the middle of the two edges doesn't
     * depend on how wide "same" is. One "same" taken as the match missed by up to that much */
    for (listen_same = 1; listen_same <= 4; ++listen_same) {
        double off = 0, total = 0;
        for (unsigned seed = 1; seed <= 100; ++seed) {
            total += run_session(&s, seed * 7919, M, -1, 0, got);
            CHECK_QUIET(!session_unheard(&s));
            for (int i = 0; i < CAL_BANDS; ++i) off += (got[i] - M[i]) * (got[i] - M[i]);
        }
        off = sqrt(off / 100 / CAL_BANDS);
        CHECK(off <= 1.2 && total / 100 <= 70);
        printf("\"same\" within %.0f dB: %.0f answers, %.2f dB a band\n", listen_same, total / 100, off);
    }
    /* "same" to everything: no band judged, all left at 0, whatever the random starts */
    for (unsigned seed = 1; seed <= 100; ++seed) {
        listen_same = 99;
        int k = run_session(&s, seed, M, -1, 0, got);
        unsigned none = session_unheard(&s);
        for (int c = 0; c < CAL_CMPS; ++c) CHECK_QUIET(isnan(d[c] = session_diff(&s, c)));
        session_solve(d, none, got);
        CHECK_QUIET(k > 0 && k <= CAL_CMPS * 6 && none == (1u << CAL_BANDS) - 1);
        for (int i = 0; i < CAL_BANDS; ++i) CHECK_QUIET(got[i] == 0);
    }
    listen_same = 0.75;
    /* one comparison without a difference heard is left out; the band keeps its other one */
    for (int c = 0; c < CAL_CMPS; ++c) d[c] = M[CAL_CMP[c].test] - (CAL_CMP[c].against < 0 ? 0 : M[CAL_CMP[c].against]);
    d[3] = NAN; /* 4 kHz against 3.15; 4 kHz against 1 kHz stays */
    session_solve(d, 0, got);
    for (int i = 0; i < CAL_BANDS; ++i) CHECK_QUIET(NEAR(got[i], M[i], 1e-9));
    /* a band the listener can't hear: its comparisons "quieter" every time, never turned; it's
     * marked, left at 0 and out of the solve, and the rest come out as before */
    for (int gone = 8; gone >= 1; gone -= 7) { /* 12.5 kHz, the chain's end; 2.5 kHz, a link in it */
        int k = 0, done = 0;
        session_init(&s, 77);
        while (!done && k++ < 600)
            done = session_answer(&s, CAL_CMP[s.cur].test == gone ? ANS_QUIETER : listener(&s, M, -1, 0));
        for (int c = 0; c < CAL_CMPS; ++c) d[c] = session_diff(&s, c);
        unsigned u = session_unheard(&s);
        session_solve(d, u, got);
        worst = 0;
        for (int i = 0; i < CAL_BANDS; ++i)
            if (i != gone) worst = fmax(worst, fabs(got[i] - M[i]));
        CHECK(done && u == 1u << gone && got[gone] == 0 && worst <= 1.5);
        /* without: far above its truth, a boost of the room there was */
        session_solve(d, 0, got);
        CHECK(got[gone] > M[gone] + 4);
    }
    /* 10 kHz not heard: 12.5 kHz, compared with nothing else, can't be judged either, and is said to be */
    {
        int k = 0, done = 0;
        session_init(&s, 77);
        while (!done && k++ < 600)
            done = session_answer(&s, CAL_CMP[s.cur].test == 7 ? ANS_QUIETER : listener(&s, M, -1, 0));
        for (int c = 0; c < CAL_CMPS; ++c) d[c] = session_diff(&s, c);
        unsigned u = session_unheard(&s);
        session_solve(d, u, got);
        CHECK(done && u == (1u << 7 | 1u << 8) && got[7] == 0 && got[8] == 0);
        for (int i = 0; i < 7; ++i) CHECK_QUIET(fabs(got[i] - M[i]) <= 1.5);
    }
    /* everything compared with 1 kHz not heard (2, 4, 8 and 10 kHz): what is left is known only against each
     * other, and a correction from that would be a guess */
    {
        const unsigned lost = 1u << 0 | 1u << 3 | 1u << 6 | 1u << 7;
        int k = 0, done = 0;
        session_init(&s, 77);
        while (!done && k++ < 600)
            done = session_answer(&s, lost >> CAL_CMP[s.cur].test & 1 ? ANS_QUIETER : listener(&s, M, -1, 0));
        CHECK(done && session_unheard(&s) == (1u << CAL_BANDS) - 1);
    }
    /* the fit leaves it at 0 and its neighbours unpulled; saved and read back */
    {
        calib_t a = { .have = 1, .strength = 100, .unheard = 1u << 8 }, b = { .have = 1, .strength = 100 };
        memcpy(a.match, M, sizeof M), a.match[8] = 0;
        memcpy(b.match, M, sizeof M), b.match[8] = M[7]; /* as if 12.5 kHz matched 10 kHz */
        calib_fit(&a), calib_fit(&b);
        CHECK(a.corr[8] == 0 && NEAR(a.corr[7], b.corr[7], 1e-9));
    }
    /* one comparison's answers, from 6 dB out on either side: its levels and its match */
    static const struct { const char *ans; double level[8], match; } WAY[] = {
        /* louder at 6 and 3, the same at 0; then from 6 below: quieter, the same: edges 1.5, -4.5 */
        { "++0-0", { 6, 3, 0, -6, -3 }, -1.5 },
        /* quieter at -6 and -3, next to a level known to be the same: not asked again */
        { "++0--", { 6, 3, 0, -6, -3 }, 0 },
        /* louder to quieter in one move: halfway, once */
        { "++-0", { 6, 3, 0, 1.5 }, 1.5 },
        { "++-+", { 6, 3, 0, 1.5 }, 0.75 },
        { "++--", { 6, 3, 0, 1.5 }, 2.25 },
        /* not louder yet at 6 and 9: further out; then the other edge from inside the known ones */
        { "00+0-", { 6, 9, 12, 0, -3 }, 4.5 },
        /* louder all the way down */
        { "+++++++", { 6, 3, 0, -3, -6, -9, -12 }, -12 },
    };
    for (size_t w = 0; w < sizeof WAY / sizeof *WAY; ++w)
        for (int side = 1; side >= -1; side -= 2) { /* and mirrored, from quieter up */
            if (side < 0 && strspn(WAY[w].ans, "+") == strlen(WAY[w].ans)) continue; /* that is a band not heard */
            unsigned seed = 1;
            do session_init(&s, seed++);
            while (s.c[s.cur].level != side * CAL_START);
            int c = s.cur, k = 0, again = 0;
            for (int i = 0; i < CAL_CMPS; ++i) s.c[i].done = i != c; /* this one alone */
            for (; WAY[w].ans[k]; ++k) {
                CHECK(!s.c[c].done && s.c[c].level == side * WAY[w].level[k]);
                int a = WAY[w].ans[k] == '0' ? 0 : (WAY[w].ans[k] == '+' ? 1 : -1) * side;
                again = session_answer(&s, a > 0 ? ANS_LOUDER : a < 0 ? ANS_QUIETER : ANS_SAME);
            }
            CHECK(again && s.c[c].done && s.c[c].trials == k && NEAR(session_diff(&s, c), side * WAY[w].match, 1e-9));
        }
    session_t u;
    session_init(&u, 999), session_init(&s, 12345);
    int differ = 0;
    for (int i = 0; i < CAL_CMPS; ++i) differ += u.c[i].level != s.c[i].level;
    CHECK(differ); /* another seed, other starts */
}

static double max_miss(const calib_t *c) {
    preset_t p = { 0 };
    double m = 0;
    calib_bands(c, 100, &p, 0);
    for (int i = 0; i < CAL_BANDS; ++i) m = fmax(m, fabs(preset_db(&p, CAL_FC[i], 48000) - c->corr[i]));
    return m;
}

static void check_fit(void) {
    char text[4096];
    calib_t c = { .have = 1, .strength = 100 };
    /* no differences: no filters */
    calib_fit(&c);
    CHECK(c.nf == 0 && c.err < 0.01);
    /* a peak too loud at 3.15 kHz and a dip at 8 kHz */
    static const double M[CAL_BANDS] = { 0, -2, -6, -3, 0, 1, 4, 2, -1 };
    memcpy(c.match, M, sizeof M);
    calib_fit(&c);
    CHECK(c.corr[2] < -3 && c.corr[2] >= -CAL_CAP); /* cut, smoothed */
    CHECK(c.corr[6] > 0 && c.corr[6] <= 1.5);        /* a boost, halved */
    CHECK(c.nf >= 1 && c.nf <= CAL_FILTERS && c.err <= 1.0 && max_miss(&c) <= 1.0);
    for (int j = 0; j < c.nf; ++j)
        CHECK_QUIET(c.f[j].type == F_PK && c.f[j].fc >= 1000 && c.f[j].fc <= 20000 && c.f[j].q >= 0.7 &&
                    c.f[j].q <= 4 && fabs(c.f[j].gain) <= 2 * CAL_CAP);
    /* the cap: everything far too loud */
    for (int i = 0; i < CAL_BANDS; ++i) c.match[i] = -12;
    calib_fit(&c);
    for (int i = 0; i < CAL_BANDS; ++i) CHECK_QUIET(c.corr[i] == -CAL_CAP);
    CHECK(c.nf <= CAL_FILTERS && c.err <= 1.0);
    /* a jagged one: still within 8 filters, close at the centres */
    static const double J[CAL_BANDS] = { 3, -5, 4, -6, 2, -4, 6, -3, 1 };
    memcpy(c.match, J, sizeof J);
    calib_fit(&c);
    CHECK(c.nf <= CAL_FILTERS && max_miss(&c) <= 1.5);
    /* strength scales it: at 50% about half at each centre */
    memcpy(c.match, M, sizeof M);
    calib_fit(&c);
    preset_t half = { 0 };
    calib_bands(&c, 50, &half, 0);
    for (int i = 0; i < CAL_BANDS; ++i) CHECK_QUIET(NEAR(preset_db(&half, CAL_FC[i], 48000), c.corr[i] / 2, 0.6));
    preset_t none = { 0 }, kept = { 0 };
    calib_bands(&c, 0, &none, 0), calib_bands(&c, 0, &kept, 1);
    CHECK(none.n == 0 && kept.n == c.nf && preset_db(&kept, 3175, 48000) == 0);
    /* with every slider at an end, the preset stays within BANDS_MAX and Pod takes it */
    double v[SLIDERS];
    for (int i = 0; i < SLIDERS; ++i) v[i] = -SLIDER_END;
    c.strength = 70;
    preset_t all = { 0 };
    calib_bands(&c, c.strength, &all, 0), tuning_bands(v, &all, 0);
    CHECK(all.n <= BANDS_MAX && all.n == c.nf + SLIDERS + 3);
    CHECK(preset_text(&all, text, sizeof text) && pod_accepts(text));
    /* the preview's chain (keep) and Apply's text give the same response */
    preset_t k2 = { 0 };
    calib_bands(&c, c.strength, &k2, 1), tuning_bands(v, &k2, 1);
    for (double f = 30; f < 20000; f *= 1.5) CHECK_QUIET(NEAR(preset_db(&k2, f, 48000), preset_db(&all, f, 48000), 1e-9));
    /* the target: 0 to 1 kHz, the centres, held past the last */
    CHECK(calib_target(&c, 500) == 0 && calib_target(&c, 1000) == 0 && NEAR(calib_target(&c, 2000), c.corr[0], 1e-9) &&
          NEAR(calib_target(&c, 8000), c.corr[6], 1e-9) && calib_target(&c, 20000) == c.corr[8]);
}

/* ---- Loudness: BS.1770-4's coefficients, and EBU Tech 3341's minimum test cases -------------- */

static void check_kweight(void) {
    coeff_t k[2];
    kweight(48000, k);
    /* BS.1770-4, annex 1, tables 1 and 2: the coefficients at 48 kHz */
    CHECK(NEAR(k[0].b0, 1.53512485958697, 1e-8) && NEAR(k[0].b1, -2.69169618940638, 1e-8) &&
          NEAR(k[0].b2, 1.19839281085285, 1e-8) && NEAR(k[0].a1, -1.69065929318241, 1e-8) &&
          NEAR(k[0].a2, 0.73248077421585, 1e-8));
    CHECK(k[1].b0 == 1 && k[1].b1 == -2 && k[1].b2 == 1 && NEAR(k[1].a1, -1.99004745483398, 1e-8) &&
          NEAR(k[1].a2, 0.99007225036621, 1e-8));
}

/* a 1 kHz sine on both channels, in segments of (seconds, peak dBFS), as s16 */
static short *tone(const double (*seg)[2], int n, int *frames) {
    int total = 0;
    for (int i = 0; i < n; ++i) total += (int)lround(seg[i][0] * 48000);
    short *lr = malloc(sizeof(short) * 2 * (size_t)total);
    int at = 0;
    for (int i = 0; i < n; ++i) {
        double a = pow(10, seg[i][1] / 20) * 32767;
        for (int j = 0; j < (int)lround(seg[i][0] * 48000); ++j, ++at)
            lr[2 * at] = lr[2 * at + 1] = (short)lrint(a * sin(2 * PI * 1000 * at / 48000));
    }
    *frames = total;
    return lr;
}

static double tone_lufs(const double (*seg)[2], int n) {
    int frames;
    short *lr = tone(seg, n, &frames);
    double l = loudness(lr, frames, 48000, 0).lufs;
    free(lr);
    return l;
}

static void check_loudness(void) {
    /* EBU Tech 3341 (v4), table 1: cases 1 to 5, each to within 0.1 LU */
    static const double C1[][2] = { { 20, -23 } }, C2[][2] = { { 20, -33 } },
                        C3[][2] = { { 10, -36 }, { 60, -23 }, { 10, -36 } },
                        C4[][2] = { { 10, -72 }, { 10, -36 }, { 60, -23 }, { 10, -36 }, { 10, -72 } },
                        C5[][2] = { { 20, -26 }, { 20.1, -20 }, { 20, -26 } };
    double l1 = tone_lufs(C1, 1), l2 = tone_lufs(C2, 1), l3 = tone_lufs(C3, 3), l4 = tone_lufs(C4, 5),
           l5 = tone_lufs(C5, 3);
    printf("loudness: EBU 3341 cases 1-5: %.2f %.2f %.2f %.2f %.2f LUFS (want -23 -33 -23 -23 -23)\n", l1, l2, l3, l4, l5);
    CHECK(NEAR(l1, -23, 0.1) && NEAR(l2, -33, 0.1) && NEAR(l3, -23, 0.1) && NEAR(l4, -23, 0.1) && NEAR(l5, -23, 0.1));
    /* silence, and a signal all under the absolute gate */
    static const double Q[][2] = { { 5, -90 } };
    short zero[2 * 4800] = { 0 };
    CHECK(loudness(zero, 4800, 48000, 0).lufs == LOUD_SILENT && tone_lufs(Q, 1) == LOUD_SILENT);
    /* the peak, before and after a chain */
    int frames;
    short *lr = tone(C1, 1, &frames);
    preset_t p = { 1, { { F_PK, 1000, 6, 1 } } };
    chain_t c;
    chain_make(&p, 48000, 0, &c);
    loud_t a = loudness(lr, frames, 48000, 0), b = loudness(lr, frames, 48000, &c);
    CHECK(NEAR(20 * log10(a.peak), -23, 0.01) && NEAR(20 * log10(b.peak), -17, 0.05));
    CHECK(NEAR(b.lufs - a.lufs, 6, 0.05)); /* a 1 kHz tone through +6 dB at 1 kHz */
    free(lr);
}

/* ---- A against B --------------------------------------------------------------------------------- */

/* stereo noise, about pink (Paul Kellet's filter), at peak dBFS, seeded */
static short *noise(int frames, double rms_db, unsigned seed) {
    short *lr = malloc(sizeof(short) * 2 * (size_t)frames);
    double b[2][7] = { { 0 } };
    double *raw = malloc(sizeof(double) * 2 * (size_t)frames), e = 0;
    for (int i = 0; i < frames; ++i)
        for (int ch = 0; ch < 2; ++ch) {
            double w = (double)rand_next(&seed) / 4294967296.0 * 2 - 1, *k = b[ch];
            k[0] = 0.99886 * k[0] + w * 0.0555179, k[1] = 0.99332 * k[1] + w * 0.0750759;
            k[2] = 0.96900 * k[2] + w * 0.1538520, k[3] = 0.86650 * k[3] + w * 0.3104856;
            k[4] = 0.55000 * k[4] + w * 0.5329522, k[5] = -0.7616 * k[5] - w * 0.0168980;
            raw[2 * i + ch] = k[0] + k[1] + k[2] + k[3] + k[4] + k[5] + k[6] + w * 0.5362, k[6] = w * 0.115926;
            e += raw[2 * i + ch] * raw[2 * i + ch];
        }
    double g = pow(10, rms_db / 20) / sqrt(e / (2.0 * frames)) * 32767;
    for (int i = 0; i < 2 * frames; ++i) {
        double v = raw[i] * g;
        lr[i] = (short)(v > 32767 ? 32767 : v < -32768 ? -32768 : lrint(v));
    }
    free(raw);
    return lr;
}

static void check_match(void) {
    /* the louder turned down, never the quieter up */
    ab_match_t m = ab_match_of(-20, 0.1, -17, 0.1, 0);
    CHECK(m.a_db == 0 && NEAR(m.b_db, -3, 1e-9));
    m = ab_match_of(-17, 0.1, -20, 0.1, 0);
    CHECK(NEAR(m.a_db, -3, 1e-9) && m.b_db == 0);
    /* a peak past the headroom lowers both alike, so the match holds */
    m = ab_match_of(-20, 0.5, -17, 1.4, 0);
    CHECK(NEAR(m.a_db - m.b_db, 3, 1e-9));
    CHECK(NEAR(20 * log10(1.4) + m.b_db, AB_HEADROOM_DB, 1e-9) && 20 * log10(0.5) + m.a_db <= AB_HEADROOM_DB);
    /* a run's turn-down so far holds even when this trial needs less */
    m = ab_match_of(-20, 0.1, -17, 0.1, -4);
    CHECK(NEAR(m.a_db, -4, 1e-9) && NEAR(m.b_db, -7, 1e-9) && m.head_db == -4);
    m = ab_match_of(-20, 0.5, -17, 1.4, -0.5); /* and goes further when it needs more */
    CHECK(m.head_db < -0.5 && NEAR(20 * log10(1.4) + m.b_db, AB_HEADROOM_DB, 1e-9));
    /* nothing to match against silence */
    m = ab_match_of(LOUD_SILENT, 0, -20, 0.1, 0);
    CHECK(m.a_db == 0 && m.b_db == 0);

    /* on pink noise loud enough to need headroom: each test's A and B, as played, equally loud
     * and within the headroom */
    int frames = 10 * 48000;
    short *lr = noise(frames, -12, 3);
    static const preset_t P[] = { { 1, { { F_PK, 1000, 12, 1.41 } } }, { 1, { { F_PK, 125, 12, 1.41 } } },
                                  { 1, { { F_PK, 8000, -12, 1.41 } } }, { 1, { { F_HSC, 4000, -6, 0.7 } } },
                                  { .n = 0 } };
    for (size_t i = 0; i < sizeof P / sizeof *P; ++i) {
        ab_cfg_t c = ab_config(lr, frames, &P[i], 0, 0, &m);
        chain_t a = { .n = 0, .g = c.ga };
        loud_t la = loudness(lr, frames, 48000, &a), lb = loudness(lr, frames, 48000, &c.b);
        CHECK_QUIET(NEAR(la.lufs, lb.lufs, 0.01));
        CHECK_QUIET(20 * log10(la.peak) <= AB_HEADROOM_DB + 1e-6 && 20 * log10(lb.peak) <= AB_HEADROOM_DB + 1e-6);
        CHECK_QUIET(m.a_db <= 0 && m.b_db <= 0);
        if (!P[i].n) CHECK_QUIET(m.a_db == m.b_db);
    }
    free(lr);
}

/* the largest step between neighbouring samples of out's left channel, over [from, to) */
static double max_step(const float *out, int from, int to) {
    double s = 0;
    for (int i = from > 0 ? from : 1; i < to; ++i) s = fmax(s, fabs(out[2 * i] - out[2 * (i - 1)]));
    return s;
}

#define B 1024
static void check_ab_block(void) {
    /* a 997 Hz sine at -12 dBFS, its period not a divisor of the loop: as A and B differ by a
     * +12 dB peak at 1.5 kHz, B is the sine shifted in phase (and matched in level), which a hard
     * cut would jump */
    int frames = 3 * 48000;
    short *lr = malloc(sizeof(short) * 2 * (size_t)frames);
    for (int i = 0; i < frames; ++i)
        lr[2 * i] = lr[2 * i + 1] = (short)lrint(0.25 * 32767 * sin(2 * PI * 997 * i / 48000));
    preset_t p = { 1, { { F_PK, 1500, 12, 1.41 } } };
    ab_match_t m;
    ab_cfg_t cfg = ab_config(lr, frames, &p, 0, 0, &m), flat;
    flat = ab_config(lr, frames, &(preset_t){ .n = 0 }, 0, 0, &m);
    static float out[2 * 40 * B];
    ab_t s;
    ab_init(&s, lr, frames, &cfg);
    /* blocks: 0 fade in; 1-9 A; 10 to B; 11-19 B; 20 back to A; 21-24 A */
    for (int k = 0; k < 25; ++k) ab_block(&s, 0, k >= 10 && k < 20, 1, 0, out + 2 * k * B, B);
    CHECK(fabs(out[0]) < 1e-3); /* the start fades in */
    for (int i = B; i < 10 * B; ++i) CHECK_QUIET(out[2 * i] == cfg.ga * (float)(lr[2 * i] / 32768.0f));
    double sine = 2 * PI * 997 / 48000 * 0.25; /* the sine's own largest step */
    double ma = max_step(out, B, 10 * B), mb = max_step(out, 11 * B, 20 * B), mx = max_step(out, 10 * B - 1, 11 * B + 1),
           mx2 = max_step(out, 20 * B - 1, 21 * B + 1);
    printf("ab: largest step A %.4f, B %.4f, switching %.4f and %.4f (the sine's own %.4f)\n", ma, mb, mx, mx2, sine);
    CHECK(mx <= 1.05 * fmax(ma, mb) && mx2 <= 1.05 * fmax(ma, mb));
    CHECK(fmax(ma, mb) <= 1.01 * sine * fmax(cfg.ga, 1));

    /* B = A (no change): the switch leaves the signal exactly as it was */
    ab_init(&s, lr, frames, &flat);
    for (int k = 0; k < 6; ++k) ab_block(&s, 0, k >= 3, 1, 0, out + 2 * k * B, B);
    double worst = 0;
    for (int i = B; i < 6 * B; ++i) worst = fmax(worst, fabs(out[2 * i] - lr[2 * i] / 32768.0f));
    CHECK(worst < 1e-6);

    /* pause: one block's fade to silence, the place held, then on from there */
    ab_init(&s, lr, frames, &flat);
    ab_block(&s, 0, 0, 1, 0, out, B), ab_block(&s, 0, 0, 1, 0, out, B);
    int pos = s.pos;
    ab_block(&s, 0, 0, 0, 0, out, B);
    CHECK(fabs(out[2 * (B - 1)]) < 1e-6 && s.pos == pos + B);
    ab_block(&s, 0, 0, 0, 0, out, B);
    CHECK(s.pos == pos + B && max_step(out, 0, B) == 0 && fabs(out[0]) == 0);
    ab_block(&s, 0, 0, 1, 0, out, B); /* faded in from where it stopped */
    CHECK(NEAR(out[2 * (B - 1)], lr[2 * (pos + 2 * B - 1)] / 32768.0f, 1e-6));

    /* restart: a block fades out, then the start fades in */
    ab_block(&s, 0, 0, 1, 1, out, B);
    CHECK(fabs(out[2 * (B - 1)]) < 1e-6 && s.pos == 0);
    ab_block(&s, 0, 0, 1, 0, out, B);
    CHECK(s.pos == B && NEAR(out[2 * (B - 1)], lr[2 * (B - 1)] / 32768.0f, 1e-6));
    /* paused, a restart goes back at once and stays silent */
    ab_block(&s, 0, 0, 0, 0, out, B), ab_block(&s, 0, 0, 0, 1, out, B);
    CHECK(s.pos == 0 && out[0] == 0);

    /* a new config on B fades from the old filter to the new: no step past the sine's own */
    ab_init(&s, lr, frames, &cfg);
    for (int k = 0; k < 8; ++k) ab_block(&s, k == 4 ? &flat : 0, 1, 1, 0, out + 2 * k * B, B);
    CHECK(max_step(out, B, 8 * B) <= 1.05 * fmax(ma, mb));
    free(lr);

    /* the loop point: the last 50 ms mixed into the first, so the join is as smooth as the rest */
    int n = 2 * 48000;
    short *x = malloc(sizeof(short) * 2 * (size_t)n);
    for (int i = 0; i < n; ++i) x[2 * i] = x[2 * i + 1] = (short)lrint(0.25 * 32767 * sin(2 * PI * 997 * i / 48000));
    short last = x[2 * (n - AB_LOOP_FADE)];
    int loop = ab_loop(x, n, AB_LOOP_FADE);
    CHECK(loop == n - AB_LOOP_FADE);
    CHECK(abs(x[0] - last) < 30); /* the first sample is now almost the one the loop's end leads to */
    ab_init(&s, x, loop, &flat);
    s.pos = loop - 2 * B; /* past the fade in, across the join */
    s.level = 1;
    for (int k = 0; k < 4; ++k) ab_block(&s, 0, 0, 1, 0, out + 2 * k * B, B);
    /* equal power: a tone, unlike music, is the same signal either side, so it may swell by up to
     * sqrt 2 through the fade; a click would be a jump far past that */
    double join = max_step(out, 0, 4 * B);
    printf("ab: loop join's largest step %.4f (the sine's own %.4f)\n", join, sine * flat.ga);
    CHECK(join <= sqrt(2) * 1.01 * sine * flat.ga);
    CHECK(ab_loop(x, 100, 60) == 100); /* too short to loop that way: left as it is */
    free(x);
}
#undef B

/* ---- Phase 2: the staircase, the bands, the history, the material, the modes ----------------- */

/* A simulated listener: right with chance c + (1 - c) / (1 + e^-((g - t) / sp)) at gain g. */
typedef struct {
    double chance, t, spread;
    unsigned seed;
} listener_t;

static int hears(listener_t *l, double g) {
    double p = l->chance + (1 - l->chance) / (1 + exp(-(g - l->t) / l->spread));
    return (double)rand_next(&l->seed) / 4294967296.0 < p;
}

/* where that listener is right 70.7% of the time */
static double point70(const listener_t *l) {
    double want = STAIR_TARGET / 100;
    return l->t - l->spread * log((1 - l->chance) / (want - l->chance) - 1);
}

/* runs of the staircase on a listener: their mean threshold, its spread, and how often two runs in a
 * row land within one small step of each other */
static void stair_sim(const stair_rules_t *r, listener_t l, int runs, double *mean, double *sd, double *pairs, int *ends) {
    double sum = 0, sum2 = 0, prev = -1;
    int close = 0, n = 0;
    memset(ends, 0, sizeof(int) * 5);
    for (int i = 0; i < runs; ++i) {
        stair_t st;
        stair_init(&st, r);
        while (!st.done) stair_answer(&st, hears(&l, st.level));
        ++ends[st.done];
        double t = stair_threshold(&st);
        if (t < 0) continue;
        sum += t, sum2 += t * t, ++n;
        if (prev >= 0) close += fabs(t - prev) <= r->small;
        prev = t;
    }
    *mean = sum / n, *sd = sqrt(sum2 / n - *mean * *mean), *pairs = (double)close / (n - 1);
}

static void check_stair(void) {
    /* the steps by hand: two right make it harder by the big step, one wrong easier; reversals */
    stair_rules_t r = { 12, 3, 12, 3, 1.5 };
    stair_t st;
    stair_init(&st, &r);
    stair_answer(&st, 1);
    CHECK(st.level == 12 && !st.reversals);
    stair_answer(&st, 1);
    CHECK(st.level == 9 && st.dir == -1);
    stair_answer(&st, 0);
    CHECK(st.level == 12 && st.reversals == 1 && st.rev[0] == 9);
    stair_answer(&st, 1), stair_answer(&st, 1); /* the second reversal: its move is a small step */
    CHECK(st.level == 10.5 && st.reversals == 2 && st.rev[1] == 12 && !st.trials_late);
    stair_answer(&st, 1), stair_answer(&st, 1);
    CHECK(st.level == 9 && st.trials_late == 2 && st.right_late == 2);
    CHECK(NEAR(stair_threshold(&st), 10.5, 1e-9));

    /* a listener who always hears it runs into the floor; one who never does, the cap */
    stair_init(&st, &r);
    while (!st.done) stair_answer(&st, 1);
    CHECK(st.done == STAIR_FLOOR && st.level == 3 && stair_threshold(&st) == 3); /* all right: the best score, not none */
    stair_init(&st, &r);
    while (!st.done) stair_answer(&st, 0);
    CHECK(st.done == STAIR_CAP && st.level == 12 && stair_threshold(&st) == 12);
    stair_init(&st, &r); /* two mistakes on the way down don't keep the score above where it ended */
    for (int i = 0; !st.done; ++i) stair_answer(&st, i != 2 && i != 5);
    CHECK(st.done == STAIR_FLOOR && st.reversals >= 2 && stair_threshold(&st) == 3);

    /* Levitt: 2-down/1-up converges on the 70.7% point. Simulated listeners whose point is known,
     * at the modes' own rules: the mean threshold within half a small step of it */
    const drill_t *pd = mode_find("peakdip"), *oct = mode_find("peakoct");
    struct {
        const stair_rules_t *r;
        listener_t l;
    } SIM[] = {
        { &pd->rules, { 0.5, 4, 1.5, 11 } },  /* Peak or dip: chance a half */
        { &pd->rules, { 0.5, 7, 1, 12 } },
        { &oct->rules, { 0.1, 6, 1.5, 13 } }, /* ten bands: chance a tenth */
        { &oct->rules, { 0.1, 9, 1, 14 } },
    };
    for (size_t i = 0; i < sizeof SIM / sizeof *SIM; ++i) {
        double mean, sd, pairs, want = point70(&SIM[i].l);
        int ends[5];
        stair_sim(SIM[i].r, SIM[i].l, 400, &mean, &sd, &pairs, ends);
        printf("stair: chance %.2f, 70.7%% point %.2f dB: mean threshold %.2f dB, sd %.2f, two runs within a step %.0f%%, "
               "%d converged, %d at the floor, %d at the cap, %d long\n",
               SIM[i].l.chance, want, mean, sd, 100 * pairs, ends[STAIR_CONVERGED], ends[STAIR_FLOOR], ends[STAIR_CAP],
               ends[STAIR_LONG]);
        CHECK_QUIET(NEAR(mean, want, SIM[i].r->small / 2));
    }
}

static void check_bands(void) {
    double db[THIRDS];
    CHECK(NEAR(third_fc(0), 31.25, 1e-9) && NEAR(third_fc(15), 1000, 1e-9) && NEAR(third_fc(27), 16000, 1e-9));
    /* pink noise has as much in every third octave: each within 1.5 dB of the average, and every
     * band revealed */
    int frames = 10 * 48000;
    short *lr = malloc(sizeof(short) * 2 * (size_t)frames);
    pink_noise(lr, frames, -16, 5);
    bands_measure(lr, frames, 48000, db);
    double worst = 0;
    for (int k = 0; k < THIRDS; ++k) worst = fmax(worst, fabs(band_level(db, third_fc(k), third_fc(k))));
    printf("bands: pink noise's third octaves within %.2f dB of their average\n", worst);
    CHECK(worst < 1.5);
    CHECK(band_revealed(db, 22, 44) && band_revealed(db, 11314, 22627));
    /* tones at 125 Hz and 1 kHz: those octaves are there, 8 and 16 kHz aren't */
    for (int i = 0; i < frames; ++i)
        lr[2 * i] = lr[2 * i + 1] =
            (short)lrint(8000 * (sin(2 * PI * 125 * i / 48000.0) + sin(2 * PI * 1000 * i / 48000.0)));
    bands_measure(lr, frames, 48000, db);
    double oct = sqrt(2);
    CHECK(band_revealed(db, 125 / oct, 125 * oct) && band_revealed(db, 1000 / oct, 1000 * oct));
    CHECK(!band_revealed(db, 8000 / oct, 8000 * oct) && !band_revealed(db, 16000 / oct, 16000 * oct));
    CHECK(band_level(db, 125 / oct, 125 * oct) > band_level(db, 4000 / oct, 4000 * oct) + 30);
    free(lr);
}

static const char *row_of(const trial_rec_t *trial) {
    static char row[1024];
    history_row(trial, row, sizeof row);
    return row;
}

static void check_history(void) {
    char path[PATH_N], row[1024], *s;
    trial_rec_t t = { 1700000000, 1700000060, "band-peak", "octave", "1000", 9, 1.41, "2000", 0,
                      "/mnt/mmc/Music/Simon, Garfunkel/\"Boxer\".flac" };
    int n = history_row(&t, row, sizeof row);
    CHECK(n > 0 && row[n - 1] == '\n');
    CHECK(strstr(row, ",band-peak,octave,1000,9,1.41,2000,0,\"/mnt/mmc/Music/Simon, Garfunkel/\"\"Boxer\"\".flac\"\n"));
    CHECK(!history_row(&t, row, 40)); /* too long for the room: nothing half written */
    snprintf(path, sizeof path, "%s/" HISTORY_FILE, dir);
    unlink(path);
    trial_rec_t u = t;
    u.material = "pink noise", u.correct = 1, u.gain = -4.5, u.mode = "name", u.band = "less air", u.answer = "darker";
    CHECK(history_add(&t) && history_add(&u));
    CHECK((s = file_get(path, 0)) && !strncmp(s, HISTORY_HEAD, strlen(HISTORY_HEAD)));
    CHECK(s && strstr(s, ",name,octave,less air,-4.5,1.41,darker,1,pink noise\n") && !strstr(s + 1, HISTORY_HEAD));
    int lines = 0;
    for (char *c = s; c && *c; ++c) lines += *c == '\n';
    CHECK(lines == 3);
    free(s);
    /* the card fills up partway through a row: none of it stays, and the next one is a row of its own */
    struct stat before, after;
    struct rlimit all, full;
    CHECK(!stat(path, &before) && !getrlimit(RLIMIT_FSIZE, &all));
    full = all, full.rlim_cur = (rlim_t)before.st_size + 50; /* write() then takes just 50 bytes, as from a full card */
    signal(SIGXFSZ, SIG_IGN);
    CHECK(!setrlimit(RLIMIT_FSIZE, &full));
    int added = history_add(&t);
    CHECK(!setrlimit(RLIMIT_FSIZE, &all));
    CHECK(!added && !stat(path, &after) && after.st_size == before.st_size);
    CHECK(history_add(&u) && (s = file_get(path, 0)) && !strcmp(s + before.st_size, row_of(&u)));
    free(s);
    unlink(path); /* and in a new one */
    full.rlim_cur = sizeof HISTORY_HEAD + 20;
    CHECK(!setrlimit(RLIMIT_FSIZE, &full));
    added = history_add(&t);
    CHECK(!setrlimit(RLIMIT_FSIZE, &all));
    CHECK(!added && history_add(&u) && (s = file_get(path, 0)) && !strncmp(s, HISTORY_HEAD, strlen(HISTORY_HEAD)) &&
          !strcmp(s + strlen(HISTORY_HEAD), row_of(&u)));
    free(s);
}

static void check_material(void) {
    material_t m;
    char path[PATH_N], name[PATH_N + 16];
    snprintf(path, sizeof path, "%s/material.txt", dir);
    unlink(path);
    material_get(&m);
    CHECK(m.kind == MAT_CARD && !strcmp(material_name(&m, name, sizeof name), "Whole card"));
    for (int k = MAT_CARD; k <= MAT_NOISE; ++k) {
        if (k == MAT_FOLDER) continue;
        material_t w = { k, "" };
        CHECK_QUIET(material_set(&w));
        material_get(&m);
        CHECK_QUIET(m.kind == k);
    }
    material_t f = { MAT_FOLDER, "" };
    snprintf(f.dir, sizeof f.dir, "%s/Music", card_dir);
    CHECK(material_set(&f));
    material_get(&m);
    CHECK(m.kind == MAT_FOLDER && strstr(m.dir, "/card/Music"));
    CHECK(!strcmp(material_name(&m, name, sizeof name), "Folder: Music"));
    put("material.txt", "folder /nowhere/at/all\n"); /* off the card, or gone: the whole card */
    material_get(&m);
    CHECK(m.kind == MAT_CARD);
    put("material.txt", "nonsense\n");
    material_get(&m);
    CHECK(m.kind == MAT_CARD);
    /* pink noise: its level, the same from the same seed, another from another */
    short a[2 * 48000], b[2 * 48000];
    pink_noise(a, 48000, -16, 9), pink_noise(b, 48000, -16, 9);
    double e = 0;
    for (int i = 0; i < 2 * 48000; ++i) e += (double)a[i] * a[i];
    CHECK(NEAR(10 * log10(e / (2 * 48000)) - 20 * log10(32767), -16, 0.05) && !memcmp(a, b, sizeof a));
    pink_noise(b, 48000, -16, 10);
    CHECK(memcmp(a, b, sizeof a));
}

/* each label names its centre (to 2%), centres rise, and every gain a run can reach is on the
 * small step's grid; a word level's words are distinct, and dips start easier than peaks */
static void check_modes(void) {
    for (int i = 0; i < MODE_COUNT; ++i) {
        const drill_t *m = &MODES[i];
        const char *label[MODE_BANDS_MAX];
        CHECK_QUIET(mode_find(m->key) == m && m->n <= MODE_BANDS_MAX && mode_choices(m, label) == (m->kind == MODE_PEAKDIP ? 2 : m->n));
        for (int k = 0; m->kind == MODE_WORD && k < m->n; ++k) {
            CHECK_QUIET(m->word[k] >= 0 && m->word[k] < WORDS && !strcmp(label[k], WORD[m->word[k]].word));
            for (int j = 0; j < k; ++j) CHECK_QUIET(m->word[j] != m->word[k]);
        }
        for (int k = 0; m->kind != MODE_WORD && k < m->n; ++k) {
            char *end;
            double v = strtod(m->label[k], &end);
            if (end != m->label[k]) CHECK_QUIET(NEAR(v * (*end == 'k' ? 1000 : 1), m->fc[k], 0.02 * m->fc[k]));
            if (k) CHECK_QUIET(m->fc[k] > m->fc[k - 1]);
            CHECK_QUIET(m->fc[k] * pow(2, m->octaves / 2) < 24000);
        }
        const stair_rules_t *r = &m->rules;
        CHECK_QUIET(r->floor <= r->start && r->start <= r->cap && fmod(r->start - r->floor, r->small) == 0 &&
                    fmod(r->big, r->small) == 0);
    }
    CHECK(!mode_find("nothing") && !mode_find(0));
    const drill_t *pk = mode_find("peakoct"), *dp = mode_find("dipoct");
    CHECK(pk && dp && pk->sign == 1 && dp->sign == -1 && dp->rules.start > pk->rules.start && dp->rules.floor == pk->rules.floor);
}

/* The word table: every word's change bends the response its way where it says (a peak at fc, a
 * shelf at its end, a tilt both ends), at the level asked; no two words make the same change;
 * Attune's words keep Attune's filters. */
static void check_words(void) {
    double f[3] = { 20, 0, 20000 }, r[3];
    for (int w = 0; w < WORDS; ++w) {
        const word_t *d = &WORD[w];
        preset_t p;
        word_change(w, 6, &p);
        f[1] = d->fc;
        preset_response(&p, 48000, f, r, 3);
        int s = d->sign;
        if (d->type == F_PK) CHECK_QUIET(NEAR(r[1], 6 * s, 0.01) && fabs(r[0]) < 0.5);
        if (d->type == F_LSC) CHECK_QUIET(NEAR(r[0], 6 * s, 0.3) && fabs(r[2]) < 0.1);
        if (d->type == F_HSC) CHECK_QUIET(NEAR(r[2], 6 * s, 0.6) && fabs(r[0]) < 0.1);
        if (d->type == W_TILT) CHECK_QUIET(NEAR(r[2] - r[0], 6 * s, 0.3) && fabs(r[1]) < 0.01);
        double lo, hi;
        word_span(w, &lo, &hi);
        CHECK_QUIET(lo < hi && lo >= 20 && hi <= 20000 && (d->type == W_TILT || (lo <= d->fc && d->fc <= hi)));
        if (d->type == F_PK) CHECK_QUIET(hi / lo >= 2 - 1e-9);
        for (int v = 0; v < w; ++v)
            CHECK_QUIET(strcmp(WORD[v].word, d->word) &&
                        (WORD[v].type != d->type || WORD[v].fc != d->fc || WORD[v].q != d->q || WORD[v].sign != d->sign));
    }
    /* q2-attune's SLIDER: warmth PK 300 Hz Q 1, + warmer; air HSC 10 kHz Q 0.7; tilt 1 kHz Q 0.5 */
    CHECK(WORD[W_WARMER].type == F_PK && WORD[W_WARMER].fc == 300 && WORD[W_WARMER].q == 1 && WORD[W_WARMER].sign > 0);
    CHECK(WORD[W_MORE_AIR].type == F_HSC && WORD[W_MORE_AIR].fc == 10000 && WORD[W_MORE_AIR].q == 0.7);
    CHECK(WORD[W_DARKER].type == W_TILT && WORD[W_DARKER].fc == 1000 && WORD[W_DARKER].q == 0.5 && WORD[W_DARKER].sign < 0);
    char t[96];
    word_text(W_WARMER, 6, t, sizeof t);
    CHECK(!strcmp(t, "a peak at 300 Hz, +6.0 dB"));
    word_text(W_LESS_AIR, 4.5, t, sizeof t);
    CHECK(!strcmp(t, "a treble shelf from 10 kHz, \xe2\x88\x92" "4.5 dB"));
    word_text(W_BRIGHTER, 3, t, sizeof t);
    CHECK(!strcmp(t, "a tilt about 1 kHz, +3.0 dB"));
    hz_text(1259.92, t, sizeof t);
    CHECK(!strcmp(t, "1.26 kHz"));
}

/* Spot and fix, the score: a perfect fix leaves nothing (the cookbook's peaks at +g and -g, same fc and Q,
 * are each other's inverse), no fix leaves it all, the wrong sign doubles it; a near fix scores
 * near; the grid covers the hidden range */
static void check_fix(void) {
    band_t h = { F_PK, fix_hz(6), 9, FIX_Q };
    preset_t p = { 1, { h } }, both;
    double before = fix_rms(&p);
    fix_both(&h, 6, -9, &both);
    CHECK(before > 1 && fix_rms(&both) < 1e-6);
    fix_both(&h, 6, 0, &both);
    CHECK(NEAR(fix_rms(&both), before, 1e-9));
    fix_both(&h, 6, 9, &both);
    double twice = fix_rms(&both);
    fix_both(&h, 7, -9, &both); /* a sixth of an octave off */
    double near = fix_rms(&both);
    fix_both(&h, 6, -7, &both); /* 2 dB short */
    double shy = fix_rms(&both);
    printf("fix: +9 dB at 2 kHz: %.2f dB RMS; doubled %.2f; a sixth of an octave off %.2f; 2 dB short %.2f\n", before, twice,
           near, shy);
    CHECK(NEAR(twice, 2 * before, 0.15 * before) && near < FIX_FIXED * before && shy < FIX_FIXED * before);
    fix_both(&h, 9, -9, &both); /* half an octave off: not fixed */
    CHECK(fix_rms(&both) > FIX_FIXED * before);
    CHECK(NEAR(fix_hz(0), 1000, 1e-9) && NEAR(fix_hz(FIX_K_MIN), 31.25, 1e-9) && NEAR(fix_hz(FIX_K_MAX), 16000, 1e-9) &&
          NEAR(fix_hz(FIX_HIDE_MIN), 62.5, 1e-9) && NEAR(fix_hz(FIX_HIDE_MAX), 8000, 1e-9));
}

/* ---- Phase 5: results read back, the break reminder ------------------------------------------ */

/* a run on a simulated listener, its rows appended to csv; its staircase, as the run kept it */
static void sim_run(char *csv, size_t room, const char *key, time_t start, listener_t l, int stop_after, stair_t *st) {
    const drill_t *m = mode_find(key);
    char row[1024], band[16], ans[16];
    stair_init(st, &m->rules);
    for (int t = 0; !st->done && t != stop_after; ++t) {
        int right = hears(&l, st->level), k = t % m->n;
        snprintf(band, sizeof band, "%.6g", m->fc[k]);
        snprintf(ans, sizeof ans, "%.6g", m->fc[right ? k : (k + 1) % m->n]);
        trial_rec_t r = { start, start + t * 20, m->csv_mode, m->csv_level, band, m->sign * st->level, m->q, ans, right,
                          "/mnt/mmc/Music/A, \"B\"\n.flac" }; /* a comma, quotes and a line end to read back */
        stair_answer(st, right);
        history_row(&r, row, sizeof row);
        strncat(csv, row, room - strlen(csv) - 1);
        if (t % 5 == 2) { /* a no-change trial after it, answered with a band: Results must skip it */
            trial_rec_t c = { start, start + t * 20 + 10, m->csv_mode, m->csv_level, CATCH_BAND, 0, 0, ans, 0, "pink noise" };
            history_row(&c, row, sizeof row);
            strncat(csv, row, room - strlen(csv) - 1);
        }
    }
}

/* No-change trials: never the first, never two in a row, about one in CATCH_EVERY */
/* A fake ALSA for pcm_write_all: each write takes what the script says (a frame count, a negative
 * error, or everything once the script ends), and the frames taken are kept to check. */
static struct {
    const long *script;
    int n, at, recovers, recover_fails;
    short out[2 * 4096];
    unsigned taken;
} fw;

static long fake_writei(void *p, const short *lr, unsigned long frames) {
    (void)p;
    long k = fw.at < fw.n ? fw.script[fw.at++] : (long)frames;
    if (k > (long)frames) k = (long)frames;
    if (k > 0) memcpy(fw.out + 2 * fw.taken, lr, 4 * (size_t)k), fw.taken += (unsigned)k;
    return k;
}

static int fake_recover(void *p, int err) { return (void)p, ++fw.recovers, fw.recover_fails ? err : 0; }

static int write_run(const long *script, int n, int recover_fails, unsigned *underruns) {
    static short in[2 * 1024];
    for (int i = 0; i < 2 * 1024; ++i) in[i] = (short)(i / 2 * (i % 2 ? -1 : 1)); /* frame i: i, -i */
    memset(&fw, 0, sizeof fw);
    fw.script = script, fw.n = n, fw.recover_fails = recover_fails;
    *underruns = 0;
    return pcm_write_all(0, in, 1024, fake_writei, fake_recover, underruns);
}

static int write_whole(void) { /* every frame once, in order */
    if (fw.taken != 1024) return 0;
    for (unsigned i = 0; i < 1024; ++i)
        if (fw.out[2 * i] != (short)i || fw.out[2 * i + 1] != (short)-(int)i) return 0;
    return 1;
}

static void check_pcm_write(void) {
    unsigned u;
    CHECK(write_run(0, 0, 0, &u) == 0 && write_whole() && fw.at == 0 && !fw.recovers);
    const long short_write[] = { 384 }; /* the rest goes on from frame 384 */
    CHECK(write_run(short_write, 1, 0, &u) == 0 && write_whole() && !u);
    const long pieces[] = { 1, 500, 2, 0, 300 };
    CHECK(write_run(pieces, 5, 0, &u) == 0 && write_whole());
    const long underrun[] = { -EPIPE }; /* recovered, then the same frames again */
    CHECK(write_run(underrun, 1, 0, &u) == 0 && write_whole() && u == 1 && fw.recovers == 1);
    const long late[] = { 600, -EPIPE, 100, -EPIPE };
    CHECK(write_run(late, 4, 0, &u) == 0 && write_whole() && u == 2 && fw.recovers == 2);
    const long gone[] = { 10, -ENODEV, -ENODEV, -ENODEV, -ENODEV }; /* never writes again */
    CHECK(write_run(gone, 5, 0, &u) == -ENODEV && fw.recovers == PCM_RECOVER_MAX && fw.taken == 10);
    const long lost[] = { -EIO };
    CHECK(write_run(lost, 1, 1, &u) == -EIO && fw.recovers == 1);
    static long stuck[PCM_IDLE_MAX]; /* zeros: no progress at all */
    CHECK(write_run(stuck, PCM_IDLE_MAX, 0, &u) == -EIO && fw.at == PCM_IDLE_MAX);
}

/* The wheel's choice: Find the peak's and the dip's box wraps round through No change (the last
 * stop); Peak or dip? and the words stop at the ends */
static void check_choice_step(void) {
    const drill_t *oct = mode_find("peakoct"), *dip = mode_find("dip3lo"), *pd = mode_find("peakdip"),
                  *w8 = mode_find("words8");
    const char *c[MODE_BANDS_MAX];
    int n = mode_choices(oct, c); /* 10 bands, No change at 10 */
    CHECK(n == 10 && choice_step(oct, 5, 1, n) == 6 && choice_step(oct, 9, 1, n) == 10);
    CHECK(choice_step(oct, 10, 1, n) == 0 && choice_step(oct, 0, -1, n) == 10); /* round both ways */
    CHECK(choice_step(oct, 9, 3, n) == 1 && choice_step(oct, 1, -3, n) == 9 && choice_step(oct, 4, 22, n) == 4);
    int nd = mode_choices(dip, c);
    CHECK(dip && choice_step(dip, nd, 1, nd) == 0 && choice_step(dip, 0, -1, nd) == nd);
    int np = mode_choices(pd, c); /* Peak, Dip, No change: no wrapping */
    CHECK(np == 2 && choice_step(pd, 2, 1, np) == 2 && choice_step(pd, 0, -1, np) == 0 && choice_step(pd, 0, 5, np) == 2);
    int nw = mode_choices(w8, c);
    CHECK(choice_step(w8, nw, 1, nw) == nw && choice_step(w8, 0, -3, nw) == 0 && choice_step(w8, 2, 1, nw) == 3);
}

/* Spot and fix's controls: choose a box with the wheel, edit it with Centre, fast turns */
static void check_fix_ctl(void) {
    fix_ctl_t c;
    fix_ctl_start(&c);
    CHECK(c.focus == FOCUS_FREQ && !c.editing && c.k == 0 && c.g == 0);
    /* choosing: the wheel moves among the boxes and stops at the ends, changing nothing */
    int changed = fix_ctl_wheel(&c, 1, 1000);
    CHECK(!changed && c.focus == FOCUS_GAIN && c.k == 0 && c.g == 0);
    fix_ctl_wheel(&c, 5, 1010);
    CHECK(c.focus == FOCUS_CHECK);
    fix_ctl_wheel(&c, -9, 1020);
    CHECK(c.focus == FOCUS_FREQ);
    CHECK(!fix_ctl_return(&c)); /* not editing: Return is the menu's */
    /* editing Frequency: slow steps are a sixth of an octave each */
    CHECK(!fix_ctl_centre(&c) && c.editing && c.focus == FOCUS_FREQ);
    CHECK(fix_ctl_wheel(&c, 1, 2000) && c.k == 1);
    CHECK(fix_ctl_wheel(&c, 1, 3000) && c.k == 2);
    CHECK(fix_ctl_wheel(&c, -2, 4000) && c.k == 0 && c.focus == FOCUS_FREQ); /* the wheel edits, not chooses */
    /* a fast turn: the fourth step within 250 ms, and those after it, are half an octave */
    fix_ctl_wheel(&c, 1, 5000), fix_ctl_wheel(&c, 1, 5050), fix_ctl_wheel(&c, 1, 5100);
    CHECK(c.k == 3);
    fix_ctl_wheel(&c, 1, 5150);
    CHECK(c.k == 3 + FIX_FAST_FREQ);
    fix_ctl_wheel(&c, -1, 5200);
    CHECK(c.k == 3);
    fix_ctl_wheel(&c, 1, 6000); /* slow again */
    CHECK(c.k == 4);
    for (int i = 0; i < 40; ++i) fix_ctl_wheel(&c, 1, 7000 + 10 * i);
    CHECK(c.k == FIX_K_MAX && !fix_ctl_wheel(&c, 1, 7500)); /* stops at 16 kHz, reporting no change */
    for (int i = 0; i < 80; ++i) fix_ctl_wheel(&c, -1, 8000 + 10 * i);
    CHECK(c.k == FIX_K_MIN);
    /* Centre finishes editing; a quick edit straight after starts slow */
    CHECK(!fix_ctl_centre(&c) && !c.editing && c.k == FIX_K_MIN);
    fix_ctl_wheel(&c, 1, 9000);
    CHECK(c.focus == FOCUS_GAIN);
    fix_ctl_centre(&c);
    fix_ctl_wheel(&c, -1, 9010);
    CHECK(c.editing && c.g == -FIX_GAIN_STEP);
    fix_ctl_wheel(&c, -1, 9020), fix_ctl_wheel(&c, -1, 9030), fix_ctl_wheel(&c, -1, 9040);
    CHECK(c.g == -3 * FIX_GAIN_STEP - FIX_FAST_GAIN * FIX_GAIN_STEP); /* 0.5 x3, then 2 dB */
    for (int i = 0; i < 40; ++i) fix_ctl_wheel(&c, -1, 9100 + 10 * i);
    CHECK(c.g == -FIX_GAIN_MAX && c.k == FIX_K_MIN); /* gain alone changed */
    /* Return finishes editing too, then is the menu's again */
    CHECK(fix_ctl_return(&c) && !c.editing && !fix_ctl_return(&c));
    /* Check: only by choosing it; Centre on it checks without editing */
    fix_ctl_wheel(&c, 1, 10000);
    CHECK(c.focus == FOCUS_CHECK && fix_ctl_centre(&c) && !c.editing);
    CHECK(!fix_ctl_wheel(&c, 1, 10010) && c.focus == FOCUS_CHECK);
    /* a new attempt starts over */
    fix_ctl_start(&c);
    CHECK(c.focus == FOCUS_FREQ && !c.editing && c.k == 0 && c.g == 0 && !c.steps[0]);
}

static void check_catch(void) {
    unsigned seed = 7;
    int last = 0, n = 0, twice = 0, first = 0;
    for (int t = 0; t < 80000; ++t) {
        int c = catch_next(&seed, t % 40, last);
        first |= c && t % 40 == 0, twice |= c && last, n += c, last = c;
    }
    double share = n / 80000.0; /* 1/8 of the trials after a real one: 1/9 */
    CHECK(!first && !twice && share > 0.10 && share < 0.12);
}

static void check_results(void) {
    static char csv[1 << 18];
    static results_t r;
    stair_t a, b, c;
    strcpy(csv, HISTORY_HEAD);
    sim_run(csv, sizeof csv, "peakoct", 1700000000, (listener_t){ 0.1, 6, 1.5, 21 }, -1, &a);
    strcat(csv, "garbage line with no fields\n");
    strcat(csv, "2023-11-14T22:13:20,2023-11-14T22:13:20,nomode,x,1000,3,1,1000,1,x\n"); /* a mode unknown here */
    sim_run(csv, sizeof csv, "peakoct", 1700003600, (listener_t){ 0.1, 4, 1.5, 22 }, -1, &b);
    sim_run(csv, sizeof csv, "dip3", 1700007200, (listener_t){ 1.0 / 3, 8, 1.5, 23 }, 7, &c); /* ended early */
    /* Spot and fix: a 9 dB peak, 2.61 dB RMS, with 0.65 left: three quarters removed; and one made worse */
    strcat(csv, "2023-11-15T01:00:00,2023-11-15T01:00:10,fixit,octave,2000,9,1.41,\"1782 Hz -9.0 dB, 0.65 dB left\",1,pink noise\n");
    strcat(csv, "2023-11-15T01:00:00,2023-11-15T01:00:40,fixit,octave,250,-6,1.41,\"8000 Hz +6.0 dB, 9.99 dB left\",0,pink noise\n");
    CHECK(results_parse(csv, &r) && r.n == 3);
    const level_sum_t *oct = results_find(&r, "peakoct"), *dip = results_find(&r, "dip3"), *fix = results_find(&r, FIXIT_KEY);
    CHECK(oct && dip && fix && &r.level[0] == oct && &r.level[2] == fix); /* the modes' order, Spot and fix last */
    /* replayed, the thresholds are the runs' own */
    CHECK(oct && oct->runs == 2 && NEAR(oct->run[0].value, stair_threshold(&a), 1e-9) &&
          NEAR(oct->run[1].value, stair_threshold(&b), 1e-9) && oct->run[0].trials == a.trials &&
          oct->run[0].done == a.done && strlen(oct->run[0].when) == 19);
    CHECK(dip && dip->runs == 1 && dip->run[0].trials == 7 && dip->run[0].done == STAIR_GOING &&
          NEAR(dip->run[0].value, stair_threshold(&c), 1e-9));
    CHECK(fix && fix->runs == 1 && fix->run[0].trials == 2 && NEAR(fix->run[0].value, (1 - 0.65 / 2.61) / 2, 0.01));
    const run_sum_t *best = oct ? results_best(oct) : 0;
    CHECK(best && best->value == fmin(stair_threshold(&a), stair_threshold(&b)));
    char t[32];
    if (oct) results_text(oct, &oct->run[1], t, sizeof t);
    CHECK(t[0] == '+' && strstr(t, " dB"));
    if (dip) results_text(dip, &dip->run[0], t, sizeof t);
    CHECK(!strncmp(t, "\xe2\x88\x92", 3) || !strcmp(t, "none"));
    if (fix) results_text(fix, &fix->run[0], t, sizeof t);
    CHECK(!strcmp(t, "38%"));
    int named = 0;
    for (int i = 0; oct && i < oct->nbands; ++i) named |= !strcmp(oct->band[i].name, CATCH_BAND);
    CHECK(!named); /* no-change trials rank no band */
    CHECK(oct && oct->band[0].n < BAND_ENOUGH && !results_hardest(oct, (const band_sum_t *[RESULTS_BANDS]){ 0 }, RESULTS_BANDS));
    /* a history past file_get's 1 MiB is read whole, a character at a time: the same runs again
     * and again (each copy a run of its own, as the level changes between them) */
    char path[PATH_N], want[64];
    snprintf(path, sizeof path, "%s/" HISTORY_FILE, dir);
    FILE *f = fopen(path, "w");
    int copies = (1 << 20) / (int)strlen(csv) + 2;
    for (int i = 0; f && i < copies; ++i) fputs(csv, f);
    long size = f ? ftell(f) : 0;
    if (f) fclose(f);
    CHECK(size > (1 << 20) && results_read(&r) && (oct = results_find(&r, "peakoct")) && oct->runs == 2 * copies);
    /* the hardest bands: only those with BAND_ENOUGH trials, the lowest share right first */
    const band_sum_t *h[RESULTS_BANDS];
    int nh = oct ? results_hardest(oct, h, RESULTS_BANDS) : 0;
    int sorted = 1;
    for (int i = 0; i < nh; ++i) {
        sorted &= h[i]->n >= BAND_ENOUGH;
        if (i) sorted &= (double)h[i - 1]->right / h[i - 1]->n <= (double)h[i]->right / h[i]->n;
    }
    CHECK(nh == 10 && sorted);
    /* the page */
    put("q2-addon.caps", "screen audio2 volume player pages");
    ask("Q2SPOT/1\n40\ttraining\n");
    snprintf(want, sizeof want, "list\tresults\tResults\t%d runs so far: ", 4 * copies);
    CHECK(strstr(reply, want));
    ask("Q2SPOT/1\n41\tresults\n");
    CHECK(strstr(reply, "list\tlevel\tFind the peak\t10 octave bands \xc2\xb7 last ") && strstr(reply, "\tpeakoct\t") &&
          strstr(reply, "list\tlevel\t" FIXIT_TITLE "\tlast 38%") && strstr(reply, "\tdip3\t"));
    ask("Q2SPOT/1\n42\tlevel\tpeakoct\n");
    CHECK(strstr(reply, "screen\tchart\tProgress\t") && strstr(reply, "info\t\tBest\t") && strstr(reply, "list\thardest\tHardest bands\tHardest: ") &&
          strstr(reply, " Nov "));
    ask("Q2SPOT/1\n43\thardest\tpeakoct\n");
    CHECK(strstr(reply, "info\t\t") && strstr(reply, "%25 right in ")); /* % goes out as %25 */
    CHECK(!strncmp(ask("Q2SPOT/1\n44\tlevel\tnothing\n"), "Q2SPOT/1\n44\terror\t", 18));
    unlink(path);
    ask("Q2SPOT/1\n45\ttraining\n");
    CHECK(strstr(reply, "list\tresults\tResults\tNothing yet\t"));
    ask("Q2SPOT/1\n46\tresults\n");
    CHECK(strstr(reply, "info\t\tNothing yet\t"));
}

/* the break: 20 minutes of listening, counted across runs; a 5-minute pause starts the count again */
static void check_rest(void) {
    char clock[32];
    unsetenv("EARLAB_CLOCK_S");
    char path[PATH_N];
    snprintf(path, sizeof path, "%s/q2-ear-lab.session", dir);
    unlink(path);
    break_begin();
    CHECK(!break_due());
#define AT(s) (snprintf(clock, sizeof clock, "%d", (s)), setenv("EARLAB_CLOCK_S", clock, 1))
    for (int s = 60; s < BREAK_AFTER_S; s += 60) AT(s), break_tick();
    CHECK(!break_due());
    AT(BREAK_AFTER_S), break_tick();
    CHECK(break_due() && !break_due()); /* once, then counted again */
    for (int s = BREAK_AFTER_S + 60; s <= BREAK_AFTER_S + 600; s += 60) AT(s), break_tick(); /* ten minutes on */
    break_end();
    /* a new run soon after keeps counting: ten more minutes of it is due */
    AT(BREAK_AFTER_S + 660), break_begin();
    CHECK(!break_due());
    for (int s = BREAK_AFTER_S + 720; s <= 2 * BREAK_AFTER_S + 30; s += 60) AT(s), break_tick();
    CHECK(break_due());
    /* a pause of BREAK_GAP_S: counting again, in a run or between runs */
    AT(2 * BREAK_AFTER_S + 60), break_tick();
    AT(2 * BREAK_AFTER_S + 60 + BREAK_GAP_S), break_tick();
    AT(3 * BREAK_AFTER_S + 60 + BREAK_GAP_S - 10), break_tick();
    CHECK(!break_due());
    break_end();
    AT(3 * BREAK_AFTER_S + 60 + 2 * BREAK_GAP_S), break_begin();
    AT(4 * BREAK_AFTER_S), break_tick();
    CHECK(!break_due());
    /* 15 minutes, a pause of 6 before leaving, and a new run at once: the pause was silent, so the count
     * starts again there too */
    unlink(path);
    AT(0), break_begin();
    for (int s = 60; s <= 900; s += 60) AT(s), break_tick();
    AT(900 + BREAK_GAP_S + 60), break_end();
    AT(900 + BREAK_GAP_S + 70), break_begin();
    AT(BREAK_AFTER_S + 90), break_tick();
    CHECK(!break_due());
    /* and one of 4 minutes, half before leaving and half after, doesn't */
    unlink(path);
    AT(0), break_begin();
    for (int s = 60; s <= 900; s += 60) AT(s), break_tick();
    AT(900 + 120), break_end();
    AT(900 + 240), break_begin(), break_tick();
    AT(BREAK_AFTER_S + 60), break_tick();
    CHECK(break_due());
#undef AT
    unsetenv("EARLAB_CLOCK_S");
}

static void check_page2(void) {
    put("q2-addon.caps", "screen audio2 volume player pages");
    ask("Q2SPOT/1\n20\ttraining\n");
    CHECK(strstr(reply, "list\tmaterial\tSound source\tWhole card\t") && strstr(reply, "screen\tfixit\t" FIXIT_TITLE "\t") &&
          strstr(reply, "list\tranges\t") && strstr(reply, "list\twords\t") && strstr(reply, "list\tlistening\t"));
    ask("Q2SPOT/1\n22\tranges\n");
    CHECK(strstr(reply, "screen\ttrain\tPeak or dip?\t") && strstr(reply, "\tpeakdip\t\n") &&
          strstr(reply, "list\tpeaks\tFind the peak\t") && strstr(reply, "list\tdips\tFind the dip\t"));
    ask("Q2SPOT/1\n23\tlistening\n");
    CHECK(strstr(reply, "screen\tlisten\tHear a graph\t") && strstr(reply, "\tgraph\t\n") &&
          strstr(reply, "screen\tlisten\tA/B check\t") && strstr(reply, "\t\t\n"));
    ask("Q2SPOT/1\n21\tpeaks\n");
    CHECK(strstr(reply, "screen\ttrain\tLow, mid or high\t\tpeak3\t") && strstr(reply, "\tpeakoct\t") &&
          strstr(reply, "\tpeak3lo\t") && strstr(reply, "\tpeak3mid\t") && strstr(reply, "\tpeak3hi\t") &&
          !strstr(reply, "peakdip") && !strstr(reply, "dip3"));
    ask("Q2SPOT/1\n29\tdips\n");
    CHECK(strstr(reply, "screen\ttrain\t10 octave bands\t\tdipoct\t") && strstr(reply, "\tdip3\t") &&
          strstr(reply, "\tdip3hi\t") && !strstr(reply, "peak"));
    ask("Q2SPOT/1\n30\twords\n");
    CHECK(strstr(reply, "screen\ttrain\t4 basic words\t\twords4\t") && strstr(reply, "\twordsdown\t") &&
          !strstr(reply, "dip"));
    ask("Q2SPOT/1\n22\tmaterial\n");
    CHECK(strstr(reply, "action\tmat\tPink noise\t") && strstr(reply, "list\tfolders\tOne folder\t"));
    ask("Q2SPOT/1\n23\tmat\tnoise\n");
    CHECK(!strncmp(reply, "Q2SPOT/1\n23\tok\tPink noise\t", 26));
    material_t m;
    material_get(&m);
    CHECK(m.kind == MAT_NOISE);
    CHECK(!strncmp(ask("Q2SPOT/1\n24\tmat\tbogus\n"), "Q2SPOT/1\n24\tbad\t", 16));
    /* the folders: the card's, hidden and system ones left out; under one, "Use this folder" first */
    char req[PATH_N + 64];
    ask("Q2SPOT/1\n25\tfolders\n");
    CHECK(strstr(reply, "list\tfolders\tMusic\t") && !strstr(reply, "Use this folder") && !strstr(reply, "LOST.DIR") &&
          !strstr(reply, ".ear-lab") && !strstr(reply, ".q2") && !strstr(reply, "FOUND.000"));
    snprintf(req, sizeof req, "Q2SPOT/1\n25\tfolders\t%s/card/Music\n", dir);
    ask(req);
    CHECK(strstr(reply, "action\tmatdir\tUse this folder\tMusic\t") && strstr(reply, "list\tfolders\tA\t"));
    snprintf(req, sizeof req, "Q2SPOT/1\n26\tmatdir\t%s/card/Music\n", dir);
    ask(req);
    material_get(&m);
    CHECK(!strncmp(reply, "Q2SPOT/1\n26\tok\tFolder: ", 23) && m.kind == MAT_FOLDER && strstr(m.dir, "card/Music"));
    CHECK(!strncmp(ask("Q2SPOT/1\n27\tmatdir\t/etc\n"), "Q2SPOT/1\n27\terror\t", 18));
    CHECK(!strncmp(ask("Q2SPOT/1\n28\tfolders\t/etc\n"), "Q2SPOT/1\n28\terror\t", 18));
}

/* The sound sources with the app in folder on the card: before Q2 Pod 2.0.6, and where that moves it */
static void check_app_folder(const char *folder) {
    char cmd[2 * PATH_N], app[PATH_N], req[2 * PATH_N], path[PATH_N], title[256];
    material_t m;
    snprintf(app, sizeof app, "%s/%s", card_dir, folder);
    snprintf(cmd, sizeof cmd, "mkdir -p '%s'", app);
    CHECK(!system(cmd));
    paths_init(app);
    ask("Q2SPOT/1\n60\tfolders\n");
    CHECK(strstr(reply, "list\tfolders\tMusic\t"));
    snprintf(req, sizeof req, "Q2SPOT/1\n61\tmatdir\t%s/Music\n", card_dir);
    CHECK(strstr(ask(req), "\n61\tok\tFolder: Music\t"));
    /* a long name in the message: cut between characters */
    snprintf(req, sizeof req, "%s/%s", card_dir, "A\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9");
    CHECK(!mkdir(req, 0755));
    char longer[2 * PATH_N];
    snprintf(longer, sizeof longer, "Q2SPOT/1\n62\tmatdir\t%.500s\n", req);
    const char *cutoff = strstr(ask(longer), "\n62\tok\tFolder: A");
    CHECK(cutoff && strcspn(cutoff + 7, "\t") == 59 && !strncmp(cutoff + 7 + 57, "\xc3\xa9\t", 3));
    CHECK(!rmdir(req));
    snprintf(req, sizeof req, "Q2SPOT/1\n61\tmatdir\t%s/Music\n", card_dir);
    CHECK(strstr(ask(req), "\n61\tok\tFolder: Music\t"));
    material_get(&m);
    CHECK(m.kind == MAT_FOLDER);
    snprintf(req, sizeof req, "status=paused\npath=%s/top.flac\ntitle=Top\n", card_dir);
    put("q2-player", req);
    CHECK(playing_song(path, sizeof path, title, sizeof title, 0) && !strcmp(title, "Top"));
    put("q2-player", "status=paused\npath=/etc/top.flac\ntitle=Top\n"); /* not the card's */
    CHECK(!playing_song(path, sizeof path, title, sizeof title, 0));
    snprintf(path, sizeof path, "%s/q2-player", dir), unlink(path);
    paths_init(dir);
}

/* ---- The theme ----------------------------------------------------------------------------------- */

/* Each theme's pop-up colours as Q2 Pod hands them, in dark and in Light Mode, every pair Ear
 * Lab draws readable (Attune's check). */
static unsigned lflip(unsigned c) { /* a neutral grey flipped onto the light paper; colours kept */
    unsigned r = c >> 16 & 255, g = c >> 8 & 255, b = c & 255;
    if (r != g || g != b) return c;
    unsigned v = 0xf4 + (int)r * (0x17 - 0xf4) / 255;
    return v * 0x010101u;
}

static void check_theme_case(const char *what, const char *env) {
    theme_t was = theme;
    setenv("Q2_POPUP", env, 1);
    theme_init();
    int ok = theme_contrast(TEXT, BG) >= 7 && theme_contrast(DIM, BG) >= 7 &&
             theme_contrast(ACCENT, BG) >= 3 && theme_contrast(CARD_ACCENT, CARD) >= 3 &&
             theme_contrast(TEXT, CARD) >= 7 && theme_contrast(TEXT, CARD_SEL) >= 7 && theme_contrast(TEXT, theme.track) >= 4.5 &&
             theme_contrast(DIM, CARD) >= 7 && CARD != BG && CARD_SEL != CARD &&
             theme_contrast(ON_ACCENT, ACCENT) >= 4.5;
    if (!ok) fprintf(stderr, "theme %s (%s) unreadable\n", what, env);
    CHECK_QUIET(ok);
    theme = was;
}

static void check_theme(void) {
    char env[160];
    static const unsigned ACC[] = { 0x2f80ed, 0xd7193f, 0x30d158, 0xff9f0a, 0xffd60a, 0xff8fb1, 0x8e8e93 };
    for (int light = 0; light < 2; ++light) {
        unsigned (*f)(unsigned) = light ? lflip : 0;
#define D(c) (f ? f(c) : (c))
        snprintf(env, sizeof env, "minimal %06x %06x %06x %06x %06x %06x", D(0), D(0x4a4a4a), D(0xffffff), D(0x8c8c8c),
                 D(0xffffff), D(0xffffff));
        check_theme_case("minimal", env);
        for (size_t i = 0; i < sizeof ACC / sizeof *ACC; ++i)
            for (int st = 0; st < 2; ++st) {
                snprintf(env, sizeof env, "modern %06x %06x %06x %06x %06x %06x", D(0x1c1c1c), D(0x3a3a3a), D(0xffffff),
                         D(0xaaaaaa), ACC[i], st ? 0x000000 : light ? 0xf4f4f4 : 0xffffff);
                check_theme_case("modern", env);
            }
        snprintf(env, sizeof env, "classic %06x %06x %06x %06x %06x %06x 6d8db2 8bacd0", light ? 0xf4f4f4 : 0,
                 light ? 0xb4b9c0 : 0x333333, light ? 0x171717 : 0xffffff, light ? 0x171717 : 0xffffff, 0x3a6fc4, 0xffffff);
        check_theme_case("classic", env);
#undef D
    }
    theme_t was = theme; /* the theme's own text kept on an accent it almost reads on, not black */
    theme_set(0xf4f4f4, 0x171717, 0xc45400, 0xf4f4f4);
    CHECK(ON_ACCENT == 0xf4f4f4 && theme_contrast(ACCENT, 0xc45400) < 1.2);
    theme = was;
    unsetenv("Q2_POPUP"), check_theme_case("none", "");
    check_theme_case("faint", "modern 202020 303030 383838 343434 2670d2 ffffff");
    check_theme_case("lost pick", "modern f4f4f4 dddddd 171717 555555 f0f0f0 171717");
    unsetenv("Q2_POPUP");
}

/* How it works: every topic has its pages, every mode its help, and each is shown once */
static void check_help(void) {
    int pages = 1;
    for (int i = 0; i < HELP_COUNT; ++i) {
        pages &= HELP[i].n >= 1 && HELP[i].n <= HELP_PAGES && *HELP[i].title && *HELP[i].sub;
        for (int k = 0; k < HELP[i].n; ++k) /* six lines of about 40 characters on the screen */
            pages &= *HELP[i].page[k].head && strlen(HELP[i].page[k].body) <= 220;
    }
    CHECK(pages && help_find(HELP_INTRO) && help_find(HELP_INTRO)->n == 4);
    int every = 1;
    for (int i = 0; i < MODE_COUNT; ++i) every &= !!help_find(help_key(&MODES[i]));
    CHECK(every && help_find("fixit") && help_find("graph") && help_find("listen") && !help_find("bogus"));
    CHECK(!strcmp(help_key(mode_find("dip3")), "dip") && !strcmp(help_key(mode_find("peakoct")), "peak"));
    char path[PATH_N];
    snprintf(path, sizeof path, "%s/" HELP_FILE, app_dir);
    unlink(path);
    CHECK(!help_seen(HELP_INTRO) && !help_seen("dip"));
    CHECK(help_mark(HELP_INTRO) && help_mark("dip") && help_mark("dip"));
    CHECK(help_seen(HELP_INTRO) && help_seen("dip") && !help_seen("peak") && !help_seen("di"));
    char *f = file_get(path, 0);
    CHECK(f && !strcmp(f, "intro\ndip\n")); /* each once */
    free(f);
    put("q2-addon.caps", "screen audio2 volume player pages");
    ask("Q2SPOT/1\n50\ttraining\n");
    CHECK(strstr(reply, "list\thowto\tHow it works\t"));
    ask("Q2SPOT/1\n51\thowto\n");
    CHECK(strstr(reply, "screen\thelp\tGetting started\t") && strstr(reply, "\tintro\t") && strstr(reply, "\tfixit\t") &&
          strstr(reply, "\tlisten\t") && !strstr(reply, "\tcalibrate\t") && !strstr(reply, "\ttuning\t"));
    ask("Q2SPOT/1\n53\thowto\ttuning\n");
    CHECK(strstr(reply, "\tcalibrate\t") && strstr(reply, "\ttuning\t") && !strstr(reply, "\tintro\t"));
    ask("Q2SPOT/1\n52\tabout\n");
    CHECK(strstr(reply, "info\t\tListening level\t"));
}

/* ---- Tuning (q2-attune v1.2.1's checks): Pod's EQ, the profiles, the page, power cuts --------
 * Pod's side is played by writing its files. On a card of their own, tcard. */

static void reset_eq(void) {
    free(serve_eq.text);
    memset(&serve_eq, 0, sizeof serve_eq);
}

/* The app's folder on card, made, and both in use. */
static void use_app(char *app, size_t n, const char *card, const char *folder) {
    char cmd[2 * PATH_N];
    snprintf(app, n, "%s/%s", card, folder);
    snprintf(cmd, sizeof cmd, "mkdir -p '%s'", app);
    CHECK(!system(cmd));
    snprintf(card_dir, sizeof card_dir, "%s", card);
    paths_init(app);
}

static void check_tune_page(void) {
    char path[PATH_N + 32], *req;
    reset_eq();
    char app[PATH_N], card_was[256];
    snprintf(card_was, sizeof card_was, "%s", card_dir);
    snprintf(path, sizeof path, "%s/tcard", dir);
    use_app(app, sizeof app, path, ".ear-lab");
    /* without the EQ word: the page as ever, the list says so, and Pod isn't asked */
    put("q2-addon.caps", "screen audio2 volume\n");
    CHECK(strstr(ask("Q2SPOT/1\n1\tmenu\n"), "list\ttune\tTuning\t"));
    CHECK(strstr(ask("Q2SPOT/1\n1\ttune\n"), "info\t\tNeeds a newer Q2 Pod\t") && !strstr(reply, "calibrate"));
    CHECK(strstr(ask("Q2SPOT/1\n1\tapply\n"), "\tbad\t") && serve_eq.state == EQ_IDLE);
    /* the page itself neither asks Pod for its EQ nor makes a profile */
    put("q2-addon.caps", "playlist eq screen audio2 volume dim\n");
    ask("Q2SPOT/1\n1\tmenu\n");
    snprintf(path, sizeof path, "%s/profiles", app);
    CHECK(serve_eq.state == EQ_IDLE && !strstr(reply, "refresh") && access(path, F_OK));

    put("q2-addon.caps", "playlist eq screen audio2 volume dim\n");
    ask("Q2SPOT/1\n2\ttune\n");
    CHECK(!strncmp(reply, "Q2SPOT/1\n2\tok\trefresh\t\n", 23));
    CHECK(strstr(reply, "Apply\tPod's EQ: Reading\xe2\x80\xa6"));
    CHECK(serve_eq.state == EQ_WAITING);
    snprintf(path, sizeof path, "%s/q2-ear-lab.eq", dir);
    CHECK((req = file_get(path, 0)) && !strncmp(req, serve_eq.seq, strlen(serve_eq.seq)) &&
          !strcmp(req + strlen(serve_eq.seq), "\nget"));
    free(req);

    /* asked again while waiting: no second request, still refresh */
    char seq[24];
    strcpy(seq, serve_eq.seq);
    ask("Q2SPOT/1\n3\ttune\n");
    CHECK(!strcmp(seq, serve_eq.seq) && strstr(reply, "\trefresh\t"));

    /* Q2 Pod's answer, for an older seq first (left from before), then for ours */
    put("q2-ear-lab.eq.done", "0old ok\nmode off\n");
    ask("Q2SPOT/1\n4\ttune\n");
    CHECK(serve_eq.state == EQ_WAITING);
    char done[256];
    snprintf(done, sizeof done,
             "%s ok\nmode peq\nFilter 1: ON PK Fc 100 Hz Gain 2 dB Q 1\n"
             "Filter 2: OFF PK Fc 200 Hz Gain 0 dB Q 1\nFilter 3: ON HSC Fc 8000 Hz Gain -3 dB Q 0.7\n",
             seq);
    put("q2-ear-lab.eq.done", done);
    char logp[PATH_N + 16], want[64], *lg;
    snprintf(logp, sizeof logp, "%s/ear-lab.log", app), unlink(logp);
    ask("Q2SPOT/1\n5\ttune\n");
    CHECK(strstr(reply, "Apply\tPod's EQ: Advanced (PEQ) on, 2 bands\t") && !strstr(reply, "refresh"));
    /* a page's "get": its answer one line in the log, without the PEQ */
    snprintf(want, sizeof want, "eq: %s get ok, mode peq, 2 bands on", seq);
    CHECK((lg = file_get(logp, 0)) && strstr(lg, want) && !strstr(lg, "Fc 8000"));
    free(lg);
    CHECK(strstr(reply, "screen\tcalibrate\tCalibrate\tNot done yet. Takes about 5 minutes") && strstr(reply, "action\tsave\tSave to EQ folder\t"));
    reset_eq();
    snprintf(card_dir, sizeof card_dir, "%s", card_was), paths_init(dir);
}

static void check_answers(void) {
    eq_t q = { .state = EQ_WAITING, .seq = "abc" };
    CHECK(!eq_answer(&q, "abcd ok\nmode off\n") && q.state == EQ_WAITING);
    CHECK(eq_answer(&q, "abc error line 3: bad gain\n") && q.state == EQ_ERROR &&
          !strcmp(q.why, "line 3: bad gain"));
    CHECK(eq_answer(&q, "abc ok\r\nmode 3eq\r\nFilter 1: ON PK Fc 1 Hz Gain 1 dB Q 1\r\n") &&
          q.state == EQ_OK && !strcmp(q.mode, "3eq") && peq_bands_on(q.text) == 1);
    CHECK(eq_answer(&q, "abc ok\n") && q.state == EQ_ERROR);
    CHECK(eq_answer(&q, "abc ok\nmode off") && q.state == EQ_OK && !strcmp(q.mode, "off") &&
          !*q.text);
    free(q.text);

    /* one at a time, and a wait that runs out */
    eq_t w = { 0 };
    CHECK(eq_send(&w, "get") && w.state == EQ_WAITING && !eq_send(&w, "on"));
    w.sent -= EQ_WAIT_MS + 1;
    CHECK(eq_poll(&w) == EQ_TIMEOUT && eq_send(&w, "off"));

    CHECK(peq_bands_on("Preamp: -3 dB\nFilter 1: ON PK Fc 1 Hz Gain 1 dB Q 1\n"
                       "Filter 2: OFF PK Fc 1 Hz Gain 1 dB Q 1\n  Filter 3: ON LSC Fc 1 Hz Gain 1 dB Q 1") == 2);
    CHECK(!peq_auto_preamp("Preamp: -3 dB\n") && peq_auto_preamp("Filter 1: ON PK\n") &&
          peq_auto_preamp(""));
}

static int all_zero(const double values[SLIDERS]) {
    for (int i = 0; i < SLIDERS; ++i)
        if (values[i]) return 0;
    return 1;
}

static void check_store(void) {
    char app[PATH_N], path[PATH_N + 32], *s;
    double v[SLIDERS] = { 15, 0, -2, 0, 0, 0, -40, 4 }, w[SLIDERS];
    snprintf(path, sizeof path, "%s/tcard", dir);
    use_app(app, sizeof app, path, ".ear-lab");
    tuning_load(w);
    CHECK(all_zero(w));
    CHECK(tuning_save(v));
    tuning_load(w);
    CHECK(!memcmp(v, w, sizeof v) && !all_zero(w));
    snprintf(path, sizeof path, "%s/profiles/Default/sliders.txt", app); /* the Default profile's */
    CHECK(file_put(path, "air=99\ntexture=-1.6\nnew=1\ntemp=\n=4\n", 36, 0));
    tuning_load(w);
    CHECK(w[SLIDERS - 1] == 40 && w[2] == -2 && w[0] == 0 && !tuning_new());
    CHECK(profile_export(0, v));
    snprintf(path, sizeof path, "%s/tcard/EQ/Ear Lab - Default.txt", dir);
    CHECK((s = file_get(path, 0)) && pod_accepts(s) && strstr(s, "PK Fc 5800 Hz Gain -4 dB Q 0.9991"));
    free(s);
    paths_init(dir);
}

/* The page's Tuning row and its actions, with Q2 Pod's EQ answer played by a child. */
static void check_page_tuning(void) {
    char app[PATH_N], want_applied[PATH_N + 16];
    snprintf(app, sizeof app, "%s/tcard/.ear-lab", dir);
    paths_init(app);
    reset_eq();
    put("q2-addon.caps", "eq screen audio2 volume player\n");
    double v[SLIDERS] = { 0 };
    tuning_save(v);
    ask("Q2SPOT/1\n1\ttune\n");
    CHECK(strstr(reply, "screen\ttuning\tTuning sliders\tFlat\t"));
    CHECK(strstr(reply, "action\tapply\tApply\t") && strstr(reply, "action\tsave\tSave to EQ folder\t"));
    /* sliders the card won't give (here a folder in their place) aren't shown, sent or saved as 0 */
    char kept[PATH_N + 64], gone[PATH_N + 64];
    snprintf(kept, sizeof kept, "%s/profiles/Default/sliders.txt", app), snprintf(gone, sizeof gone, "%s/away", app);
    CHECK(!rename(kept, gone) && !mkdir(kept, 0755));
    CHECK(strstr(ask("Q2SPOT/1\n1\ttune\n"), "Tuning sliders\tCouldn't read your sliders or calibration\t"));
    CHECK(strstr(ask("Q2SPOT/1\n1\tapply\n"), "\terror\tCouldn't read your sliders or calibration\t"));
    CHECK(strstr(ask("Q2SPOT/1\n1\tsave\n"), "\terror\tCouldn't read your sliders or calibration\t"));
    CHECK(!rmdir(kept) && !rename(gone, kept));
    /* the old EQ's row: there once another EQ is known to be on Pod, and gone when it is that one */
    char mine[PATH_N + 64];
    snprintf(mine, sizeof mine, "%s/EQ", card_dir), mkdir(mine, 0755);
    snprintf(mine, sizeof mine, "%s/EQ/before_ear_lab 7.txt", card_dir);
    CHECK(strstr(ask("Q2SPOT/1\n1\tputback\n"), "\terror\tThere's no old EQ to put back\t"));
    CHECK(file_put(mine, "Preamp: -2 dB\n", 14, 0));
    peq_before_note("before_ear_lab 7.txt", "peq");
    CHECK(!strstr(ask("Q2SPOT/1\n1\ttune\n"), "putback")); /* not answered yet */
    free(serve_eq.text), serve_eq.text = strdup("Filter 1: ON PK Fc 100 Hz Gain 1 dB Q 1\n");
    peq_applied(serve_eq.text);
    serve_eq.state = EQ_OK, serve_eq.sent = mono_ms();
    CHECK(strstr(ask("Q2SPOT/1\n1\ttune\n"), "action\tputback\tPut the old EQ back\tEQ/before_ear_lab 7.txt, with its own preamp\t"));
    /* not over an EQ of the user's own, as another output can have */
    free(serve_eq.text), serve_eq.text = strdup("Filter 1: ON PK Fc 222 Hz Gain 1 dB Q 1\n");
    CHECK(!strstr(ask("Q2SPOT/1\n1\ttune\n"), "putback"));
    unlink(mine), reset_eq();
    CHECK(strstr(ask("Q2SPOT/1\n1\tputback\n"), "\terror\tThat EQ isn't in the EQ folder any more\t"));
    snprintf(mine, sizeof mine, "%s/before.txt", app), unlink(mine);
    v[1] = 2, v[4] = -1, tuning_save(v);
    ask("Q2SPOT/1\n2\ttune\n");
    CHECK(strstr(reply, "screen\ttuning\tTuning sliders\t2 sliders set\t"));

    /* Q2 Pod: each new request answered; it keeps its PEQ, the user's at first, which a preset
     * replaces and a get gives back */
    static const char USER_PEQ[] = "Filter 1: ON PK Fc 500 Hz Gain -3 dB Q 1\n";
    char eqp[PATH_N + 32], bak[PATH_N + 32], *b;
    snprintf(eqp, sizeof eqp, "%s/q2-ear-lab.eq", dir);
    snprintf(bak, sizeof bak, "%s/tcard/EQ/before_ear_lab.txt", dir), unlink(bak);
    snprintf(want_applied, sizeof want_applied, "%s/applied.txt", app), unlink(want_applied);
    unlink(eqp);
    pid_t pid = fork();
    if (!pid) {
        char done[PATH_N], seen[64] = "", peq[4096];
        snprintf(done, sizeof done, "%s/q2-ear-lab.eq.done", dir);
        snprintf(peq, sizeof peq, "%s", USER_PEQ);
        for (long long end = mono_ms() + 8000; mono_ms() < end; usleep(20000)) {
            char *s = file_get(eqp, 0), ans[8192];
            if (s && strncmp(s, seen, strlen(s) < 63 ? strlen(s) : 63)) {
                size_t sl = strcspn(s, "\n");
                snprintf(seen, sizeof seen, "%.*s", (int)sl, s);
                if (strcmp(s + sl, "\nget")) snprintf(peq, sizeof peq, "%s", s + sl + 1);
                snprintf(ans, sizeof ans, "%s ok\nmode peq\n%s", seen, peq);
                file_put(done, ans, strlen(ans), 0);
            }
            free(s);
        }
        _exit(0);
    }
    char logp[PATH_N + 16], *lg;
    snprintf(logp, sizeof logp, "%s/ear-lab.log", app_dir), unlink(logp);
    ask("Q2SPOT/1\n3\tapply\n");
    /* the first Apply keeps the user's PEQ, and says where */
    CHECK(strstr(reply, "Q2SPOT/1\n3\tok\tApplied. Your old EQ is saved in EQ/before_ear_lab.txt\t\n") == reply);
    CHECK((b = file_get(bak, 0)) && !strcmp(b, USER_PEQ));
    free(b);
    /* an Apply's answer: the whole PEQ in the log */
    CHECK((lg = file_get(logp, 0)) && strstr(lg, " set ok, mode peq, 2 bands on") && strstr(lg, "LSC Fc 70 Hz"));
    free(lg);
    CHECK(serve_eq.state == EQ_OK && peq_bands_on(serve_eq.text) == 2 &&
          strstr(serve_eq.text, "LSC Fc 70 Hz Gain 0.5 dB"));
    /* again: Pod's PEQ is Ear Lab's own now, so the user's stays kept */
    v[1] = 3, tuning_save(v);
    ask("Q2SPOT/1\n6\tapply\n");
    CHECK(strstr(reply, "Q2SPOT/1\n6\tok\tApplied Default to Pod's EQ\t\n") == reply);
    CHECK((b = file_get(bak, 0)) && !strcmp(b, USER_PEQ) && strstr(serve_eq.text, "Gain 0.75 dB"));
    free(b);
    /* a PEQ changed since on Pod's EQ page: kept too, beside the first, never over it */
    char bak2[PATH_N + 32], eq_dir[PATH_N + 32], away[PATH_N + 32];
    snprintf(bak2, sizeof bak2, "%s/tcard/EQ/before_ear_lab 2.txt", dir), unlink(bak2);
    snprintf(eq_dir, sizeof eq_dir, "%s/tcard/EQ", dir), snprintf(away, sizeof away, "%s/tcard/EQ away", dir);
    CHECK(file_put(want_applied, "Filter 1: ON PK Fc 9 Hz Gain 1 dB Q 1\n", 38, 0));
    ask("Q2SPOT/1\n7\tapply\n");
    CHECK(strstr(reply, "Q2SPOT/1\n7\tok\tApplied. Your old EQ is saved in EQ/before_ear_lab 2.txt\t\n") == reply);
    CHECK((b = file_get(bak2, 0)) && strstr(b, "Gain 0.75 dB"));
    free(b);
    CHECK((b = file_get(bak, 0)) && !strcmp(b, USER_PEQ));
    free(b);
    /* one that can't be kept: Pod's EQ left alone */
    CHECK(file_put(want_applied, "x", 1, 0));
    CHECK(!rename(eq_dir, away) && file_put(eq_dir, "", 0, 0)); /* a file where the EQ folder goes */
    v[1] = 4, tuning_save(v);
    ask("Q2SPOT/1\n8\tapply\n");
    CHECK(strstr(reply, "\tok\tPod's EQ: unchanged, as a copy of it couldn't be saved\t"));
    CHECK(serve_eq.state == EQ_ERROR);
    CHECK(eq_send(&serve_eq, "get"));
    for (int i = 0; i < 100 && eq_poll(&serve_eq) == EQ_WAITING; ++i) usleep(50000);
    CHECK(serve_eq.state == EQ_OK && strstr(serve_eq.text, "Gain 0.75 dB")); /* still the one before */
    CHECK(!unlink(eq_dir) && !rename(away, eq_dir));
    kill(pid, SIGTERM), waitpid(pid, 0, 0);

    ask("Q2SPOT/1\n4\tsave\n");
    CHECK(!strncmp(reply, "Q2SPOT/1\n4\tok\tSaved Ear Lab - Default.txt\t\n", 43));
    put("q2-addon.caps", "eq screen\n");
    ask("Q2SPOT/1\n5\tapply\n");
    CHECK(strstr(reply, "\tbad\t")); /* not on firmware the page says is too old */
    reset_eq();
    paths_init(dir);
}


static const char *default_calib(const char *app) {
    static char p[PATH_N + 40];
    snprintf(p, sizeof p, "%s/profiles/Default/calib.txt", app);
    return p;
}

/* Ear Lab's files as a computer's editor saves them: a byte order mark and \r\n */
static void check_edited(void) {
    char app[PATH_N], path[PATH_N + 64];
    calib_t cal = { .have = 1, .strength = 60, .match = { 0, -2, 1 } }, read;
    snprintf(app, sizeof app, "%s/tcard/.ear-lab", dir), paths_init(app);
    CHECK(calib_save(&cal, 1));
    double edited[SLIDERS];
    char text[2100], *was = file_get(default_calib(app), 0);
    size_t len = (size_t)snprintf(text, sizeof text, "\xef\xbb\xbf");
    for (const char *at = was; at && *at && len < 2000; ++at) {
        if (*at == '\n') text[len++] = '\r';
        text[len++] = *at;
    }
    snprintf(path, sizeof path, "%s/profiles/Default/sliders.txt", app);
    CHECK(was && file_put(default_calib(app), text, len, 0) && calib_load(&read) && !strcmp(read.date, cal.date) && !memcmp(read.match, cal.match, sizeof cal.match));
    CHECK(file_put(path, "\xef\xbb\xbftemp=7\r\nair=-3\r\n", 19, 0) && (tuning_load(edited), edited[0] == 7 && edited[SLIDERS - 1] == -3));
    snprintf(path, sizeof path, "%s/profile.txt", app);
    CHECK(file_put(path, "Default\r\n", 9, 0) && profile_active(&(prof_t){ "" }));
    CHECK(was && file_put(default_calib(app), was, strlen(was), 0));
    free(was);
    snprintf(path, sizeof path, "%s/profiles/Default/sliders.txt", app), unlink(path);
    CHECK(calib_reset() == 1);
    paths_init(dir);
}

static void check_calib_store(void) {
    char app[PATH_N], path[PATH_N + 32];
    snprintf(app, sizeof app, "%s/tcard/.ear-lab", dir);
    paths_init(app);
    snprintf(path, sizeof path, "%s/profiles/Default/calib.txt", app), unlink(path);
    snprintf(path, sizeof path, "%s/profiles/Default/calib.txt.1", app), unlink(path);
    calib_t c = { 0 }, d, e;
    CHECK(!calib_load(&d) && !d.have);
    static const double M[CAL_BANDS] = { 0, -2, -6, -3, 0, 1, 4, 2, -1.5 };
    memcpy(c.match, M, sizeof M), c.have = 1, c.strength = 60;
    CHECK(calib_save(&c, 1) && strlen(c.date) == 16);
    CHECK(calib_load(&d) && d.have && d.strength == 60 && !memcmp(d.match, M, sizeof M) && d.nf > 0);
    CHECK(!calib_load_prev(&e));
    /* one saved when the test went to 16 kHz still loads, the rest as it was and 16 kHz ignored */
    static const char TO16[] = "date=2026-12-11 21:40\nstrength=60\nmatch2000=0\nmatch2520=-2\nmatch3175=-6\n"
                               "match4000=-3\nmatch5040=0\nmatch6350=1\nmatch8000=4\nmatch10079=2\n"
                               "match12699=-1.5\nmatch16000=11\nunheard=16000\n";
    char *kept = file_get(default_calib(app), 0);
    calib_t o;
    CHECK(kept && file_put(default_calib(app), TO16, sizeof TO16 - 1, 0) && calib_load(&o) && !o.unheard && o.strength == 60);
    CHECK(!memcmp(o.match, M, sizeof M) && !memcmp(o.corr, d.corr, sizeof d.corr) && o.nf == d.nf);
    CHECK(file_put(default_calib(app), kept, strlen(kept), 0));
    free(kept);
    /* a test left halfway goes on where it was, for this profile alone */
    session_t half, on;
    heard_at_t at = { -1, "" };
    session_init(&half, 7), session_forget();
    CHECK(!session_kept(&on, &at));
    session_answer(&half, ANS_LOUDER), session_answer(&half, ANS_QUIETER);
    CHECK(session_keep(&half, &(heard_at_t){ 42, "hw:1" }) && at.volume == -1 && session_kept(&on, &at) && !memcmp(&on, &half, sizeof on));
    CHECK(at.volume == 42 && !strcmp(at.output, "hw:1"));
    char made[PROFILE_NAME + 1];
    CHECK(profile_new("Other", made, sizeof made) == 1 && profile_use("Other") && !session_kept(&on, &at) && profile_use("Default") && session_kept(&on, &at));
    CHECK(profile_delete("Other") == 1);
    session_forget();
    CHECK(!session_kept(&on, &at));
    /* a second session: the first moves to .1; a strength change keeps it there */
    c.match[2] = -4;
    CHECK(calib_save(&c, 1) && calib_load_prev(&e) && e.match[2] == -6);
    c.strength = 30;
    CHECK(calib_save(&c, 0) && calib_load(&d) && d.strength == 30 && calib_load_prev(&e) && e.match[2] == -6);
    CHECK(NEAR(calib_diff(&d, &e), fabs(d.corr[1] - e.corr[1]) > fabs(d.corr[2] - e.corr[2]) ? fabs(d.corr[1] - e.corr[1]) : calib_diff(&d, &e), 1e-9));
    /* a fresh one the card won't take: the one in use stays, not moved to .1 (calib.txt.next a
     * folder with something in it, so the write's rename fails as on a full card) */
    char next[PATH_N + 64];
    snprintf(next, sizeof next, "%s/profiles/Default/calib.txt.next", app), mkdir(next, 0755);
    char inside[PATH_N + 72];
    snprintf(inside, sizeof inside, "%s/x", next), file_put(inside, "x", 1, 0);
    calib_t f = c;
    f.match[2] = 5;
    CHECK(!calib_save(&f, 1) && calib_load(&d) && d.strength == 30 && d.match[2] == -4 && calib_load_prev(&e) && e.match[2] == -6);
    unlink(inside), rmdir(next);
    CHECK(!strcmp(write_error(), "Couldn't write to the card")); /* this disk isn't full */
    /* tried without leaving anything */
    CHECK(calib_writable() && calib_load(&d));
    snprintf(path, sizeof path, "%.400s/profiles/Default/calib.txt.next.new", app);
    CHECK(access(path, F_OK) && !mkdir(path, 0755) && !calib_writable() && !rmdir(path));
    /* discard: the one before back */
    CHECK(calib_discard(&c) && calib_load(&d) && d.match[2] == -6 && !calib_load_prev(&e));
    /* not whole, or strength out of range */
    snprintf(path, sizeof path, "%s/profiles/Default/calib.txt", app);
    CHECK(file_put(path, "strength=55\nmatch2000=1\n", 24, 0) && !calib_load(&d));
    CHECK(calib_discard(&c) && !calib_load(&d)); /* none before it: none at all */
    /* a new one the card won't take, with one in use and one before it on the card: Discard touches
     * no file; once writing works, a save keeps the one in use as calib.txt.1, and Discard brings it back */
    char cur[PATH_N + 32], prev[PATH_N + 40], blocker[PATH_N + 48], inner[PATH_N + 56];
    snprintf(cur, sizeof cur, "%s/profiles/Default/calib.txt", app);
    snprintf(prev, sizeof prev, "%s/profiles/Default/calib.txt.1", app);
    calib_t first = { 0 }, second = { 0 }, nw = { 0 };
    memcpy(first.match, M, sizeof M), first.have = 1, first.strength = 50;
    memcpy(second.match, M, sizeof M), second.match[2] = -4, second.have = 1, second.strength = 50;
    CHECK(calib_save(&first, 1) && calib_save(&second, 1));
    snprintf(blocker, sizeof blocker, "%s.next", cur), mkdir(blocker, 0755);
    snprintf(inner, sizeof inner, "%s/x", blocker), file_put(inner, "x", 1, 0);
    size_t n1, n2, m1, m2;
    char *in0 = file_get(cur, &n1), *before0 = file_get(prev, &n2);
    memcpy(nw.match, M, sizeof M), nw.match[2] = 5, nw.have = 1, nw.strength = 50;
    CHECK(!calib_save(&nw, 1) && !nw.saved && calib_discard(&nw));
    char *in1 = file_get(cur, &m1), *before1 = file_get(prev, &m2);
    CHECK(in0 && before0 && in1 && before1 && m1 == n1 && m2 == n2 &&
          !memcmp(in1, in0, n1) && !memcmp(before1, before0, n2));
    free(in0), free(before0), free(in1), free(before1);
    /* writing works again: the new one at another strength is saved, the one in use moves to .1 */
    unlink(inner), rmdir(blocker);
    nw.strength = 30;
    CHECK(calib_save(&nw, 0) && nw.saved && calib_load(&d) && d.strength == 30 && d.match[2] == 5);
    CHECK(calib_load_prev(&e) && e.match[2] == -4);
    /* Discard: the one in use back, and calib.txt.1 gone */
    CHECK(calib_discard(&nw) && calib_load(&d) && d.strength == 50 && d.match[2] == -4 && !calib_load_prev(&e));
    /* reset, then a new one discarded: none in use, not the one that was reset */
    memset(&nw, 0, sizeof nw), memcpy(nw.match, M, sizeof M), nw.match[2] = 5, nw.have = 1, nw.strength = 50;
    CHECK(calib_reset() && !calib_load(&d));
    CHECK(calib_save(&nw, 1) && calib_load(&d) && d.match[2] == 5);
    CHECK(calib_discard(&nw) && !calib_load(&d));
    unlink(cur), unlink(prev);
    /* the page: the Calibrate row says the date and strength; Apply sends both */
    memcpy(c.match, M, sizeof M), c.strength = 50;
    calib_save(&c, 1);
    reset_eq();
    put("q2-addon.caps", "eq screen audio2 volume player\n");
    ask("Q2SPOT/1\n1\ttune\n");
    char want[96];
    snprintf(want, sizeof want, "screen\tcalibrate\tCalibrate\t%.10s, strength 50%%25\t", c.date); /* %25: %, escaped */
    CHECK(strstr(reply, want) && !strstr(reply, "uncal"));
    CHECK(ROWS_ARE("profiles Profile", "calibrate Calibrate", "tuning Tuning sliders", "apply Apply", "save Save to EQ folder",
                   "song Sound source", "howto How it works"));
    double v[SLIDERS] = { 0 };
    char text[4096];
    calib_fit(&c);
    CHECK(profile_text(&c, v, text, sizeof text) && pod_accepts(text) && strstr(text, "ON PK Fc"));
    /* Reset: the row only with a calibration; after it none, the one reset kept as the one before */
    ask("Q2SPOT/1\n1\tprofiles\n");
    CHECK(strstr(reply, "action\tuncal\tReset calibration\tStop using this calibration\t"));
    /* it asks first, for the profile in use: not for one picked since, nor on a Delete's first press */
    const char *const RESET_ASKS = "\tok\tPress again to reset this calibration\t";
    calib_t still;
    char other_name[PROFILE_NAME];
    CHECK(profile_new("Other", other_name, sizeof other_name) == 1 && profile_use("Other") == 1 && calib_save(&c, 1) &&
          profile_use("Default") == 1);
    CHECK(strstr(ask("Q2SPOT/1\n2\tuncal\n"), RESET_ASKS) && calib_load(&still));
    CHECK(profile_use("Other") == 1 && strstr(ask("Q2SPOT/1\n2\tuncal\n"), RESET_ASKS) && calib_load(&still));
    CHECK(strstr(ask("Q2SPOT/1\n2\tpdel\tDefault\n"), "\tPress again to delete Default\t"));
    CHECK(profile_use("Default") == 1 && strstr(ask("Q2SPOT/1\n2\tuncal\n"), RESET_ASKS) && calib_load(&still));
    CHECK(strstr(ask("Q2SPOT/1\n2\tuncal\n"), "\n2\tok\tCalibration reset. Apply to update Pod's EQ\t"));
    CHECK(profile_use("Other") == 1 && calib_load(&still) && profile_use("Default") == 1 && profile_delete("Other") > 0);
    calib_t gone;
    CHECK(!calib_load(&gone) && calib_load_prev(&gone) && !memcmp(gone.match, M, sizeof M));
    ask("Q2SPOT/1\n3\ttune\n");
    CHECK(strstr(reply, "Calibrate\tNot done yet") && !strstr(ask("Q2SPOT/1\n3\tprofiles\n"), "uncal"));
    CHECK(strstr(ask("Q2SPOT/1\n4\tuncal\n"), "\terror\tThere's no calibration"));
    snprintf(path, sizeof path, "%s/profiles/Default/calib.txt", app), unlink(path);
    snprintf(path, sizeof path, "%s/profiles/Default/calib.txt.1", app), unlink(path);
    reset_eq();
    paths_init(dir);
}

/* ---- The preview song -------------------------------------------------------------------- */

static void touch(const char *path) {
    FILE *f = fopen(path, "w");
    if (f) fclose(f);
}

/* the context of the row that has part in it, as Q2 Pod keeps it: 0 when there is none, or it is too long */
static int row_ctx(const char *from, const char *part, char *out, size_t room) {
    const char *at = strstr(from, part);
    for (int i = 0; at && i < 4; ++i) at = strchr(at, '\t'), at += at != 0;
    size_t len = at ? strcspn(at, "\t") : 0;
    snprintf(out, room, "%.*s", (int)len, at ? at : "");
    return len && len <= 398;
}

static void check_preview_song(const char *folder) {
    char app[PATH_N + 32], card[PATH_N], p[PATH_N + 64], want[PATH_N + 128];
    snprintf(card, sizeof card, "%s/tcard", dir);
    use_app(app, sizeof app, card, folder);
    snprintf(p, sizeof p, "%s/preview.txt", app), unlink(p);
    reset_eq();
    put("q2-addon.caps", "eq screen audio2 volume player pages\n");
    snprintf(p, sizeof p, "%s/a folder", card), mkdir(p, 0755);
    snprintf(p, sizeof p, "%s/B Folder", card), mkdir(p, 0755);
    snprintf(p, sizeof p, "%s/.hidden", card), mkdir(p, 0755);
    snprintf(p, sizeof p, "%s/System Volume Information", card), mkdir(p, 0755);
    snprintf(p, sizeof p, "%s/$RECYCLE.BIN", card), mkdir(p, 0755);
    snprintf(p, sizeof p, "%s/LOST.DIR", card), mkdir(p, 0755);
    snprintf(p, sizeof p, "%s/FOUND.000", card), mkdir(p, 0755);
    snprintf(p, sizeof p, "%s/Found.Things", card), mkdir(p, 0755); /* a folder of the user's */
    snprintf(p, sizeof p, "%s/z.flac", card), touch(p);
    snprintf(p, sizeof p, "%s/A.MP3", card), touch(p);
    snprintf(p, sizeof p, "%s/cover.jpg", card), touch(p);
    for (int i = 0; i < 60; ++i) snprintf(p, sizeof p, "%s/B Folder/%02d song.flac", card, i), touch(p);
    unlink(strcat(strcpy(p, dir), "/q2-player"));

    ask("Q2SPOT/1\n1\ttune\n");
    CHECK(strstr(reply, "list\tsong\tSound source\tThe song that's on, or a random one\t"));
    /* the card's root: folders, then songs, no hidden folder, no other file, nothing playing */
    ask("Q2SPOT/1\n2\tsong\n");
    char *a = strstr(reply, "\ta folder\t"), *b = strstr(reply, "\tB Folder\t"), *c = strstr(reply, "\tA\t"),
         *z = strstr(reply, "\tz\t");
    CHECK(a && b && c && z && a < b && b < c && c < z);
    CHECK(!strstr(reply, "System Volume") && !strstr(reply, "RECYCLE") && !strstr(reply, "LOST.DIR") &&
          !strstr(reply, "FOUND.000") && strstr(reply, "\tFound.Things\t"));
    CHECK(!strstr(reply, "hidden") && !strstr(reply, ".ear-lab") && !strstr(reply, "cover") &&
          !strstr(reply, "playing now") && !strstr(reply, "\tpages\t"));
    snprintf(want, sizeof want, "list\tsong\tB Folder\t\t%s/B Folder\t", card);
    CHECK(strstr(reply, want));
    /* the song playing first, when it is on the card */
    snprintf(want, sizeof want, "status=playing\npath=%s/z.flac\ntitle=Zed\n", card);
    put("q2-player", want);
    ask("Q2SPOT/1\n3\tsong\n");
    snprintf(want, sizeof want, "action\tpick\tUse the song playing now\tZed\t%s/z.flac\t", card);
    CHECK(strstr(reply, "\n3\tok\t\t\n") && strstr(reply, want) && strstr(reply, want) < strstr(reply, "\ta folder\t"));
    /* Tuning's song when none is chosen: the one playing or paused, from its place in its track */
    {
        char sp[PATH_N], st[64];
        place_t at = { -1, -1, -1 };
        CHECK(playing_song(sp, sizeof sp, st, sizeof st, &at) && !strcmp(st, "Zed") && at.at_s == 0 && at.start_s == 0 && at.end_s == 0);
        snprintf(want, sizeof want, "status=paused\npath=%s/z.flac\ntitle=Zed\nsec=42\nlen=200\n", card);
        put("q2-player", want);
        CHECK(playing_song(sp, sizeof sp, st, sizeof st, &at) && at.at_s == 42 && at.end_s == 0);
        /* a CUE track: its place counted from the track's start, which is 60 s into the file */
        snprintf(want, sizeof want, "status=playing\npath=%s/z.flac\ntitle=Zed\ncuestart=60000\ncueend=240000\nsec=30\n", card);
        put("q2-player", want);
        CHECK(playing_song(sp, sizeof sp, st, sizeof st, &at) && at.at_s == 90 && at.start_s == 60 && at.end_s == 240);
        snprintf(want, sizeof want, "status=stopped\npath=%s/z.flac\ntitle=Zed\n", card);
        put("q2-player", want);
        CHECK(!playing_song(sp, sizeof sp, st, sizeof st, &at));
    }
    put("q2-player", "status=playing\npath=/elsewhere/x.flac\ntitle=X\n");
    ask("Q2SPOT/1\n4\tsong\n");
    CHECK(!strstr(reply, "playing now"));
    /* a folder of 60: 50, then the rest from the cursor */
    snprintf(want, sizeof want, "Q2SPOT/1\n5\tsong\t%s/B Folder\n", card);
    ask(want);
    int rows = 0;
    for (char *l = strchr(reply, '\n'); l && (l = strchr(l + 1, '\n')) && l[1];) ++rows;
    CHECK(strstr(reply, "\n5\tok\tpages\t50\n") && rows == 50 && strstr(reply, "\t00 song\t") && !strstr(reply, "\t50 song\t"));
    snprintf(want, sizeof want, "Q2SPOT/1\n6\tsong\t%s/B Folder\t50\n", card);
    ask(want);
    CHECK(strstr(reply, "\n6\tok\t\t\n") && strstr(reply, "\t50 song\t") && strstr(reply, "\t59 song\t") && !strstr(reply, "\t49 song\t"));
    /* the pick: only a song on the card */
    ask("Q2SPOT/1\n7\tpick\t/etc/passwd\n");
    CHECK(strstr(reply, "\terror\t"));
    snprintf(want, sizeof want, "Q2SPOT/1\n8\tpick\t%s/cover.jpg\n", card);
    CHECK(strstr(ask(want), "\terror\t"));
    snprintf(want, sizeof want, "Q2SPOT/1\n9\tpick\t%s/../card/../z.flac\n", card);
    CHECK(strstr(ask(want), "\terror\t"));
    snprintf(want, sizeof want, "Q2SPOT/1\n10\tsong\t%s/..\n", card);
    CHECK(strstr(ask(want), "\terror\t"));
    snprintf(want, sizeof want, "Q2SPOT/1\n11\tpick\t%s/B Folder/07 song.flac\n", card);
    CHECK(!strncmp(ask(want), "Q2SPOT/1\n11\tok\tSound source: 07 song\t", 37));
    char song[PATH_N];
    snprintf(want, sizeof want, "%s/B Folder/07 song.flac", card);
    char title[256] = "x";
    place_t at = { 1, 1, 1 };
    CHECK(preview_song(song, sizeof song, title, sizeof title, &at) && !strcmp(song, want) && !*title && !at.start_s && !at.end_s && !at.at_s);
    ask("Q2SPOT/1\n12\ttune\n");
    CHECK(strstr(reply, "list\tsong\tSound source\t07 song\t"));
    snprintf(want, sizeof want, "Q2SPOT/1\n13\tsong\t%s/B Folder\n", card);
    CHECK(strstr(ask(want), "action\tpick\t07 song\tIn use\t"));
    /* a CUE track playing: the row picks that track, not the album's file from its first one, even when
     * the player has gone on since; the file's own row isn't marked as the one chosen */
    for (int last = 0; last < 2; ++last) {
        snprintf(want, sizeof want, "status=playing\npath=%s/z.flac\ntitle=50%% Seven\ncuestart=60500\ncueend=%d\nsec=30\n", card, last ? 0 : 240000);
        put("q2-player", want);
        ask("Q2SPOT/1\n20\tsong\n");
        char *ctx = strstr(reply, "action\tpick\tUse the song playing now\t50%25 Seven\t");
        CHECK(ctx != 0);
        if (!ctx) break;
        for (int i = 0; i < 4; ++i) ctx = strchr(ctx, '\t') + 1;
        snprintf(want, sizeof want, "Q2SPOT/1\n21\tpick\t%.*s\n", (int)strcspn(ctx, "\t"), ctx);
        snprintf(p, sizeof p, "status=playing\npath=%s/z.flac\ntitle=Eight\ncuestart=240000\nsec=1\n", card);
        put("q2-player", p);
        CHECK(strstr(ask(want), "\n21\tok\tSound source: 50%25 Seven\t"));
        snprintf(want, sizeof want, "%s/z.flac", card);
        CHECK(preview_song(song, sizeof song, title, sizeof title, &at) && !strcmp(song, want) && !strcmp(title, "50% Seven"));
        CHECK(at.start_s == 60.5 && at.end_s == (last ? 0 : 240) && at.at_s == 60.5);
        CHECK(strstr(ask("Q2SPOT/1\n22\ttune\n"), "list\tsong\tSound source\t50%25 Seven\t"));
        CHECK(strstr(ask("Q2SPOT/1\n23\tsong\n"), "action\tpick\tz\t\t"));
    }
    /* back to the song that's on: offered while one is chosen, at the top only */
    CHECK(strstr(ask("Q2SPOT/1\n40\tsong\n"), "action\tunpick\tPlay the song that's on instead\t"));
    snprintf(want, sizeof want, "Q2SPOT/1\n41\tsong\t%s/B Folder\n", card);
    CHECK(!strstr(ask(want), "unpick"));
    CHECK(strstr(ask("Q2SPOT/1\n42\tunpick\n"), "\n42\tok\tTuning sliders play the song that's on\t") && !preview_song(song, sizeof song, 0, 0, 0));
    CHECK(!strstr(ask("Q2SPOT/1\n43\tsong\n"), "unpick") && strstr(ask("Q2SPOT/1\n44\tunpick\n"), "\n44\tok\t"));
    CHECK(strstr(ask("Q2SPOT/1\n45\ttune\n"), "Sound source\tThe song that's on, or a random one\t"));
    reset_eq();
    /* what is too long for Q2 Pod to send back with the row (398 bytes, escaped) comes back whole all the same:
     * a title, and folders deep in others, their songs and the song playing among them */
    {
        char longest[256] = "", deep[PATH_N], ctx[400], *row;
        for (int i = 0; i < 80; ++i) strcat(longest, "%\xc3\xa9");
        snprintf(want, sizeof want, "status=playing\npath=%.200s/z.flac\ntitle=%s\ncuestart=60500\ncueend=240000\nsec=30\n", card, longest);
        put("q2-player", want);
        CHECK(row_ctx(ask("Q2SPOT/1\n25\tsong\n"), "\tpick\tUse the song playing now\t", ctx, sizeof ctx));
        snprintf(want, sizeof want, "Q2SPOT/1\n26\tpick\t%s\n", ctx);
        CHECK(strstr(ask(want), "\n26\tok\t"));
        CHECK(preview_song(song, sizeof song, title, sizeof title, &at) && !strcmp(title, longest) && at.start_s == 60.5 && at.end_s == 240);

        size_t len = (size_t)snprintf(deep, sizeof deep, "%s/B Folder", card);
        for (int i = 0; len < 410; ++i) {
            len += (size_t)snprintf(deep + len, sizeof deep - len, "/%c100%% a folder with a long name of its own", 'a' + i);
            CHECK(!mkdir(deep, 0755) || errno == EEXIST);
        }
        snprintf(p, sizeof p, "%s/deep.flac", deep);
        CHECK(file_put(p, "x", 1, 0));
        snprintf(want, sizeof want, "%s/B Folder", card);
        for (int i = 0; strcmp(want, deep); ++i) { /* down to it, each folder's row as Q2 Pod sends it back */
            char ask_for[600], name[64];
            if (!i) snprintf(ctx, sizeof ctx, "%.390s", want);
            snprintf(ask_for, sizeof ask_for, "Q2SPOT/1\n27\tsong\t%s\n", ctx), snprintf(name, sizeof name, "\tsong\t%c100%%25 a folder", 'a' + i);
            CHECK(row_ctx(ask(ask_for), name, ctx, sizeof ctx));
            size_t so_far = strlen(want);
            snprintf(want + so_far, sizeof want - so_far, "%.*s", 1 + (int)strcspn(deep + so_far + 1, "/"), deep + so_far);
        }
        char last[600];
        snprintf(last, sizeof last, "Q2SPOT/1\n28\tsong\t%s\n", ctx);
        CHECK(row_ctx(ask(last), "\tpick\tdeep\t", ctx, sizeof ctx));
        snprintf(last, sizeof last, "Q2SPOT/1\n29\tpick\t%s\n", ctx);
        CHECK(strstr(ask(last), "\n29\tok\t") && preview_song(song, sizeof song, title, sizeof title, 0) && !strcmp(song, p));
        snprintf(want, sizeof want, "status=playing\npath=%s\ntitle=Deep\n", p);
        put("q2-player", want);
        CHECK(row_ctx(ask("Q2SPOT/1\n25\tsong\n"), "\tpick\tUse the song playing now\t", ctx, sizeof ctx));
        snprintf(last, sizeof last, "Q2SPOT/1\n30\tpick\t%s\n", ctx);
        CHECK(strstr(ask(last), "\n30\tok\t") && preview_song(song, sizeof song, title, sizeof title, 0) && !strcmp(song, p));
        CHECK(strstr(ask("Q2SPOT/1\n31\tsong\t/#0123456789abcdef\n"), "\terror\tGo back"));
        unlink(p);
        while ((row = strrchr(deep, '/')) && strcmp(row, "/B Folder")) rmdir(deep), *row = 0;
        snprintf(want, sizeof want, "status=playing\npath=%.200s/z.flac\ntitle=T\n", card), put("q2-player", want);
    }
    /* what isn't a place: the song from its start, or no song */
    snprintf(want, sizeof want, "Q2SPOT/1\n24\tpick\t%s/z.flac%%0Anan -5%%0AT\n", card);
    CHECK(strstr(ask(want), "\n24\tok\t") && preview_song(song, sizeof song, title, sizeof title, &at) && !at.start_s && !at.end_s);
    put("q2-addon.caps", "eq screen audio2 volume player\n"); /* no pages: More… instead */
    snprintf(want, sizeof want, "Q2SPOT/1\n14\tsong\t%s/B Folder\n", card);
    CHECK(strstr(ask(want), "\n14\tok\t\t50\n"));
    unlink(strcat(strcpy(p, dir), "/q2-player"));
    reset_eq();
    paths_init(dir);
}

/* Q2 Pod's player, played by a child: it answers a pause request ok. */
static void check_player_pause(void) {
    char path[PATH_N], *s = 0;
    put("q2-addon.caps", "player audio2\n");
    snprintf(path, sizeof path, "%s/q2-ear-lab.player", dir), unlink(path);
    put("q2-player", "status=paused\npath=/mnt/mmc/x.flac\n");
    CHECK(player_pause() && access(path, F_OK)); /* not playing: nothing asked */
    put("q2-player", "title=x\nstatus=playing\n");
    pid_t pid = fork();
    if (!pid) {
        char done[PATH_N];
        snprintf(done, sizeof done, "%s/q2-ear-lab.player.done", dir);
        for (long long end = mono_ms() + 3000; mono_ms() < end; usleep(10000)) {
            char *q = file_get(path, 0), ans[64];
            if (q && strstr(q, "\npause\n")) {
                snprintf(ans, sizeof ans, "%.*s ok\n", (int)strcspn(q, "\n"), q);
                file_put(done, ans, strlen(ans), 0), free(q), _exit(0);
            }
            free(q);
        }
        _exit(1);
    }
    CHECK(player_pause());
    int st;
    waitpid(pid, &st, 0);
    CHECK(WIFEXITED(st) && !WEXITSTATUS(st) && (s = file_get(path, 0)) && strstr(s, "\npause\n"));
    free(s);
    put("q2-addon.caps", "audio2\n");
    CHECK(!player_pause()); /* firmware without player control */
    unlink(path);
    snprintf(path, sizeof path, "%s/q2-player", dir), unlink(path);
}

static int listed(const char *name) { /* a profile's name is in the list */
    prof_t l[PROFILES_MAX];
    int n = profile_list(l, PROFILES_MAX);
    for (int i = 0; i < n; ++i)
        if (!strcmp(l[i].name, name)) return 1;
    return 0;
}

/* Profiles: "Default" made, new, rename, use, delete, the page. */
static void check_profiles(void) {
    char app[PATH_N], path[PATH_N + 64], name[64], *s;
    struct stat st;
    snprintf(path, sizeof path, "%s/pcard", dir);
    use_app(app, sizeof app, path, ".ear-lab");
    double v[SLIDERS], flat[SLIDERS] = { 0 };
    prof_t p, l[PROFILES_MAX];
    CHECK(profile_active(&p) && !strcmp(p.name, "Default") && !strcmp(export_name(), "Ear Lab - Default.txt"));
    snprintf(path, sizeof path, "%s/profiles/Default/sliders.txt", app);
    CHECK(file_put(path, "air=2\n", 6, 0) && (tuning_load(v), v[SLIDERS - 1] == 2));
    /* names: FAT's forbidden characters, %, spaces, a leading dot, length, a character never cut */
    CHECK(profile_clean_name("  Blessing 3 / KZ:ZS10?  ", name, sizeof name) && !strcmp(name, "Blessing 3 - KZ-ZS10-"));
    CHECK(profile_clean_name("..hidden 100%", name, sizeof name) && !strcmp(name, "hidden 100-"));
    CHECK(!profile_clean_name("  .. ", name, sizeof name) && !profile_clean_name("", name, sizeof name));
    CHECK(profile_clean_name("\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9"
                             "\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9x", name, sizeof name) &&
          strlen(name) == 40 && (name[39] & 0xc0) == 0x80);
    CHECK(profile_clean_name("a\tb\x80" "c", name, sizeof name) && !strcmp(name, "a b-c"));
    /* names FAT keeps for devices, alone or before a dot */
    CHECK(profile_clean_name("Aux", name, sizeof name) && !strcmp(name, "Aux-"));
    CHECK(profile_clean_name("com1.5 mm", name, sizeof name) && !strcmp(name, "com1-.5 mm"));
    CHECK(profile_clean_name("con.4567890123456789012345678901234567890", name, sizeof name) &&
          !strcmp(name, "con-.45678901234567890123456789012345678"));
    CHECK(profile_clean_name("Auxiliary", name, sizeof name) && !strcmp(name, "Auxiliary"));
    CHECK(profile_clean_name("Com10", name, sizeof name) && !strcmp(name, "Com10"));
    /* new: its folder, in use from now, its own sliders and export; a name made unique, case aside */
    char made[64];
    CHECK(profile_new("Blessing 3", made, sizeof made) == 1 && !strcmp(made, "Blessing 3"));
    snprintf(path, sizeof path, "%s/profiles/Blessing 3", app);
    CHECK(!stat(path, &st) && S_ISDIR(st.st_mode));
    tuning_load(v);
    CHECK(!memcmp(v, flat, sizeof v) && !strcmp(export_name(), "Ear Lab - Blessing 3.txt"));
    v[1] = 3, tuning_save(v);
    CHECK(profile_new("blessing 3", made, sizeof made) == 1 && !strcmp(made, "blessing 3 2"));
    CHECK(profile_new(0, made, sizeof made) == 1 && !strcmp(made, "Profile 4"));
    CHECK(profile_new("  ", made, sizeof made) == -2);
    /* a 40-byte name made unique stays within 40 bytes */
    CHECK(profile_new("0123456789012345678901234567890123456789", made, sizeof made) == 1);
    CHECK(profile_new("0123456789012345678901234567890123456789", made, sizeof made) == 1 && strlen(made) == 40 &&
          !strcmp(made + 38, " 2"));
    /* the list: by name, case aside */
    int n = profile_list(l, PROFILES_MAX);
    CHECK(n == 6 && !strncmp(l[0].name, "01234567890123456789012345678901234567", 38) && !strcmp(l[2].name, "Blessing 3") &&
          !strcmp(l[3].name, "blessing 3 2") && !strcmp(l[4].name, "Default") && !strcmp(l[5].name, "Profile 4"));
    profile_delete(l[0].name), profile_delete(l[1].name);
    /* use: each keeps its own */
    CHECK(profile_use("Blessing 3") && (tuning_load(v), v[1] == 3) && profile_use("Default") &&
          (tuning_load(v), v[SLIDERS - 1] == 2 && v[1] == 0));
    /* a name from outside that isn't a profile's, nor any path: refused */
    CHECK(!profile_use("Nope") && !profile_use("") && !profile_use("../..") && !profile_use(".") && !profile_use("Default/.."));
    CHECK(profile_delete("../..") == 0 && profile_rename("..", "x", 0, 0) == 0 && profile_active(&p) && !strcmp(p.name, "Default"));
    CHECK(strstr(ask("Q2SPOT/1\n1\tuse\t../..\n"), "\terror\tThat profile is gone"));
    /* rename: the folder moves, the one in use follows; unique against the others, not itself */
    CHECK(profile_rename("Profile 4", "Default", made, sizeof made) == 1 && !strcmp(made, "Default 2"));
    CHECK(profile_rename("Default", "default", made, sizeof made) == 1 && !strcmp(made, "default")); /* case alone */
    CHECK(profile_active(&p) && !strcmp(p.name, "default") && (tuning_load(v), v[SLIDERS - 1] == 2));
    CHECK(profile_rename("default", "Default", 0, 0) == 1 && profile_rename("Default", " . ", 0, 0) == -2);
    CHECK(profile_active(&p) && !strcmp(p.name, "Default"));
    snprintf(path, sizeof path, "%s/profiles/.renaming-Default", app);
    CHECK(access(path, 0)); /* nothing left mid-way */
    /* a full card: profile.txt can't be written (a directory sits where its .new goes), so the one in use
     * can't take a new name; its folder goes back and the rename fails. One not in use still renames. */
    double za[SLIDERS] = { 0 };
    CHECK(profile_new("Aria", made, sizeof made) == 1 && !strcmp(made, "Aria"));
    za[2] = -6;
    CHECK(tuning_save(za));
    CHECK(profile_new("Zero", made, sizeof made) == 1 && !strcmp(made, "Zero"));
    za[2] = 3;
    CHECK(tuning_save(za));
    snprintf(path, sizeof path, "%s/profile.txt.new", app);
    CHECK(mkdir(path, 0755) == 0);
    snprintf(path, sizeof path, "%s/profile.txt.new/x", app);
    CHECK(file_put(path, "x", 1, 0));
    CHECK(profile_rename("Zero", "Zero Red", made, sizeof made) == 0);
    CHECK(profile_new("IEM", made, sizeof made) == 0 && !listed("IEM")); /* none left behind */
    CHECK(profile_active(&p) && !strcmp(p.name, "Zero"));
    CHECK(profile_use("Aria") == -1);
    put("q2-addon.caps", "eq screen audio2 volume player field fieldtext\n");
    CHECK(strstr(ask("Q2SPOT/1\n1\tuse\tAria\n"), "\terror\tCouldn't write to the card\t"));
    CHECK(strstr(ask("Q2SPOT/1\n1\tuse\tGone\n"), "\terror\tThat profile is gone\t"));
    CHECK(profile_active(&p) && !strcmp(p.name, "Zero") && (tuning_load(v), v[2] == 3));
    CHECK(listed("Zero") && !listed("Zero Red"));
    CHECK(profile_rename("Zero", "ZERO", made, sizeof made) == 0);
    CHECK(listed("Zero") && !listed("ZERO") && profile_active(&p) && !strcmp(p.name, "Zero"));
    snprintf(path, sizeof path, "%s/profiles/.renaming-ZERO", app);
    CHECK(access(path, 0)); /* the case-only way back left nothing behind */
    CHECK(profile_rename("Aria", "Aria Blue", made, sizeof made) == 1 && !strcmp(made, "Aria Blue"));
    CHECK(listed("Aria Blue") && !listed("Aria") && profile_active(&p) && !strcmp(p.name, "Zero") && (tuning_load(v), v[2] == 3));
    /* the card has room again: both renames of Zero go through, and it stays in use with its sliders */
    snprintf(path, sizeof path, "%s/profile.txt.new/x", app);
    unlink(path);
    snprintf(path, sizeof path, "%s/profile.txt.new", app);
    CHECK(rmdir(path) == 0);
    CHECK(profile_rename("Zero", "ZERO", made, sizeof made) == 1 && !strcmp(made, "ZERO"));
    CHECK(profile_rename("ZERO", "Zero Red", made, sizeof made) == 1 && !strcmp(made, "Zero Red"));
    CHECK(profile_active(&p) && !strcmp(p.name, "Zero Red") && (tuning_load(v), v[2] == 3));
    /* clean up: Default in use again, Aria and Zero gone */
    CHECK(profile_use("Default") && profile_delete("Zero Red") && profile_delete("Aria Blue"));
    CHECK(profile_active(&p) && !strcmp(p.name, "Default") && !listed("Zero Red") && !listed("Aria Blue"));
    /* the page: the Profile row, then its level, each row naming its profile */
    reset_eq();
    put("q2-addon.caps", "eq screen audio2 volume player field fieldtext\n");
    ask("Q2SPOT/1\n1\ttune\n");
    CHECK(strstr(reply, "list\tprofiles\tProfile\tDefault\t"));
    ask("Q2SPOT/1\n2\tprofiles\n");
    CHECK(strstr(reply, "action\tuse\tDefault\tIn use \xc2\xb7 Not calibrated\tDefault\t") &&
          strstr(reply, "action\tuse\tBlessing 3\tNot calibrated\tBlessing 3\t"));
    CHECK(strstr(reply, "field\tpnew\tNew profile\tName it for your IEMs\t\t\n"));
    CHECK(strstr(reply, "field\tpren\tRename Default\t\tDefault\tDefault\n") && strstr(reply, "action\tpdel\tDelete Default\t"));
    /* a choice: no toast, the mark moves */
    CHECK(!strncmp(ask("Q2SPOT/1\n3\tuse\tBlessing 3\n"), "Q2SPOT/1\n3\tok\t\t\n", 17) && profile_active(&p) &&
          !strcmp(p.name, "Blessing 3"));
    /* New and Rename by field: the reply is the level, with the new name */
    ask("Q2SPOT/1\n4\tpnew\tMoondrop Aria\n");
    CHECK(!strncmp(reply, "Q2SPOT/1\n4\tok\t", 14) && strstr(reply, "\tMoondrop Aria\tIn use") && profile_active(&p) &&
          !strcmp(p.name, "Moondrop Aria"));
    ask("Q2SPOT/1\n5\tpren\tMoondrop Aria\tAria\n");
    CHECK(strstr(reply, "\tuse\tAria\tIn use") && strstr(reply, "Rename Aria\t\tAria\tAria\n"));
    /* a row from before the rename: gone */
    CHECK(strstr(ask("Q2SPOT/1\n6\tuse\tMoondrop Aria\n"), "\terror\tThat profile is gone"));
    CHECK(strstr(ask("Q2SPOT/1\n7\tpren\tAria\t***\n"), "\tok\t") && profile_active(&p) && !strcmp(p.name, "---"));
    CHECK(strstr(ask("Q2SPOT/1\n8\tpren\t---\t  \n"), "\terror\tType a name with letters or numbers"));
    /* calibrated: its date on its row */
    calib_t c = { 0 };
    static const double M[CAL_BANDS] = { 0, -2, -6, -3, 0, 1, 4, 2, -1.5 };
    memcpy(c.match, M, sizeof M), c.have = 1, c.strength = 50;
    CHECK(calib_save(&c, 1));
    ask("Q2SPOT/1\n9\tprofiles\n");
    char want[64];
    snprintf(want, sizeof want, "\tIn use \xc2\xb7 Calibrated %.10s\t---\t", c.date);
    CHECK(strstr(reply, want));
    /* the bands not heard are kept with it */
    c.unheard = 1u << 8 | 1u << 7;
    calib_t uh;
    CHECK(calib_save(&c, 0) && calib_load(&uh) && uh.unheard == c.unheard && uh.corr[8] == 0 && uh.corr[7] == 0);
    c.unheard = 0;
    CHECK(calib_save(&c, 0) && calib_load(&uh) && !uh.unheard);
    /* the list reads a calibration's date and matches without fitting it */
    calib_t lc;
    CHECK(calib_load_of("---", &lc) && lc.have && lc.nf == 0 && !strcmp(lc.date, c.date) && lc.match[6] == 4 &&
          (calib_load(&lc), lc.nf > 0));
    /* delete: two presses; the one in use goes and another takes its place; its folder gone */
    ask("Q2SPOT/1\n10\tpdel\t---\n");
    CHECK(strstr(reply, "\tok\tPress again to delete ---\t") && profile_active(&p) && !strcmp(p.name, "---"));
    ask("Q2SPOT/1\n11\tpdel\t---\n");
    CHECK(strstr(reply, "\tok\tDeleted ---\t") && profile_active(&p) && strcmp(p.name, "---"));
    snprintf(path, sizeof path, "%s/profiles/---", app);
    CHECK(access(path, 0));
    CHECK(strstr(ask("Q2SPOT/1\n12\tpdel\t---\n"), "\terror\tThat profile is gone"));
    /* a folder with the user's own file in it isn't deleted, nor the file */
    snprintf(path, sizeof path, "%s/profiles/Default 2/notes.txt", app);
    CHECK(file_put(path, "mine", 4, 0));
    static const char *const KEPT[] = { "sliders.txt", "tuning.txt", "calib.txt", "calib.txt.1" };
    char kept[PATH_N + 32];
    for (int i = 0; i < 4; ++i) {
        snprintf(kept, sizeof kept, "%s/profiles/Default 2/%s", app, KEPT[i]);
        CHECK(file_put(kept, "x", 1, 0));
    }
    CHECK(!profile_delete("Default 2") && !access(path, 0));
    for (int i = 0; i < 4; ++i) { /* nothing of the profile's gone either */
        snprintf(kept, sizeof kept, "%s/profiles/Default 2/%s", app, KEPT[i]);
        CHECK(!access(kept, 0));
    }
    unlink(path);
    /* nor one with a folder in it, whatever its name, even one of ours */
    snprintf(path, sizeof path, "%s/profiles/Default 2/._mine", app);
    CHECK(!mkdir(path, 0755) && !profile_delete("Default 2") && !access(kept, 0) && !rmdir(path));
    /* what a power cut leaves of a calibration's save, and a Mac's hidden files, don't keep it */
    static const char *const LEFT[] = { "calib.txt.next.new", "calib.txt.new", "sliders.txt.new", ".DS_Store", "._.DS_Store", "._calib.txt", "Thumbs.db", "desktop.ini" };
    CHECK(profile_new("Left", made, sizeof made) == 1);
    for (size_t i = 0; i < sizeof LEFT / sizeof *LEFT; ++i) {
        snprintf(kept, sizeof kept, "%s/profiles/Left/%s", app, LEFT[i]);
        CHECK(file_put(kept, "x", 1, 0));
    }
    snprintf(path, sizeof path, "%s/profiles/Left", app);
    CHECK(profile_delete("Left") && access(path, 0) && profile_use("Default"));
    /* one the card won't let go is whole still; one it stops halfway is deleted all the same, the rest
     * gone at the next start, as after a power cut */
    char hidden[PATH_N + 32];
    snprintf(hidden, sizeof hidden, "%s/profiles/.deleting", app);
    CHECK(profile_new("Half", made, sizeof made) == 1 && tuning_save(za));
    rename_fails = 1;
    CHECK(profile_delete("Half") == -1 && !rename_fails && (tuning_load(v), v[2] == 3) && profile_active(&p) && !strcmp(p.name, "Half"));
    snprintf(path, sizeof path, "%s/profiles/Half", app);
    if (getuid()) { /* root removes them all the same */
        CHECK(!chmod(path, 0555) && profile_delete("Half") == 1 && !listed("Half") && !access(hidden, 0));
        CHECK(profile_active(&p) && listed(p.name) && !chmod(hidden, 0755));
        store_recover();
        CHECK(access(hidden, 0) && !listed("Half"));
    }
    /* a name something else on the card has already: another is made, for a new one and for a rename */
    snprintf(path, sizeof path, "%s/profiles/Taken", app);
    CHECK(file_put(path, "mine", 4, 0) && profile_new("Taken", made, sizeof made) == 1 && !strcmp(made, "Taken 2"));
    CHECK(profile_active(&p) && !strcmp(p.name, "Taken 2") && holds(app, "profiles/Taken", "mine"));
    CHECK(profile_rename("Taken 2", "taken 2", made, sizeof made) == 1 && !strcmp(made, "taken 2"));
    CHECK(profile_rename("taken 2", "Taken", made, sizeof made) == 1 && !strcmp(made, "Taken 2"));
    CHECK(profile_delete("Taken 2") == 1 && !unlink(path));
    /* what an earlier one left isn't in the way of the next */
    CHECK(!mkdir(hidden, 0755) && profile_new("Next", made, sizeof made) == 1 && tuning_save(za));
    snprintf(kept, sizeof kept, "%s/profiles/.deleting/calib.txt", app);
    CHECK(file_put(kept, "x", 1, 0) && profile_delete("Next") == 1 && access(hidden, 0) && profile_use("Default"));
    /* a folder named on a computer, with a % in it: every toast that names it is one Q2 Pod can read */
    snprintf(path, sizeof path, "%s/profiles/100%% Bass", app);
    CHECK(!mkdir(path, 0755) && profile_use("100% Bass"));
    CHECK(!strncmp(ask("Q2SPOT/1\n12\tsave\n"), "Q2SPOT/1\n12\tok\tSaved Ear Lab - 100%25 Bass.txt\t\n", 49));
    CHECK(!strncmp(ask("Q2SPOT/1\n12\tpdel\t100%25 Bass\n"), "Q2SPOT/1\n12\tok\tPress again to delete 100%25 Bass\t\n", 52));
    CHECK(!strncmp(ask("Q2SPOT/1\n12\tpdel\t100%25 Bass\n"), "Q2SPOT/1\n12\tok\tDeleted 100%25 Bass\t\n", 38) && access(path, 0));
    /* down to one: no Delete row, and the last one stays */
    CHECK(profile_delete("Default 2") && profile_delete("blessing 3 2") && profile_delete("Blessing 3") && !profile_delete("Default"));
    ask("Q2SPOT/1\n13\tprofiles\n");
    CHECK(!strstr(reply, "pdel") && profile_list(l, PROFILES_MAX) == 1);
    /* without the field word: New makes "Profile N" with a toast; no Rename */
    put("q2-addon.caps", "eq screen audio2 volume player\n");
    ask("Q2SPOT/1\n14\tprofiles\n");
    CHECK(strstr(reply, "action\tpnew\tNew profile\t") && !strstr(reply, "pren"));
    CHECK(strstr(ask("Q2SPOT/1\n15\tpnew\n"), "\tok\tMade Profile 2\t"));
    /* the most there can be */
    n = profile_list(l, PROFILES_MAX);
    for (; n < PROFILES_MAX; ++n) CHECK_QUIET(profile_new(0, 0, 0) == 1);
    CHECK(profile_new("One more", 0, 0) == -1 && strstr(ask("Q2SPOT/1\n16\tpnew\n"), "\terror\t40 profiles at most"));
    ask("Q2SPOT/1\n17\tprofiles\n");
    CHECK(!strstr(reply, "pnew") && !strstr(reply, "not shown"));
    /* more, made on a computer: said, and one of them can be the one in use */
    static const char *const MADE[] = { "zz past the most", "a name of more than forty letters, for its IEMs" };
    for (int i = 0; i < 2; ++i) {
        snprintf(path, sizeof path, "%s/profiles/%s", app, MADE[i]);
        CHECK(!mkdir(path, 0755));
    }
    CHECK(strstr(ask("Q2SPOT/1\n17\tprofiles\n"), "info\t\t2 folders not shown\t"));
    CHECK(!profile_use(MADE[1]) && !profile_use("..") && !profile_use(""));
    CHECK(profile_use(MADE[0]) && profile_active(&p) && !strcmp(p.name, MADE[0]));
    for (int i = 0; i < 2; ++i) snprintf(path, sizeof path, "%s/profiles/%s", app, MADE[i]), rmdir(path);
    /* Save: the profile's own file */
    CHECK(profile_use("Default") && profile_export(0, flat));
    snprintf(path, sizeof path, "%s/pcard/EQ/Ear Lab - Default.txt", dir);
    CHECK((s = file_get(path, 0)) != 0);
    free(s);
    reset_eq();
    paths_init(dir);
}

/* A run leaving within a second of Apply: eq_finish waits for the preset's answer, so it is sent,
 * applied.txt is written, and Pod's own PEQ is kept once, not replaced by Ear Lab's on the next Apply */
static void check_leave(const char *folder) {
    char card[PATH_N], app[PATH_N + 32], bak[PATH_N + 32], applied[PATH_N + 48], eqp[PATH_N + 32];
    char done[PATH_N + 32], exported[PATH_N + 128], *b;
    static const char USER_PEQ[] = "Filter 1: ON PK Fc 3000 Hz Gain -4 dB Q 2\n";
    static const char P1[] = "Filter 1: ON PK Fc 2000 Hz Gain 5 dB Q 1\n";
    static const char P2[] = "Filter 1: ON PK Fc 700 Hz Gain 2 dB Q 1\n";
    snprintf(card, sizeof card, "%s/tcard", dir);
    use_app(app, sizeof app, card, folder);
    snprintf(bak, sizeof bak, "%s/EQ/before_ear_lab.txt", card), unlink(bak);
    snprintf(applied, sizeof applied, "%s/applied.txt", app), unlink(applied);
    snprintf(eqp, sizeof eqp, "%s/q2-ear-lab.eq", dir), unlink(eqp);
    snprintf(done, sizeof done, "%s/q2-ear-lab.eq.done", dir), unlink(done);
    /* Save to EQ folder: the card's, wherever the app is */
    snprintf(exported, sizeof exported, "%s/EQ/%s", card, export_name()), unlink(exported);
    CHECK(profile_export(0, (double[SLIDERS]){ 1 }) && !access(exported, F_OK));

    /* Q2 Pod: each new request answered, a get giving back its PEQ and any other body replacing it */
    pid_t pid = fork();
    if (!pid) {
        char seen[64] = "", peq[4096], ans[8192], *s;
        snprintf(peq, sizeof peq, "%s", USER_PEQ);
        for (long long end = mono_ms() + 8000; mono_ms() < end; usleep(100000)) {
            if (!(s = file_get(eqp, 0))) continue;
            size_t sl = strcspn(s, "\n");
            char line[64];
            snprintf(line, sizeof line, "%.*s", (int)(sl < 63 ? sl : 63), s);
            if (strcmp(line, seen)) {
                const char *body = s[sl] ? s + sl + 1 : s + sl;
                snprintf(seen, sizeof seen, "%s", line);
                if (strcmp(body, "get")) snprintf(peq, sizeof peq, "%s", body);
                snprintf(ans, sizeof ans, "%s ok\nmode peq\n%s", seen, peq);
                file_put(done, ans, strlen(ans), 0);
            }
            free(s);
        }
        _exit(0);
    }

    eq_t q = { 0 };
    CHECK(eq_apply(&q, P1));
    eq_finish(&q);
    CHECK(q.state == EQ_OK && q.text && !strcmp(q.text, P1));
    CHECK((b = file_get(applied, 0)) && !strcmp(b, P1)); free(b);
    CHECK((b = file_get(bak, 0)) && !strcmp(b, USER_PEQ)); free(b);
    /* the second Apply finds Ear Lab's own PEQ on Pod, so the user's stays kept */
    free(q.text), q.text = 0;
    CHECK(eq_apply(&q, P2));
    eq_finish(&q);
    CHECK(q.state == EQ_OK && q.text && !strcmp(q.text, P2));
    CHECK((b = file_get(bak, 0)) && !strcmp(b, USER_PEQ)); free(b);
    free(q.text), free(q.pending), q.text = q.pending = 0;
    kill(pid, SIGKILL), waitpid(pid, 0, 0);

    /* no Pod answering: eq_finish gives up after about 2 s, the preset not sent */
    eq_t n = { 0 };
    long long t0 = mono_ms();
    CHECK(eq_apply(&n, P1));
    eq_finish(&n);
    long long took = mono_ms() - t0;
    CHECK(took >= 1900 && took < 3000 && n.state != EQ_OK);
    CHECK(eq_unsure()); /* and the page says so, till an Apply gets its ok */
    put("q2-addon.caps", "eq screen audio2 volume player\n");
    CHECK(strstr(ask("Q2SPOT/1\n1\ttune\n"), "info\t\tYour last Apply may have failed\t"));
    reset_eq();
    free(n.text), free(n.pending), memset(&n, 0, sizeof n);
    /* the preset gone out as the run ended: not confirmed till Pod's ok to it, however late */
    n.state = EQ_IDLE;
    CHECK(eq_send(&n, P1) && (n.apply = 1));
    eq_finish(&n);
    CHECK(eq_unsure() && eq_unsure());
    char late[128];
    snprintf(late, sizeof late, "%s ok\nmode peq\n%s", n.seq, P1);
    CHECK(file_put(done, late, strlen(late), 0) && !eq_unsure() && !unlink(done) && !eq_unsure());
    free(n.text), free(n.pending);
    paths_init(dir);
}

/* A fake Q2 Pod with an EQ per output, answered by hand: pod_answer replies to the request in
 * q2-ear-lab.eq (a get gives back the output's PEQ, any other body replaces it) */
enum { JACK, BLUETOOTH };
static int pod_out;
static char pod_eq[2][4096];
static const char *pod_mode = "peq";

static void pod_answer(void) {
    char path[PATH_N], done[PATH_N + 16], ans[8192], seq[64], *req, *body;
    snprintf(path, sizeof path, "%s/q2-ear-lab.eq", dir);
    snprintf(done, sizeof done, "%s/q2-ear-lab.eq.done", dir);
    if (!(req = file_get(path, 0))) return;
    size_t sl = strcspn(req, "\n");
    snprintf(seq, sizeof seq, "%.*s", (int)sl, req);
    body = req[sl] ? req + sl + 1 : req + sl;
    if (!strcmp(body, "off")) pod_mode = "off";
    else if (strcmp(body, "get")) snprintf(pod_eq[pod_out], sizeof pod_eq[0], "%s", body), pod_mode = "peq";
    snprintf(ans, sizeof ans, "%s ok\nmode %s\n%s", seq, pod_mode, pod_eq[pod_out]);
    file_put(done, ans, strlen(ans), 0);
    free(req);
}

/* an eq_apply of preset on output out, Pod answering each request as it is sent */
static void apply_on(eq_t *q, int out, const char *preset) {
    pod_out = out;
    free(q->text), q->text = 0;
    CHECK(eq_apply(q, preset));
    pod_answer();
    eq_poll(q);
    pod_answer();
    CHECK(eq_poll(q) == EQ_OK && q->text && !strcmp(q->text, preset));
}

/* the i-th of many presets, two lines each, all different */
static size_t preset_n(int i, char *out, size_t n) {
    return (size_t)snprintf(out, n,
                            "Filter 1: ON PK Fc %d Hz Gain 1 dB Q 1\nFilter 2: ON PK Fc %d Hz Gain 2 dB Q 1\n",
                            100 + i, 1000 + i);
}

/* Pod's EQ per output: each Apply keeps the user's own EQ, and only an EQ Ear Lab never applied is
 * saved, whichever output it came from */
static void check_eq_keep(void) {
    char card[PATH_N], app[PATH_N + 16], bak[PATH_N + 32], applied[PATH_N + 32], text[4096], *b;
    static const char USER_PEQ[] = "Filter 1: ON PK Fc 3000 Hz Gain -4 dB Q 2\n";
    static const char P1[] = "Filter 1: ON PK Fc 2000 Hz Gain 5 dB Q 1\n";
    static const char P2[] = "Filter 1: ON PK Fc 700 Hz Gain 2 dB Q 1\n";
    static const char P3[] = "Filter 1: ON PK Fc 900 Hz Gain 3 dB Q 1\n";
    static const char FOREIGN[] = "Filter 1: ON PK Fc 6000 Hz Gain -2 dB Q 3\n";
    static const char OLD[] = "Filter 1: ON PK Fc 800 Hz Gain 3 dB Q 1\n";
    static const char PAIR[] =
        "Filter 1: ON PK Fc 2000 Hz Gain 5 dB Q 1\nFilter 2: ON PK Fc 700 Hz Gain 2 dB Q 1\n";
    char saved[32], bak2[PATH_N + 40];
    snprintf(card, sizeof card, "%s/keep", dir);
    use_app(app, sizeof app, card, ".ear-lab");
    snprintf(bak, sizeof bak, "%s/EQ/before_ear_lab.txt", card), unlink(bak);
    snprintf(applied, sizeof applied, "%s/applied.txt", app), unlink(applied);
    eq_t q = { 0 };

    /* (a) jack, Bluetooth, jack: the jack's EQ from its first Apply is still Ear Lab's */
    snprintf(pod_eq[JACK], sizeof pod_eq[0], "%s", USER_PEQ);
    *pod_eq[BLUETOOTH] = 0; /* no EQ there yet */
    apply_on(&q, JACK, P1);
    CHECK((b = file_get(bak, 0)) && !strcmp(b, USER_PEQ)); free(b);
    apply_on(&q, BLUETOOTH, P2);
    apply_on(&q, JACK, P3);
    CHECK(!*q.backed_up);
    CHECK((b = file_get(bak, 0)) && !strcmp(b, USER_PEQ)); free(b);
    /* a real foreign EQ on Bluetooth is still saved */
    snprintf(pod_eq[BLUETOOTH], sizeof pod_eq[0], "%s", FOREIGN);
    apply_on(&q, BLUETOOTH, P1);
    snprintf(bak2, sizeof bak2, "%s/EQ/before_ear_lab 2.txt", card);
    CHECK(!strcmp(q.backed_up, "before_ear_lab 2.txt"));
    CHECK((b = file_get(bak2, 0)) && !strcmp(b, FOREIGN)); free(b);
    CHECK((b = file_get(bak, 0)) && !strcmp(b, USER_PEQ)); free(b); /* not over the jack's */
    /* one nobody has set isn't kept; the same with anything of the user's in it is */
    static const char UNSET[] = "Filter 1: OFF PK Fc 100 Hz Gain 0 dB Q 1\nFilter 2: OFF HSC Fc 8000 Hz Gain 0 dB Q 0.7\n";
    CHECK(peq_backup(UNSET, saved, sizeof saved) && !*saved);
    static const char *const SET[] = { "Filter 1: ON PK Fc 100 Hz Gain 0 dB Q 1\n", "Filter 1: OFF PK Fc 100 Hz Gain -4 dB Q 1\n",
                                       "Preamp: -3 dB\nFilter 1: OFF PK Fc 100 Hz Gain 0 dB Q 1\n" };
    for (int i = 0; i < 3; ++i) {
        CHECK(peq_backup(SET[i], saved, sizeof saved) && *saved);
        snprintf(text, sizeof text, "%s/EQ/%s", card, saved), unlink(text);
    }
    /* the old EQ put back as it was, its preamp too, and off when it was off; it stays the user's own, so the
     * next Apply can put it back again even without its file */
    {
        static const char MINE[] = "Preamp: -3.5 dB\nFilter 1: ON PK Fc 4321 Hz Gain -4 dB Q 2\n";
        static const char *const MODE[] = { "peq", "off", "3eq" };
        for (int i = 0; i < 3; ++i) {
            char name[BEFORE_NAME], mode[8];
            snprintf(pod_eq[JACK], sizeof pod_eq[0], "%s", MINE), pod_mode = MODE[i];
            apply_on(&q, JACK, P1);
            CHECK(!strcmp(pod_mode, "peq") && q.was_3eq == (i == 2));
            CHECK((b = peq_before(name, mode)) && !strcmp(b, MINE) && !strcmp(mode, MODE[i]));
            free(b);
            apply_on(&q, JACK, P2); /* another of Ear Lab's: the user's own is still the one before */
            CHECK(eq_put_back(&q));
            for (int k = 0; k < 4 && q.state == EQ_WAITING; ++k) pod_answer(), eq_poll(&q);
            CHECK(q.state == EQ_OK && !strcmp(pod_eq[JACK], MINE) && !strcmp(pod_mode, i == 1 ? "off" : "peq"));
            snprintf(text, sizeof text, "%s/EQ/%s", card, name), unlink(text);
            CHECK(!peq_before(name, mode) && !eq_put_back(&q));
        }
        pod_mode = "peq";
    }
    /* one kept already isn't kept twice; past 999 the EQ isn't replaced: no copy is written over */
    CHECK(peq_backup(FOREIGN, saved, sizeof saved) && !strcmp(saved, "before_ear_lab 2.txt"));
    for (int i = 0; i < 120; ++i) {
        snprintf(text, sizeof text, "Preamp: -%d dB\n", i + 1);
        CHECK_QUIET(peq_backup(text, saved, sizeof saved));
    }
    CHECK(!strcmp(saved, "before_ear_lab 122.txt"));
    for (int i = 123; i <= 999; ++i) {
        snprintf(bak2, sizeof bak2, "%s/EQ/before_ear_lab %d.txt", card, i);
        CHECK_QUIET(file_put(bak2, "x\n", 2, 0));
    }
    CHECK(!peq_backup("Preamp: -7.5 dB\n", saved, sizeof saved) && !*saved);
    CHECK((b = file_get(bak2, 0)) && !strcmp(b, "x\n")); free(b);
    CHECK(peq_backup(FOREIGN, saved, sizeof saved) && !strcmp(saved, "before_ear_lab 2.txt")); /* one kept already will do */
    snprintf(bak2, sizeof bak2, "%s/EQ/before_ear_lab 2.txt", card);
    CHECK((b = file_get(bak, 0)) && !strcmp(b, USER_PEQ)); free(b);
    CHECK((b = file_get(bak2, 0)) && !strcmp(b, FOREIGN)); free(b);
    for (int i = 2; i <= 999; ++i) snprintf(bak2, sizeof bak2, "%s/EQ/before_ear_lab %d.txt", card, i), unlink(bak2);

    /* (b) twenty Applies on Bluetooth between two on the jack */
    unlink(bak), unlink(applied);
    snprintf(pod_eq[JACK], sizeof pod_eq[0], "%s", USER_PEQ);
    *pod_eq[BLUETOOTH] = 0; /* no EQ there yet */
    apply_on(&q, JACK, P1);
    for (int i = 0; i < 20; ++i) {
        snprintf(text, sizeof text, "Filter 1: ON PK Fc %d Hz Gain 1 dB Q 1\n", 100 + i);
        apply_on(&q, BLUETOOTH, text);
    }
    apply_on(&q, JACK, P2);
    CHECK(!*q.backed_up);
    CHECK((b = file_get(bak, 0)) && !strcmp(b, USER_PEQ)); free(b);

    /* (c) an old applied.txt, one EQ and no empty line, is recognised */
    unlink(bak);
    file_put(applied, OLD, strlen(OLD), 0);
    snprintf(pod_eq[JACK], sizeof pod_eq[0], "%s", OLD);
    apply_on(&q, JACK, P1);
    CHECK(!*q.backed_up);
    CHECK(!(b = file_get(bak, 0))); free(b);
    snprintf(text, sizeof text, "%s\n%s", P1, OLD);
    CHECK((b = file_get(applied, 0)) && !strcmp(b, text)); free(b);

    /* (d) only the first or only the last lines of an entry are not that entry */
    file_put(applied, PAIR, strlen(PAIR), 0);
    snprintf(pod_eq[JACK], sizeof pod_eq[0], "%s", PAIR);
    apply_on(&q, JACK, P2);
    CHECK(!*q.backed_up);
    file_put(applied, PAIR, strlen(PAIR), 0);
    snprintf(pod_eq[JACK], sizeof pod_eq[0], "Filter 1: ON PK Fc 2000 Hz Gain 5 dB Q 1\n");
    apply_on(&q, JACK, P2);
    CHECK(!strcmp(q.backed_up, "before_ear_lab.txt"));
    CHECK((b = file_get(bak, 0)) && !strcmp(b, "Filter 1: ON PK Fc 2000 Hz Gain 5 dB Q 1\n")); free(b);
    unlink(bak);
    file_put(applied, PAIR, strlen(PAIR), 0);
    snprintf(pod_eq[JACK], sizeof pod_eq[0], "Filter 2: ON PK Fc 700 Hz Gain 2 dB Q 1\n");
    apply_on(&q, JACK, P2);
    CHECK(!strcmp(q.backed_up, "before_ear_lab.txt"));
    CHECK((b = file_get(bak, 0)) && !strcmp(b, "Filter 2: ON PK Fc 700 Hz Gain 2 dB Q 1\n")); free(b);

    /* (e) the same EQ twice is one entry; an EQ without its last '\n' matches its entry too */
    unlink(bak), unlink(applied);
    snprintf(pod_eq[JACK], sizeof pod_eq[0], "%s", USER_PEQ);
    apply_on(&q, JACK, P1);
    apply_on(&q, JACK, P1);
    CHECK(!*q.backed_up);
    CHECK((b = file_get(applied, 0)) && !strcmp(b, P1)); free(b);
    peq_applied("Filter 1: ON PK Fc 2500 Hz Gain 1 dB Q 1");
    CHECK(peq_backup("Filter 1: ON PK Fc 2500 Hz Gain 1 dB Q 1", saved, sizeof saved) && !*saved);
    CHECK(peq_backup("Filter 1: ON PK Fc 2500 Hz Gain 1 dB Q 1\n", saved, sizeof saved) && !*saved);

    /* (f) a PEQ of only a balance or a preamp, as an imported file can be, is the user's too; an empty one
     * has nothing to keep */
    static const char *const NO_BANDS[] = {
        "Preamp: -4 dB\nChannel: L\nPreamp: -3 dB\nChannel: R\nPreamp: 0 dB\nChannel: all\n", "Preamp: -6 dB\n" };
    for (int i = 0; i < 2; ++i) {
        unlink(bak), unlink(applied);
        snprintf(pod_eq[JACK], sizeof pod_eq[0], "%s", NO_BANDS[i]);
        apply_on(&q, JACK, P1);
        CHECK(q.state == EQ_OK && !strcmp(q.backed_up, "before_ear_lab.txt"));
        CHECK((b = file_get(bak, 0)) && !strcmp(b, NO_BANDS[i])); free(b);
    }
    unlink(bak), unlink(applied);
    *pod_eq[JACK] = 0;
    apply_on(&q, JACK, P1);
    CHECK(q.state == EQ_OK && !*q.backed_up && access(bak, F_OK));

    /* (g) the run left before Pod took the preset, its answer never read: the next Apply knows that EQ
     * as its own all the same, and the user's stays kept */
    unlink(bak), unlink(applied);
    snprintf(pod_eq[JACK], sizeof pod_eq[0], "%s", USER_PEQ);
    eq_t left = { 0 };
    pod_out = JACK;
    CHECK(eq_apply(&left, P1));
    pod_answer();
    CHECK(eq_poll(&left) == EQ_WAITING && !strcmp(left.backed_up, "before_ear_lab.txt")); /* the get answered, the preset out */
    free(left.text), free(left.pending);
    pod_answer(); /* late: nobody waits for it now */
    CHECK(!strcmp(pod_eq[JACK], P1));
    apply_on(&q, JACK, P2);
    CHECK(!*q.backed_up);
    CHECK((b = file_get(bak, 0)) && !strcmp(b, USER_PEQ)); free(b);

    /* (h) dropped before its preset goes: Pod's EQ as it was, nothing recorded, and the next one goes through;
     * too late once it has gone */
    unlink(bak), unlink(applied);
    snprintf(pod_eq[JACK], sizeof pod_eq[0], "%s", USER_PEQ);
    eq_t drop = { 0 };
    CHECK(!eq_cancel(&drop) && eq_apply(&drop, P1) && eq_cancel(&drop) && drop.state != EQ_WAITING);
    pod_answer();
    CHECK(eq_poll(&drop) != EQ_WAITING && !strcmp(pod_eq[JACK], USER_PEQ) && access(applied, F_OK) && access(bak, F_OK));
    CHECK(eq_apply(&drop, P1));
    pod_answer();
    CHECK(eq_poll(&drop) == EQ_WAITING && !eq_cancel(&drop));
    pod_answer();
    CHECK(eq_poll(&drop) == EQ_OK && !strcmp(pod_eq[JACK], P1));

    /* (i) what is said of it (tests/runs.c: all of it is in the box) */
    char said[200];
    eq_outcome(&drop, "Aria", 0, said, sizeof said);
    CHECK(!strcmp(said, "Applied Aria\nOld EQ saved: EQ/before_ear_lab.txt"));
    drop.was_3eq = 1, eq_outcome(&drop, "Aria", 0, said, sizeof said), drop.was_3eq = 0;
    CHECK(!strcmp(said, "Applied Aria\nOld EQ saved: EQ/before_ear_lab.txt\nSimple (3EQ) is now off"));
    eq_outcome(&drop, "Aria", "Not saved: the card is full", said, sizeof said);
    CHECK(!strcmp(said, "Applied\nOld EQ saved: EQ/before_ear_lab.txt\nNot saved: the card is full"));
    drop.backed_up[0] = 0, eq_outcome(&drop, "Aria", 0, said, sizeof said);
    CHECK(!strcmp(said, "Applied Aria to Pod's EQ"));
    eq_outcome(&drop, "Aria", "Not saved: the card is full", said, sizeof said);
    CHECK(!strcmp(said, "Applied it to Pod's EQ\nNot saved: the card is full"));
    drop.state = EQ_ERROR, strcpy(drop.why, "bad line 3"), eq_outcome(&drop, "Aria", 0, said, sizeof said);
    CHECK(!strcmp(said, "Pod's EQ: bad line 3"));
    free(drop.text), free(drop.pending);

    /* very many Applies on Bluetooth: applied.txt stays within 64 KB, holds only whole entries, the
     * newest first, and still recognises the newest */
    enum { MANY = 3300 };
    unlink(applied);
    *pod_eq[BLUETOOTH] = 0;
    for (int i = 0; i < MANY; ++i) {
        preset_n(i, text, sizeof text);
        apply_on(&q, BLUETOOTH, text);
    }
    size_t len = 0;
    b = file_get(applied, &len);
    CHECK(b && len <= 256 * 1024 && len > 0 && b[len - 1] == '\n');
    int want = MANY - 1, kept = 0, ok = b != 0;
    const char *p = b;
    while (ok && *p) {
        char w[256];
        size_t wl = preset_n(want, w, sizeof w);
        ok = want >= 0 && !strncmp(p, w, wl);
        p += wl, ++kept, --want;
        if (*p == '\n') ++p;
    }
    CHECK(ok && kept > 1 && kept < MANY);
    free(b);
    preset_n(MANY - 1, text, sizeof text);
    CHECK(peq_backup(text, saved, sizeof saved) && !*saved);
    preset_n(0, text, sizeof text);
    CHECK(peq_backup(text, saved, sizeof saved) && *saved);

    free(q.text), free(q.pending);
    unlink(bak);
    paths_init(dir);
}

/* ---- Power cuts: rename() ends the process just before its cut_at'th call, when set; the checks
 * fork a child for each cut. Otherwise it is the real rename. This one takes over libc's for
 * store.c and common.c too, so their renames are the ones cut. */
#define CUT_EXIT 77
static int cut_at, calls;
int rename(const char *a, const char *b) {
    if (cut_at && ++calls == cut_at) _exit(CUT_EXIT);
    if (rename_fails && !--rename_fails) return rename_fails = rename_more > 0, rename_more -= rename_more > 0, errno = EIO, -1;
    unsynced = 1;
    return renameat(AT_FDCWD, a, AT_FDCWD, b);
}

int fsync(int fd) {
    struct stat st;
    if (!fstat(fd, &st) && S_ISDIR(st.st_mode)) unsynced = 0;
    return (int)syscall(SYS_fsync, fd);
}

typedef int (*op_t)(void *);

/* op in a forked child, cut before its cut'th rename (0: not cut). Its exit status: 0 when op ran
 * to its end and returned 1, 3 when it returned 0, CUT_EXIT when cut, -1 when the child died
 * otherwise. */
static int in_child(int cut, op_t op, void *arg) {
    fflush(stdout), fflush(stderr);
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (!pid) {
        cut_at = cut, calls = 0;
        _exit(op(arg) ? 0 : 3);
    }
    int st = 0;
    if (waitpid(pid, &st, 0) != pid || !WIFEXITED(st)) return -1;
    return WEXITSTATUS(st);
}

static const double OLD_M[CAL_BANDS] = { 0, -2, -6, -3, 0, 1, 4, 2, -1.5 };
static const double NEW_M[CAL_BANDS] = { 0, -1, -4, -5, 0, 2, 3, 1, -2.5 };
#define OLD_STRENGTH 60
#define NEW_STRENGTH 30

static void make_cal(calib_t *c, const double m[CAL_BANDS], int strength) {
    memset(c, 0, sizeof *c);
    memcpy(c->match, m, sizeof(double) * CAL_BANDS);
    c->have = 1, c->strength = strength;
}

/* the active profile's calibration is m at strength */
static int cal_is(const double m[CAL_BANDS], int strength) {
    calib_t d;
    return calib_load(&d) && d.have && d.strength == strength && !memcmp(d.match, m, sizeof(double) * CAL_BANDS);
}

/* 1 when profiles/ holds an entry named .renaming or .renaming-<rest> */
static int renaming_left(const char *app) {
    char p[PATH_N];
    snprintf(p, sizeof p, "%s/profiles", app);
    DIR *d = opendir(p);
    int left = 0;
    for (struct dirent *de; d && (de = readdir(d));) left |= !strncmp(de->d_name, ".renaming", 9);
    if (d) closedir(d);
    return left;
}

/* a fresh app folder, dir/recover/.ear-lab, in use; nothing in it yet */
static void fresh_app(char *app, size_t n) {
    char cmd[PATH_N + 32], path[PATH_N];
    snprintf(cmd, sizeof cmd, "rm -rf '%s/recover'", dir);
    CHECK(!system(cmd));
    snprintf(path, sizeof path, "%s/recover", dir);
    CHECK(!mkdir(path, 0755));
    snprintf(app, n, "%s/.ear-lab", path);
    CHECK(!mkdir(app, 0755));
    paths_init(app);
}

static int op_save(void *arg) { return calib_save(arg, 1); }
static int op_case(void *arg) { return profile_rename("zero", "Zero", arg, 64) == 1; }

/* A fresh calibration saved over the one in use (old: there is one), cut before each rename in
 * turn. After store_recover the old one or the new one is there, never none, and no calib.txt.next
 * is left. After a Reset, a further store_recover brings nothing back. */
static void cut_save(int old) {
    char app[PATH_N], path[2 * PATH_N], next[2 * PATH_N], made[64];
    calib_t oldc, newc, d;
    make_cal(&oldc, OLD_M, OLD_STRENGTH), make_cal(&newc, NEW_M, NEW_STRENGTH);
    int done = 0, cuts = 0;
    for (int cut = 1; cut <= 4 && !done; ++cut) {
        fresh_app(app, sizeof app);
        CHECK(profile_new("Default", made, sizeof made) == 1);
        snprintf(path, sizeof path, "%s/profiles/Default/calib.txt", app);
        snprintf(next, sizeof next, "%s/profiles/Default/calib.txt.next", app);
        if (old) CHECK(calib_save(&oldc, 1));
        int code = in_child(cut, op_save, &newc);
        if (code == 0) {
            done = 1;
            CHECK(cal_is(NEW_M, NEW_STRENGTH) && access(next, F_OK) != 0);
        } else if (code == CUT_EXIT) {
            ++cuts;
            store_recover();
            /* 1: calib.txt.next not whole yet; 2: whole, the old one not moved; 3: moved */
            if (cut == 3 || (cut == 2 && !old)) CHECK(cal_is(NEW_M, NEW_STRENGTH));
            else if (old) CHECK(cal_is(OLD_M, OLD_STRENGTH));
            else CHECK(!calib_load(&d));
            CHECK(access(next, F_OK) != 0);
            if (cal_is(OLD_M, OLD_STRENGTH) || cal_is(NEW_M, NEW_STRENGTH)) {
                CHECK(calib_reset());
                store_recover();
                CHECK(!calib_load(&d) && access(path, F_OK) != 0);
            }
        } else
            CHECK(code == CUT_EXIT);
    }
    CHECK(done && cuts == 3);
}

/* profile "zero" in use with a calibration, renamed to "Zero", cut before each rename in turn.
 * After store_recover one profile is named zero or Zero, it is the one in use, its calibration
 * loads, nothing .renaming is left, and a change of case works again. */
static void cut_case(void) {
    char app[PATH_N], made[64];
    calib_t c;
    prof_t p, l[PROFILES_MAX];
    make_cal(&c, OLD_M, OLD_STRENGTH);
    int done = 0, cuts = 0;
    for (int cut = 1; cut <= 4 && !done; ++cut) {
        fresh_app(app, sizeof app);
        CHECK(profile_new("zero", made, sizeof made) == 1 && !strcmp(made, "zero"));
        CHECK(calib_save(&c, 1));
        int code = in_child(cut, op_case, made);
        if (code == 0) {
            done = 1;
            CHECK(profile_active(&p) && !strcmp(p.name, "Zero") && cal_is(OLD_M, OLD_STRENGTH));
        } else if (code == CUT_EXIT) {
            ++cuts;
            store_recover();
            int count = profile_list(l, PROFILES_MAX), named = 0;
            for (int i = 0; i < count; ++i) named += !strcasecmp(l[i].name, "zero");
            CHECK(count == 1 && named == 1);
            CHECK(profile_active(&p) && !strcasecmp(p.name, "zero") && cal_is(OLD_M, OLD_STRENGTH));
            CHECK(!renaming_left(app));
            CHECK(profile_rename(p.name, !strcmp(p.name, "zero") ? "Zero" : "zero", made, sizeof made) == 1);
            CHECK(profile_active(&p) && !strcasecmp(p.name, "zero") && cal_is(OLD_M, OLD_STRENGTH));
        } else
            CHECK(code == CUT_EXIT);
    }
    CHECK(done && cuts == 3);
}

/* profile "Zero" in use, with another before it by name, renamed "Zero Red", cut before each rename in
 * turn: it stays the one in use, under one name or the other */
static int op_rename(void *arg) { return profile_rename("Zero", "Zero Red", arg, 64) == 1; }
static void cut_rename(void) {
    char app[PATH_N], made[64];
    calib_t cal;
    prof_t used;
    make_cal(&cal, OLD_M, OLD_STRENGTH);
    int done = 0, cuts = 0;
    for (int cut = 1; cut <= 4 && !done; ++cut) {
        fresh_app(app, sizeof app);
        CHECK(profile_new("Aria", made, sizeof made) == 1 && profile_new("Zero", made, sizeof made) == 1);
        CHECK(calib_save(&cal, 1));
        int code = in_child(cut, op_rename, made);
        done = !code, cuts += code == CUT_EXIT;
        CHECK(done || code == CUT_EXIT);
        store_recover();
        CHECK(profile_active(&used) && !strncmp(used.name, "Zero", 4) && cal_is(OLD_M, OLD_STRENGTH));
        CHECK(!done || !strcmp(used.name, "Zero Red"));
    }
    CHECK(done && cuts == 2);
}

/* what the screen or the page says is done stays done when the power goes right after */
static void check_synced(void) {
    char app[PATH_N], made[64];
    double values[SLIDERS] = { 1 };
    calib_t cal, again;
    make_cal(&cal, OLD_M, OLD_STRENGTH), make_cal(&again, NEW_M, NEW_STRENGTH);
    fresh_app(app, sizeof app);
    CHECK(profile_new("Aria", made, sizeof made) == 1 && !unsynced);
    CHECK(tuning_save(values) && !unsynced);
    CHECK(calib_save(&cal, 1) && !unsynced);
    CHECK(calib_save(&again, 1) && !unsynced);
    CHECK(calib_discard(&again) && !unsynced);
    CHECK(calib_reset() == 1 && !unsynced);
    CHECK(profile_rename("Aria", "Aria 2", made, sizeof made) == 1 && !unsynced);
    CHECK(profile_rename("Aria 2", "ARIA 2", made, sizeof made) == 1 && !unsynced);
    CHECK(profile_new("Zero", made, sizeof made) == 1 && profile_use("ARIA 2") == 1 && !unsynced);
    CHECK(profile_delete("Zero") == 1 && !unsynced);
}

/* the store_recover cases that need no cut: an old-style .renaming, a .renaming-<name> for a name
 * taken, a calib.txt.next that isn't whole, nothing to recover, and no profiles folder */
static void check_recover_cases(void) {
    char app[PATH_N], path[2 * PATH_N], path2[2 * PATH_N], made[64], prof_txt[2 * PATH_N];
    char *before, *after, *again, *again2;
    calib_t c, d;
    make_cal(&c, NEW_M, NEW_STRENGTH);

    /* a folder left as the old .renaming: Recovered, its calibration with it */
    fresh_app(app, sizeof app);
    CHECK(profile_new("Zero", made, sizeof made) == 1 && calib_save(&c, 1));
    snprintf(path, sizeof path, "%s/profiles/Zero", app), snprintf(path2, sizeof path2, "%s/profiles/.renaming", app);
    CHECK(!rename(path, path2));
    store_recover();
    CHECK(listed("Recovered") && !listed("Zero") && !renaming_left(app));
    CHECK(calib_load_of("Recovered", &d) && d.have && d.strength == NEW_STRENGTH);

    /* .renaming-Zero while a Zero exists: "Zero 2" */
    fresh_app(app, sizeof app);
    CHECK(profile_new("Zero", made, sizeof made) == 1);
    CHECK(profile_new("Other", made, sizeof made) == 1 && calib_save(&c, 1));
    snprintf(path, sizeof path, "%s/profiles/Other", app), snprintf(path2, sizeof path2, "%s/profiles/.renaming-Zero", app);
    CHECK(!rename(path, path2));
    store_recover();
    CHECK(listed("Zero") && listed("Zero 2") && !listed("Other") && !renaming_left(app));
    CHECK(calib_load_of("Zero 2", &d) && d.have && d.strength == NEW_STRENGTH);

    /* a calib.txt.next that isn't whole, with no calib.txt: removed, nothing put in its place */
    fresh_app(app, sizeof app);
    CHECK(profile_new("Zero", made, sizeof made) == 1);
    snprintf(path, sizeof path, "%s/profiles/Zero/calib.txt", app), snprintf(path2, sizeof path2, "%s/profiles/Zero/calib.txt.next", app);
    CHECK(file_put(path2, "junk\n", 5, 0));
    store_recover();
    CHECK(access(path2, F_OK) != 0 && access(path, F_OK) != 0);

    /* a save cut while calib.txt.next itself was written: nothing of it stays */
    fresh_app(app, sizeof app);
    CHECK(profile_new("Zero", made, sizeof made) == 1 && calib_save(&c, 1));
    snprintf(path2, sizeof path2, "%s/profiles/Zero/calib.txt.next.new", app);
    CHECK(file_put(path2, "half", 4, 0));
    store_recover();
    CHECK(access(path2, F_OK) != 0 && calib_load(&d) && d.strength == NEW_STRENGTH);

    /* a card that fails on a new one's way into place, its third rename: the one in use stays in use, and
     * the next try goes through, Discard then bringing it back */
    make_cal(&d, OLD_M, OLD_STRENGTH);
    fresh_app(app, sizeof app);
    CHECK(profile_new("Zero", made, sizeof made) == 1 && calib_save(&d, 1));
    snprintf(path2, sizeof path2, "%s/profiles/Zero/calib.txt.next", app);
    calib_t fresh, now;
    make_cal(&fresh, NEW_M, NEW_STRENGTH);
    rename_fails = 3; /* calib.txt.next.new to .next, calib.txt to .1, then this */
    CHECK(!calib_save(&fresh, 1) && !rename_fails && !fresh.saved && !fresh.replaced);
    CHECK(calib_load(&now) && now.strength == OLD_STRENGTH && access(path2, F_OK) != 0);
    CHECK(calib_save(&fresh, 0) && calib_load(&now) && now.strength == NEW_STRENGTH);
    /* a Discard that the card refuses leaves both as they are, for another try */
    rename_fails = 1;
    CHECK(!calib_discard(&fresh) && !rename_fails && calib_load(&now) && now.strength == NEW_STRENGTH);
    CHECK(calib_discard(&fresh) && calib_load(&now) && now.strength == OLD_STRENGTH);
    /* one that fails to set the one in use aside, its second rename: not written over it */
    make_cal(&fresh, NEW_M, NEW_STRENGTH);
    rename_fails = 2;
    CHECK(!calib_save(&fresh, 1) && !rename_fails && calib_load(&now) && now.strength == OLD_STRENGTH);
    CHECK(calib_discard(&fresh) && calib_load(&now) && now.strength == OLD_STRENGTH);
    /* one that fails halfway and can't undo it either: Discard brings the one before back, for good */
    make_cal(&fresh, NEW_M, NEW_STRENGTH);
    rename_fails = 3, rename_more = 1;
    CHECK(!calib_save(&fresh, 1) && !rename_fails && !calib_load(&now));
    rename_fails = 1;
    CHECK(!calib_discard(&fresh) && !rename_fails);
    CHECK(calib_discard(&fresh) && calib_load(&now) && now.strength == OLD_STRENGTH);
    CHECK((store_recover(), calib_load(&now)) && now.strength == OLD_STRENGTH);
    /* a first calibration that fails so, discarded: none comes back at the next start */
    CHECK(calib_reset() == 1 && !calib_load(&now));
    make_cal(&fresh, NEW_M, NEW_STRENGTH);
    rename_fails = 3;
    CHECK(!calib_save(&fresh, 1) && !rename_fails && calib_discard(&fresh));
    CHECK((store_recover(), !calib_load(&now)));
    /* Reset: a card that refuses isn't a profile without one; and a save cut short doesn't bring one back */
    CHECK(calib_reset() == 0 && calib_save(&d, 1));
    rename_fails = 1;
    CHECK(calib_reset() == -1 && !rename_fails && calib_load(&now));
    CHECK(strstr(ask("Q2SPOT/1\n1\tuncal\n"), "\tPress again to reset"));
    rename_fails = 1;
    CHECK(strstr(ask("Q2SPOT/1\n1\tuncal\n"), "\terror\tCouldn't write to the card\t") && !rename_fails);
    CHECK(file_put(path2, "date=x\n", 7, 0) && calib_reset() == 1 && access(path2, F_OK) != 0);

    /* nothing to recover: the calibration, its one before and profile.txt are unchanged */
    fresh_app(app, sizeof app);
    CHECK(profile_new("Zero", made, sizeof made) == 1 && calib_save(&c, 1) && calib_save(&c, 0));
    snprintf(prof_txt, sizeof prof_txt, "%s/profile.txt", app);
    snprintf(path, sizeof path, "%s/profiles/Zero/calib.txt", app);
    before = file_get(path, 0), after = file_get(prof_txt, 0);
    CHECK(before && after);
    store_recover();
    again = file_get(path, 0), again2 = file_get(prof_txt, 0);
    CHECK(again && !strcmp(before, again) && again2 && !strcmp(after, again2));
    free(before), free(after), free(again), free(again2);

    /* no profiles folder: nothing made, not even a log line */
    fresh_app(app, sizeof app);
    store_recover();
    snprintf(path, sizeof path, "%s/profiles", app);
    CHECK(access(path, F_OK) != 0);
    snprintf(path, sizeof path, "%s/profile.txt", app);
    CHECK(access(path, F_OK) != 0);
    snprintf(path, sizeof path, "%s/ear-lab.log", app);
    CHECK(access(path, F_OK) != 0);
}

/* the entries in a folder, "." and ".." aside */
static int entries(const char *d) {
    DIR *x = opendir(d);
    int n = 0;
    for (struct dirent *de; x && (de = readdir(x));) n += strcmp(de->d_name, ".") && strcmp(de->d_name, "..");
    if (x) closedir(x);
    return n;
}

/* A name cut in unique() that ends at a space or dot is trimmed before " 2": a clean name, which
 * can be used, renamed and deleted. A folder on the card under such a name (the double space the
 * cut used to leave) is a profile too, and the names that aren't profiles' stay refused. */
static void check_unclean(void) {
    static const char BASE[] = "Moondrop Blessing 3 Dusk Spinfit tips L", OLD[] = "Moondrop Blessing 3 Dusk Spinfit tips  2";
    static const char *const KIND[] = { " ", ".", "\xc3\xa9" };
    static const char *const BAD[] = { "", ".", "..", "../profiles", "Default/", "Default/../Default", "Nope", ".renaming-Zero" };
    char app[PATH_N], path[3 * PATH_N], profs[2 * PATH_N], made[64], a[64], b[64], c[64], clean[PROFILE_NAME + 8];
    prof_t p;
    double v[SLIDERS], w[SLIDERS] = { 0 };

    /* (a) the name made twice: the second is "... tips 2", used, renamed, and another made the same way deleted */
    fresh_app(app, sizeof app);
    CHECK(profile_new("Default", made, sizeof made) == 1);
    CHECK(profile_new(BASE, a, sizeof a) == 1 && !strcmp(a, BASE));
    CHECK(profile_new(BASE, b, sizeof b) == 1 && !strcmp(b, "Moondrop Blessing 3 Dusk Spinfit tips 2"));
    CHECK(profile_use("Default") && profile_use(b) && profile_active(&p) && !strcmp(p.name, b));
    CHECK(profile_rename(b, "Dusk", made, sizeof made) == 1 && !strcmp(made, "Dusk") && profile_active(&p) && !strcmp(p.name, "Dusk"));
    CHECK(profile_new(BASE, c, sizeof c) == 1 && !strcmp(c, "Moondrop Blessing 3 Dusk Spinfit tips 2"));
    CHECK(profile_use("Default") && profile_delete(c) == 1);
    snprintf(path, sizeof path, "%s/profiles/%s", app, c);
    CHECK(access(path, F_OK) != 0);

    /* (b) names of 36 to 40 bytes with a space, a dot or a two-byte character near the cut, each made
     * 12 times in a fresh folder: each is clean, at most 40 bytes, unlike the others, and can be used */
    for (size_t len = 36; len <= 40; ++len)
        for (size_t at = 33; at <= 38; ++at)
            for (size_t k = 0; k < sizeof KIND / sizeof *KIND; ++k) {
                char base[64], names[12][64];
                size_t kl = strlen(KIND[k]);
                if (at + kl >= len) continue; /* a letter after it, so the name ends clean */
                memset(base, 'a', len), base[len] = 0;
                memcpy(base + at, KIND[k], kl);
                fresh_app(app, sizeof app);
                for (int i = 0; i < 12; ++i) {
                    CHECK(profile_new(base, names[i], sizeof names[i]) == 1);
                    CHECK(strlen(names[i]) <= PROFILE_NAME && profile_clean_name(names[i], clean, sizeof clean) && !strcmp(clean, names[i]));
                    CHECK(profile_use(names[i]) && profile_active(&p) && !strcmp(p.name, names[i]));
                    for (int j = 0; j < i; ++j) CHECK(strcasecmp(names[i], names[j]));
                }
            }

    /* (c) a folder on the card under the double-spaced name: its values load, it renames with them, and
     * another such folder deletes */
    fresh_app(app, sizeof app);
    CHECK(profile_new("Default", made, sizeof made) == 1);
    snprintf(path, sizeof path, "%s/profiles/%s", app, OLD);
    CHECK(!mkdir(path, 0755));
    CHECK(profile_use(OLD) && profile_active(&p) && !strcmp(p.name, OLD));
    w[1] = 3, w[SLIDERS - 1] = 2;
    CHECK(tuning_save(w));
    CHECK(profile_use("Default"));
    tuning_load(v);
    CHECK(v[1] == 0);
    CHECK(profile_use(OLD) && (tuning_load(v), v[1] == 3 && v[SLIDERS - 1] == 2));
    CHECK(profile_rename(OLD, "Dusk", made, sizeof made) == 1 && !strcmp(made, "Dusk") && profile_active(&p) && !strcmp(p.name, "Dusk"));
    CHECK((tuning_load(v), v[1] == 3 && v[SLIDERS - 1] == 2));
    snprintf(path, sizeof path, "%s/profiles/Moondrop Blessing 3 Dusk Spinfit tips  3", app);
    CHECK(!mkdir(path, 0755));
    CHECK(profile_delete("Moondrop Blessing 3 Dusk Spinfit tips  3") == 1 && access(path, F_OK) != 0);
    CHECK(profile_active(&p) && !strcmp(p.name, "Dusk"));

    /* (d) names that aren't a profile's are refused and the card is left as it was */
    fresh_app(app, sizeof app);
    CHECK(profile_new("Default", made, sizeof made) == 1 && profile_new("Zero", made, sizeof made) == 1);
    snprintf(profs, sizeof profs, "%s/profiles", app);
    snprintf(path, sizeof path, "%s/.renaming-Zero", profs);
    CHECK(!mkdir(path, 0755));
    CHECK(profile_use("Default"));
    int before_app = entries(app), before_profs = entries(profs);
    for (size_t i = 0; i < sizeof BAD / sizeof *BAD; ++i) {
        CHECK(!profile_use(BAD[i]));
        CHECK(!profile_rename(BAD[i], "Zz", made, sizeof made));
        CHECK(!profile_delete(BAD[i]));
    }
    CHECK(profile_active(&p) && !strcmp(p.name, "Default"));
    CHECK(entries(app) == before_app && entries(profs) == before_profs && access(path, F_OK) == 0);
    snprintf(path, sizeof path, "%s/Default", profs);
    CHECK(access(path, F_OK) == 0);
    paths_init(dir);
}

static void check_recover(void) {
    cut_save(1);
    cut_save(0);
    cut_case();
    cut_rename();
    check_synced();
    check_recover_cases();
    paths_init(dir);
}

/* ---- Attune's data brought in (import.c) ----------------------------------------------------- */

#define ATTUNE_PEQ "Filter 1: ON PK Fc 3000 Hz Gain -4 dB Q 2\n"

static void put_in(const char *folder, const char *file, const char *text) {
    char path[2 * PATH_N];
    snprintf(path, sizeof path, "%.500s/%s", folder, file);
    CHECK(file_put(path, text, strlen(text), 0));
}

static int holds(const char *folder, const char *file, const char *text) {
    char path[2 * PATH_N], *got;
    snprintf(path, sizeof path, "%.500s/%s", folder, file);
    got = file_get(path, 0);
    int same = got && !strcmp(got, text);
    free(got);
    return same;
}

static int there(const char *folder, const char *file) {
    char path[2 * PATH_N];
    snprintf(path, sizeof path, "%.500s/%s", folder, file);
    return !access(path, F_OK);
}

/* A card with Ear Lab's empty folder and Attune's: with two profiles (kind 2), an old one's single
 * files (1), or never used (0). */
static void attune_card(char *app, size_t n, char *from, size_t m, const char *folder, int kind) {
    char cmd[3 * PATH_N];
    fresh_app(app, n);
    snprintf(card_dir, sizeof card_dir, "%.200s/recover", dir);
    snprintf(from, m, "%s/%s", card_dir, folder);
    snprintf(cmd, sizeof cmd, "mkdir -p '%s'", from);
    if (kind == 2) snprintf(cmd, sizeof cmd, "mkdir -p '%s/profiles/Zero' '%s/profiles/My IEMs'", from, from);
    CHECK(!system(cmd));
    put_in(from, "attune.log", "not brought\n");
    if (kind == 2) {
        put_in(from, "profiles/Zero/tuning.txt", "air=2\n");
        put_in(from, "profiles/My IEMs/tuning.txt", "body=3\n");
        put_in(from, "profiles/My IEMs/calib.txt", "strength=60\nmatch3175=-6\n");
        put_in(from, "profiles/My IEMs/calib.txt.1", "strength=50\nmatch3175=-4\n");
        put_in(from, "profile.txt", "My IEMs\n");
        put_in(from, "preview.txt", "/card/a song.flac\n");
        put_in(from, "applied.txt", ATTUNE_PEQ);
    } else if (kind == 1) {
        put_in(from, "tuning.txt", "warmth=1\n");
        put_in(from, "calib.txt", "strength=70\nmatch3175=-5\n");
    }
}

static int all_brought(const char *app) {
    prof_t cur;
    return holds(app, "profiles/Zero/tuning.txt", "air=2\n") && holds(app, "profiles/My IEMs/tuning.txt", "body=3\n") &&
           holds(app, "profiles/My IEMs/calib.txt", "strength=60\nmatch3175=-6\n") &&
           holds(app, "profiles/My IEMs/calib.txt.1", "strength=50\nmatch3175=-4\n") &&
           holds(app, "preview.txt", "/card/a song.flac\n") && !there(app, "applied.txt") &&
           !there(app, "attune.log") && !there(app, ".attune-import") && profile_active(&cur) &&
           !strcmp(cur.name, "My IEMs");
}

static int op_import(void *arg) { return attune_import(); }

static int op_bring(void *arg) {
    int refused;
    return attune_bring(&refused) == 1 && !refused;
}

static void check_import(void) {
    static const char *const AT[] = { ".attune", ".q2/apps/attune" };
    char app[PATH_N], from[PATH_N], card_was[256];
    prof_t cur;
    snprintf(card_was, sizeof card_was, "%s", card_dir);
    for (int i = 0; i < 2; ++i) {
        attune_card(app, sizeof app, from, sizeof from, AT[i], 2);
        CHECK(attune_import() == 1 && all_brought(app));
        /* copied, not moved; and once only: what is changed or deleted since stays so */
        CHECK(holds(from, "profiles/Zero/tuning.txt", "air=2\n") && holds(from, "profile.txt", "My IEMs\n"));
        put_in(app, "profiles/My IEMs/tuning.txt", "body=-1\n");
        CHECK(profile_delete("Zero") && attune_import() == 1);
        CHECK(holds(app, "profiles/My IEMs/tuning.txt", "body=-1\n") && !there(app, "profiles/Zero"));

        attune_card(app, sizeof app, from, sizeof from, AT[i], 1); /* from before profiles */
        CHECK(attune_import() == 1 && holds(app, "profiles/Default/tuning.txt", "warmth=1\n"));
        CHECK(holds(app, "profiles/Default/calib.txt", "strength=70\nmatch3175=-5\n"));
        CHECK(profile_active(&cur) && !strcmp(cur.name, "Default"));

        attune_card(app, sizeof app, from, sizeof from, AT[i], 0); /* never used */
        CHECK(attune_import() == 1 && !there(app, "profiles") && !there(app, ".attune-import"));
    }
    fresh_app(app, sizeof app); /* no Attune */
    CHECK(attune_import() == 1 && !there(app, "profiles"));

    /* Ear Lab's own profiles already there: left alone */
    attune_card(app, sizeof app, from, sizeof from, AT[0], 2);
    CHECK(profile_active(&cur) && attune_import() == 1 && !there(app, "profiles/Zero"));

    /* a card that can't be written: nothing brought, the page says so and makes no profile, and the
     * next try brings everything */
    attune_card(app, sizeof app, from, sizeof from, AT[0], 2);
    put("q2-addon.caps", "playlist eq screen audio2 volume dim\n");
    CHECK(!chmod(app, 0555));
    if (access(app, W_OK)) { /* root writes there all the same */
        CHECK(strstr(ask("Q2SPOT/1\n1\ttune\n"), "Your Attune profiles aren't here yet\tCouldn't write to the card\t"));
        CHECK(strstr(reply, "list\ttune\tTry again\t") && !strstr(reply, "calibrate"));
        CHECK(strstr(ask("Q2SPOT/1\n1\tapply\n"), "\terror\t") && !there(app, "profiles"));
        CHECK(!attune_import());
    }
    CHECK(!chmod(app, 0755));
    CHECK(strstr(ask("Q2SPOT/1\n1\ttune\n"), "My IEMs") && all_brought(app));
    reset_eq();

    /* one that can't be read: not taken for an Attune without profiles, which would keep them out for good.
     * The page says so, and offers to go on without them */
    attune_card(app, sizeof app, from, sizeof from, AT[0], 2);
    char profs[PATH_N + 64];
    snprintf(profs, sizeof profs, "%s/profiles", from);
    CHECK(!chmod(profs, 0));
    if (access(profs, R_OK)) {
        CHECK(attune_import() < 0 && !there(app, "profiles") && !there(app, ".attune-import"));
        CHECK(strstr(ask("Q2SPOT/1\n1\ttune\n"), "Your Attune profiles aren't here yet\tCouldn't read them from the card\t"));
        CHECK(strstr(reply, "action\tfresh\t") && strstr(ask("Q2SPOT/1\n1\tapply\n"), "\terror\tCouldn't read"));
        CHECK(!chmod(profs, 0755) && strstr(ask("Q2SPOT/1\n1\tfresh\n"), "\tok\t") && all_brought(app)); /* readable after all */
        attune_card(app, sizeof app, from, sizeof from, AT[0], 2);
        CHECK(!chmod(profs, 0) && strstr(ask("Q2SPOT/1\n1\tfresh\n"), "\tok\t"));
        CHECK(strstr(ask("Q2SPOT/1\n1\ttune\n"), "list\tprofiles\tProfile\tDefault\t") && there(app, "profiles/Default"));
    }
    CHECK(!chmod(profs, 0755));

    /* a file of it that can't be read: the rest comes, and the page says how many didn't */
    attune_card(app, sizeof app, from, sizeof from, AT[0], 2);
    CHECK(attune_import() == 1 && !attune_left());
    attune_card(app, sizeof app, from, sizeof from, AT[0], 2);
    snprintf(profs, sizeof profs, "%s/profiles/Zero/tuning.txt", from);
    CHECK(!unlink(profs) && !mkdir(profs, 0755)); /* a folder in its place reads as damaged, for root too */
    CHECK(strstr(ask("Q2SPOT/1\n1\ttune\n"), "info\t\tSome Attune files are missing\t1 of Attune's files couldn't be read\t"));
    CHECK(there(app, "profiles/Zero") && !there(app, "profiles/Zero/tuning.txt") && holds(app, "profile.txt", "My IEMs\n"));
    CHECK(!rmdir(profs));
    snprintf(profs, sizeof profs, "%s/q2-ear-lab.attune-left", dir), unlink(profs);
    reset_eq();

    /* changed in Attune since, or new there: offered, and brought as profiles of their own */
    for (int i = 0; i < 2; ++i) {
        attune_card(app, sizeof app, from, sizeof from, AT[i], 2);
        CHECK(attune_import() == 1 && !attune_changed() && !strstr(ask("Q2SPOT/1\n1\tprofiles\n"), "bring"));
        CHECK(strstr(ask("Q2SPOT/1\n1\tbring\n"), "\terror\tNothing new in Attune"));
        put_in(app, "profiles/Zero/sliders.txt", "bass=5\n"); /* Ear Lab's own stay as they are */
        CHECK(!attune_changed());
        put_in(from, "profiles/Zero/tuning.txt", "air=3\n");
        put_in(from, "profiles/My IEMs/calib.txt", "strength=60\nmatch3175=-7\n");
        snprintf(profs, sizeof profs, "%s/profiles/Third", from);
        CHECK(!mkdir(profs, 0755) && attune_changed() == 2); /* an empty one is nothing to bring */
        put_in(from, "profiles/Third/tuning.txt", "air=1\n");
        CHECK(attune_changed() == 3);
        CHECK(strstr(ask("Q2SPOT/1\n1\tprofiles\n"), "action\tbring\tBring from Attune\t3 new or changed profiles to copy\t"));
        CHECK(strstr(ask("Q2SPOT/1\n1\tbring\n"), "\tok\t3 brought from Attune\t"));
        CHECK(holds(app, "profiles/Zero/tuning.txt", "air=2\n") && holds(app, "profiles/Zero/sliders.txt", "bass=5\n"));
        CHECK(holds(app, "profiles/Zero 2/tuning.txt", "air=3\n") && holds(app, "profiles/Third/tuning.txt", "air=1\n"));
        CHECK(holds(app, "profiles/My IEMs/calib.txt", "strength=60\nmatch3175=-6\n") && there(app, "profiles/Zero 2/sliders.txt"));
        CHECK(holds(app, "profiles/My IEMs 2/calib.txt", "strength=60\nmatch3175=-7\n") && !there(app, ".attune-import"));
        CHECK(profile_active(&cur) && !strcmp(cur.name, "My IEMs")); /* the one in use stays in use */
        /* once: deleted here, one doesn't come back */
        CHECK(!attune_changed() && profile_delete("Third") == 1 && !attune_changed());
        /* the card full of profiles: the rest is offered still */
        prof_t all[PROFILES_MAX];
        while (profile_list(all, PROFILES_MAX) < PROFILES_MAX - 1) CHECK(profile_new(0, 0, 0) == 1);
        put_in(from, "profiles/Zero/tuning.txt", "air=4\n"), put_in(from, "profiles/Third/tuning.txt", "air=4\n");
        put_in(from, "profiles/My IEMs/tuning.txt", "body=4\n");
        CHECK(strstr(ask("Q2SPOT/1\n1\tbring\n"), "\tok\t1 brought from Attune. 40 profiles at most\t") && attune_changed() == 2);
        CHECK(strstr(ask("Q2SPOT/1\n1\tbring\n"), "\terror\t40 profiles at most"));
    }
    /* one from before profiles too */
    attune_card(app, sizeof app, from, sizeof from, AT[0], 1);
    CHECK(attune_import() == 1 && !attune_changed());
    put_in(from, "tuning.txt", "warmth=2\n");
    CHECK(strstr(ask("Q2SPOT/1\n1\tbring\n"), "\tok\t1 brought") && holds(app, "profiles/Default 2/tuning.txt", "warmth=2\n"));
    CHECK(!attune_changed() && holds(app, "profiles/Default/tuning.txt", "warmth=1\n"));
    reset_eq();

    /* the EQ Attune applied last can differ from the sliders it saved, so it is the user's at the first Apply */
    attune_card(app, sizeof app, from, sizeof from, AT[0], 2);
    char saved[32];
    CHECK(attune_import() == 1 && peq_backup(ATTUNE_PEQ, saved, sizeof saved) && !strcmp(saved, "before_ear_lab.txt"));
    CHECK(holds(card_dir, "EQ/before_ear_lab.txt", ATTUNE_PEQ));

    /* the power cut at each rename, the last one the profiles folder's own */
    int cuts = 0, done = 0;
    for (int cut = 1; cut < 20 && !done; ++cut) {
        attune_card(app, sizeof app, from, sizeof from, AT[1], 2);
        int code = in_child(cut, op_import, 0);
        if (code == CUT_EXIT) {
            ++cuts;
            CHECK(!there(app, "profiles"));
            CHECK(attune_import() == 1);
        } else {
            CHECK(code == 0);
            done = 1;
        }
        CHECK(all_brought(app));
    }
    CHECK(done && cuts == 8); /* 6 files, the marks and the folder */

    /* and at any point of bringing a change: nothing of Ear Lab's is touched, nothing lost, and at most it is
     * brought twice */
    cuts = 0, done = 0;
    for (int at = 1; at < 40 && !done; ++at) {
        prof_t all[PROFILES_MAX];
        int refused;
        attune_card(app, sizeof app, from, sizeof from, AT[1], 2);
        CHECK(attune_import() == 1);
        put_in(from, "profiles/Zero/tuning.txt", "air=3\n");
        int code = in_child(at, op_bring, 0);
        CHECK(code == CUT_EXIT || code == 0);
        cuts += code == CUT_EXIT, done = !code;
        CHECK(holds(app, "profiles/Zero/tuning.txt", "air=2\n"));
        attune_bring(&refused);
        int count = profile_list(all, PROFILES_MAX);
        CHECK(!refused && !attune_changed() && all_brought(app) && holds(app, "profiles/Zero 2/tuning.txt", "air=3\n"));
        CHECK(count == 3 || (count == 4 && holds(app, "profiles/Zero 3/tuning.txt", "air=3\n")));
    }
    CHECK(done && cuts == 3); /* its file, its folder and the marks */
    snprintf(card_dir, sizeof card_dir, "%s", card_was);
    paths_init(dir);
}

/* Noise with real music's balance, as loud_change takes it: pink, falling off over 1 kHz and under 45 Hz */
static short *music_noise(int frames) {
    static float x[2 * 1024];
    short *lr = malloc(sizeof(short) * 2 * (size_t)frames);
    double k = tan(PI * 1000 / 48000), h = tan(PI * 45 / 48000), a0 = 1 + h * sqrt(2) + h * h;
    chain_t c = { .n = 2, .g = 1 };
    chain_mem_t mem;
    memset(&mem, 0, sizeof mem);
    c.c[0] = (coeff_t){ k / (1 + k), k / (1 + k), 0, (k - 1) / (1 + k), 0 };
    c.c[1] = (coeff_t){ 1 / a0, -2 / a0, 1 / a0, 2 * (h * h - 1) / a0, (1 - h * sqrt(2) + h * h) / a0 };
    pink_noise(lr, frames, -20, 7);
    for (int at = 0; at + 1024 <= frames; at += 1024) {
        for (int i = 0; i < 2048; ++i) x[i] = lr[2 * at + i] / 32768.0f;
        chain_run(&c, &mem, x, 1024);
        for (int i = 0; i < 2048; ++i) lr[2 * at + i] = (short)lrintf(x[i] * 32767);
    }
    return lr;
}

/* EQ preview off: flat, and as loud as the EQ, whatever makes it; and when the volume goes back */
static void check_fair_preview(void) {
    enum { FRAMES = 1024 * 480 };
    short *music = music_noise(FRAMES);
    double boost[SLIDERS] = { 0, 24 }, cut[SLIDERS] = { 0 }, both[SLIDERS] = { 15, 0, -20, 0, 30 },
           warm[SLIDERS] = { 40 }, cool[SLIDERS] = { -40 }, flat_v[SLIDERS] = { 0 };
    cut[6] = -40;
    calib_t none = { 0 }, cal;
    make_cal(&cal, NEW_M, 100);
    const struct { const calib_t *c; const double *v; } CASE[] = { { &none, boost }, { &none, cut }, { &cal, cut }, { &cal, both },
                 { &none, warm }, { &none, cool }, { &none, flat_v } };
    for (size_t i = 0; i < sizeof CASE / sizeof *CASE; ++i) {
        chain_t on, off;
        preset_t p = { 0 };
        double louder = profile_chain(CASE[i].c, CASE[i].v, 48000, 48000, &on);
        profile_bands(CASE[i].c, CASE[i].v, &p, 1);
        CHECK(on.n == p.n);
        fair_t fair;
        fair_begin(&fair), fair_guess(&fair, louder);
        off = (chain_t){ .n = 0, .g = fair_gain(&fair) };
        /* equally loud, and never turned up: the plain song can't clip */
        CHECK(NEAR(loudness(music, FRAMES, 48000, &on).lufs, loudness(music, FRAMES, 48000, &off).lufs, 0.3));
        CHECK(off.g <= 1 && off.g > 0);
        CHECK(CASE[i].v == flat_v ? off.g == 1 && on.g == 1 : 1);
        CHECK(CASE[i].v == warm ? off.g < 0.7 : 1); /* Warm turns nearly everything down */
        CHECK(NEAR(on.g, pow(10, preset_auto_preamp(&p, 48000) / 20), 1e-6));
        CHECK(CASE[i].v == boost ? on.g < 0.51 : 1);
        CHECK(CASE[i].c == &none && CASE[i].v == cut ? on.g == 1 : 1); /* only cuts: none needed */
    }
    /* a song that isn't like the guess's: a bass line with little above it. Heard for a while, it's as loud all
     * the same; and another EQ starts from its own guess, and gets there too. */
    double deep[SLIDERS] = { 0, 40 }, thin[SLIDERS] = { 0, -40 };
    chain_t eq[2];
    fair_t fair;
    double guess[2] = { profile_chain(&none, deep, 48000, 48000, &eq[0]), profile_chain(&none, thin, 48000, 48000, &eq[1]) };
    for (int i = 0; i < FRAMES; ++i)
        for (int ch = 0; ch < 2; ++ch) music[2 * i + ch] = (short)(8000 * sin(2 * PI * 55 * i / 48000) + music[2 * i + ch] / 20);
    fair_begin(&fair);
    for (int i = 0; i < 2; ++i) {
        static float dry[2048], wet[2048];
        chain_mem_t mem;
        memset(&mem, 0, sizeof mem), fair_guess(&fair, guess[i]);
        double plain = loudness(music, FRAMES, 48000, 0).lufs, with = loudness(music, FRAMES, 48000, &eq[i]).lufs;
        CHECK(NEAR(20 * log10(fair_gain(&fair)), fmin(0, guess[i]), 0.01) && fabs(guess[i] - (with - plain)) > 1.5);
        for (int at = 0; at + 1024 <= FRAMES / 2; at += 1024) {
            for (int k = 0; k < 2048; ++k) dry[k] = wet[k] = music[2 * at + k] / 32768.0f;
            chain_run(&eq[i], &mem, wet, 1024), fair_hear(&fair, dry, wet, 1024, 48000);
        }
        CHECK(NEAR(plain + 20 * log10(fair_gain(&fair)), fmin(plain, with), 0.5));
    }
    free(music);
    CHECK(volume_too_high(40, 50, 0) && !volume_too_high(40, 50, 1)); /* turned up: back, unless applied */
    CHECK(!volume_too_high(40, 30, 0) && !volume_too_high(40, 40, 0)); /* never raised */
    CHECK(!volume_too_high(-1, 50, 0) && !volume_too_high(40, -1, 0)); /* unknown */
}

/* ---- Attune's sliders put away (old_sliders.c) ---------------------------------------------- */

/* what the version before gave for these (its profile_text, recorded on 2026-12-27) */
#define OLD_T1 "tilt=1.5\nrumble=-6\nbody=3\nwarmth=-4\npresence=2.5\nedge=-0.5\nsibilance=-9\nair=4\n"
#define OLD_K1 "date=2026-12-13 01:00\nstrength=70\nmatch2000=-3\nmatch2520=-5\nmatch3175=-6\nmatch4000=-1\n" \
               "match5040=2\nmatch6350=4\nmatch8000=5\nmatch10079=-2\nmatch12699=-4\n"
static const char OLD_E1[] =
    "Filter 1: ON PK Fc 2520 Hz Gain -3.08 dB Q 1.4\nFilter 2: ON PK Fc 12699 Hz Gain -2.1 dB Q 4\n"
    "Filter 3: ON PK Fc 6350 Hz Gain 1.47 dB Q 2\nFilter 4: ON PK Fc 3175 Hz Gain -1.12 dB Q 4\n"
    "Filter 5: ON PK Fc 11314 Hz Gain -0.91 dB Q 4\nFilter 6: ON PK Fc 1682 Hz Gain -0.63 dB Q 2.8\n"
    "Filter 7: ON PK Fc 8000 Hz Gain 0.63 dB Q 4\nFilter 8: ON PK Fc 5040 Hz Gain 0.49 dB Q 4\n"
    "Filter 9: ON LSC Fc 1000 Hz Gain -1.5 dB Q 0.5\nFilter 10: ON HSC Fc 1000 Hz Gain 1.5 dB Q 0.5\n"
    "Filter 11: ON LSC Fc 60 Hz Gain -6 dB Q 0.7\nFilter 12: ON PK Fc 120 Hz Gain 3 dB Q 1\n"
    "Filter 13: ON PK Fc 300 Hz Gain -4 dB Q 1\nFilter 14: ON PK Fc 2000 Hz Gain 2.5 dB Q 1\n"
    "Filter 15: ON PK Fc 4000 Hz Gain -0.5 dB Q 1.4\nFilter 16: ON PK Fc 7000 Hz Gain -9 dB Q 3\n"
    "Filter 17: ON HSC Fc 10000 Hz Gain 4 dB Q 0.7\n";
#define OLD_T2 "tilt=-3\nsibilance=-4.5\n"
static const char OLD_E2[] = "Filter 1: ON LSC Fc 1000 Hz Gain 3 dB Q 0.5\nFilter 2: ON HSC Fc 1000 Hz Gain -3 dB Q 0.5\n"
                             "Filter 3: ON PK Fc 7000 Hz Gain -4.5 dB Q 3\n";

/* a card with four profiles: one set and calibrated, one named as another's old copy might be, one at
 * 0, and one that never had sliders */
static void old_card(char *app, size_t n) {
    char cmd[3 * PATH_N];
    fresh_app(app, n);
    snprintf(card_dir, sizeof card_dir, "%.200s/recover", dir);
    snprintf(cmd, sizeof cmd, "cd '%s' && mkdir -p profiles/Aria 'profiles/Aria (old)' profiles/Flat profiles/New", app);
    CHECK(!system(cmd));
    put_in(app, "profile.txt", "Aria\n");
    put_in(app, "profiles/Aria/tuning.txt", OLD_T1), put_in(app, "profiles/Aria/calib.txt", OLD_K1);
    put_in(app, "profiles/Aria (old)/tuning.txt", OLD_T2);
    put_in(app, "profiles/Flat/tuning.txt", "tilt=0\nair=0\n");
}

static int all_kept(const char *app) {
    double v[SLIDERS];
    int ok = holds(card_dir, "EQ/Ear Lab old - Aria.txt", OLD_E1) && holds(card_dir, "EQ/Ear Lab old - Aria (old).txt", OLD_E2) &&
             !there(card_dir, "EQ/Ear Lab old - Flat.txt") && !there(card_dir, "EQ/Ear Lab old - New.txt") &&
             holds(app, "profiles/Aria/tuning.txt", OLD_T1) && holds(app, "profiles/Aria/calib.txt", OLD_K1) &&
             there(app, "profiles/Aria/sliders.txt") && there(app, "profiles/Flat/sliders.txt") && !there(app, "profiles/New/sliders.txt");
    return ok && (tuning_load(v), all_zero(v)) && tuning_new();
}

static int op_old(void *arg) { return old_sliders_save(); }

static void check_old_sliders(void) {
    char app[PATH_N], from[PATH_N], card_was[256], eq[PATH_N + 8], cmd[4 * PATH_N];
    double v[SLIDERS];
    snprintf(card_was, sizeof card_was, "%s", card_dir);
    old_card(app, sizeof app);
    CHECK(!tuning_new() && (tuning_load(v), all_zero(v))); /* before: 0, no mark */
    CHECK(old_sliders_save() == 1 && all_kept(app));
    /* once only: the user's new values and a changed copy stay */
    put_in(card_dir, "EQ/Ear Lab old - Aria.txt", "mine\n");
    v[1] = 7;
    CHECK(tuning_save(v) && !tuning_new() && old_sliders_save() == 1);
    CHECK(holds(card_dir, "EQ/Ear Lab old - Aria.txt", "mine\n") && (tuning_load(v), v[1] == 7));
    /* the same profile brought from Attune again: its copy never goes over that one, nor is made twice */
    static const char *const COPY[] = { "EQ/Ear Lab old - Aria.txt", "EQ/Ear Lab old - Aria 2.txt", "EQ/Ear Lab old - Aria 3.txt" };
    char done_file[PATH_N + 32];
    snprintf(done_file, sizeof done_file, "%s/profiles/Aria/sliders.txt", app);
    for (int i = 0; i < 2; ++i) {
        CHECK(!unlink(done_file) && old_sliders_save() == 1 && there(app, "profiles/Aria/sliders.txt"));
        CHECK(holds(card_dir, COPY[0], "mine\n") && holds(card_dir, COPY[1], OLD_E1) && !there(card_dir, COPY[2]));
    }
    put_in(app, "profiles/Aria/tuning.txt", OLD_T2 "body=2\n"); /* changed in Attune since */
    CHECK(!unlink(done_file) && old_sliders_save() == 1 && there(card_dir, COPY[2]));
    CHECK(holds(card_dir, COPY[0], "mine\n") && holds(card_dir, COPY[1], OLD_E1) && !holds(card_dir, COPY[2], OLD_E1));
    put_in(app, "profiles/Aria/tuning.txt", OLD_T1);
    CHECK(tuning_save(v));
    /* renamed and deleted like any other, the folder left empty */
    char made[64];
    CHECK(profile_rename("Aria", "Aria 2", made, sizeof made) == 1 && !tuning_new() && (tuning_load(v), v[1] == 7));
    CHECK(profile_delete("Aria 2") && !there(app, "profiles/Aria 2"));

    /* the page says it until Sliders has been opened (which saves), and only for a profile that had any */
    old_card(app, sizeof app);
    put("q2-addon.caps", "playlist eq screen audio2 volume dim\n");
    CHECK(strstr(ask("Q2SPOT/1\n1\ttune\n"), "New sliders, starting at 0\tYour old sound is in the EQ folder\t") && all_kept(app));
    CHECK(strstr(ask("Q2SPOT/1\n1\ttune\n"), "New sliders, starting at 0\t"));
    CHECK(profile_use("Flat") && !strstr(ask("Q2SPOT/1\n1\ttune\n"), "New sliders"));
    CHECK(profile_use("New") && !strstr(ask("Q2SPOT/1\n1\ttune\n"), "New sliders"));
    CHECK(profile_use("Aria") && (tuning_load(v), tuning_save(v)) && !strstr(ask("Q2SPOT/1\n1\ttune\n"), "New sliders"));

    /* the EQ folder can't be written: nothing marked done, the page says so, and it is done later */
    old_card(app, sizeof app);
    snprintf(eq, sizeof eq, "%s/EQ", card_dir);
    CHECK(!mkdir(eq, 0555));
    if (access(eq, W_OK)) {
        CHECK(!old_sliders_save() && !there(app, "profiles/Aria/sliders.txt") && there(app, "profiles/Flat/sliders.txt"));
        CHECK(strstr(ask("Q2SPOT/1\n1\ttune\n"), "Old sliders not backed up yet\tCouldn't write to the card\t"));
        /* Sliders used meanwhile: its values are kept, the copy still owed and the page still says so */
        memset(v, 0, sizeof v), v[1] = 7;
        CHECK(tuning_save(v) && tuning_save(v) && (tuning_load(v), v[1] == 7) && !tuning_new());
        CHECK(!old_sliders_save() && strstr(ask("Q2SPOT/1\n1\ttune\n"), "Old sliders not backed up yet\t"));
        CHECK(!chmod(eq, 0755) && old_sliders_save() == 1 && holds(card_dir, "EQ/Ear Lab old - Aria.txt", OLD_E1));
        CHECK((tuning_load(v), v[1] == 7) && !strstr(ask("Q2SPOT/1\n1\ttune\n"), "Old sliders"));
        /* the calibration changed meanwhile, or made or reset: the copy has the one the old sound had */
        old_card(app, sizeof app);
        CHECK(!mkdir(eq, 0555) && !old_sliders_save());
        calib_t cal;
        CHECK(calib_load(&cal) && (cal.strength = 10, calib_save(&cal, 0)) && calib_reset() == 1 && !calib_load(&cal));
        make_cal(&cal, NEW_M, NEW_STRENGTH);
        CHECK(profile_use("Aria (old)") == 1 && calib_save(&cal, 1) && !old_sliders_save());
        CHECK(!chmod(eq, 0755) && old_sliders_save() == 1 && holds(card_dir, "EQ/Ear Lab old - Aria.txt", OLD_E1));
        CHECK(holds(card_dir, "EQ/Ear Lab old - Aria (old).txt", OLD_E2) && calib_load(&cal) && cal.strength == NEW_STRENGTH);
        CHECK(!there(app, "profiles/Aria/calib_old.txt") && !there(app, "profiles/Aria (old)/calib_old.txt"));
        /* what can't be kept isn't changed; and the file goes with its profile */
        old_card(app, sizeof app);
        CHECK(!mkdir(eq, 0555) && !old_sliders_save());
        rename_fails = 1;
        CHECK(calib_reset() == -1 && !rename_fails && calib_load(&cal));
        CHECK(calib_reset() == 1 && there(app, "profiles/Aria/calib_old.txt") && profile_delete("Aria") == 1);
        old_card(app, sizeof app);
        CHECK(!mkdir(eq, 0555) && !old_sliders_save());
    }
    CHECK(!chmod(eq, 0755) && old_sliders_save() == 1 && all_kept(app));
    /* a damaged file: what can be read of it */
    old_card(app, sizeof app);
    put_in(app, "profiles/Aria (old)/tuning.txt", "junk\ntilt=-99\n=3\nsibilance=-4.6\nbody");
    CHECK(old_sliders_save() == 1 && all_kept(app));

    /* one that can't be read: nothing to copy, and the page doesn't go on about it */
    old_card(app, sizeof app);
    snprintf(cmd, sizeof cmd, "chmod 0 '%s/profiles/Aria/tuning.txt'", app);
    CHECK(!system(cmd));
    if (getuid()) CHECK(old_sliders_save() == 1 && !strstr(ask("Q2SPOT/1\n1\ttune\n"), "Old sliders"));

    /* the power cut at each rename: the next start does the rest */
    int cuts = 0, done = 0;
    for (int cut = 1; cut < 12 && !done; ++cut) {
        old_card(app, sizeof app);
        int code = in_child(cut, op_old, 0);
        if (code == CUT_EXIT) {
            ++cuts;
            CHECK(old_sliders_save() == 1);
        } else {
            CHECK(code == 0);
            done = 1;
        }
        CHECK(all_kept(app));
    }
    CHECK(done && cuts == 5); /* two copies and three sliders.txt */

    /* straight from Attune: in .q2/apps, in the card's root, and in both, when the first is the live one */
    for (int i = 0; i < 3; ++i) {
        attune_card(app, sizeof app, from, sizeof from, i ? ".attune" : ".q2/apps/attune", 2);
        if (i == 2) {
            snprintf(cmd, sizeof cmd, "mkdir -p '%s/.q2/apps' && cp -r '%s' '%s/.q2/apps/attune'", card_dir, from, card_dir);
            CHECK(!system(cmd));
            put_in(from, "profiles/My IEMs/tuning.txt", "body=-6\n"); /* the root's: left behind by Q2 Pod */
        }
        CHECK(strstr(ask("Q2SPOT/1\n1\ttune\n"), "New sliders, starting at 0\t") && all_brought(app));
        char *kept = 0, file[PATH_N + 64];
        snprintf(file, sizeof file, "%s/EQ/Ear Lab old - My IEMs.txt", card_dir);
        CHECK((kept = file_get(file, 0)) && strstr(kept, "PK Fc 120 Hz Gain 3 dB Q 1\n") && pod_accepts(kept));
        free(kept);
    }
    reset_eq();
    snprintf(card_dir, sizeof card_dir, "%s", card_was);
    paths_init(dir);
}

int main(void) {
    snprintf(dir, sizeof dir, "/tmp/ear-lab-check.XXXXXX");
    if (!mkdtemp(dir)) return perror("mkdtemp"), 1;
    setenv("EARLAB_TMP", dir, 1);
    strcat(strcpy(card_dir, dir), "/card");
    paths_init(dir);
    check_caps();
    check_requests();
    check_menu();
    check_log();
    check_socket();
    check_idle();
    check_handover();
    check_songs();
    check_biquads();
    check_sliders();
    check_chain();
    check_signals();
    check_phases();
    check_session();
    check_fit();
    check_kweight();
    check_loudness();
    check_match();
    check_ab_block();
    check_stair();
    check_bands();
    check_history();
    check_material();
    check_modes();
    check_words();
    check_fix();
    check_page2();
    check_app_folder(".ear-lab");
    check_app_folder(".q2/apps/ear-lab");
    check_results();
    check_rest();
    check_help();
    check_catch();
    check_pcm_write();
    check_choice_step();
    check_fix_ctl();
    check_theme();
    check_fair_preview();
    check_tune_page();
    check_answers();
    check_store();
    check_page_tuning();
    check_edited();
    check_calib_store();
    check_preview_song(".ear-lab");
    check_preview_song(".q2/apps/ear-lab");
    check_profiles();
    check_leave(".ear-lab");
    check_leave(".q2/apps/ear-lab");
    check_eq_keep();
    check_recover();
    check_import();
    check_old_sliders();
    check_unclean();
    check_player_pause();
    if (!fails) {
        char cmd[PATH_N];
        snprintf(cmd, sizeof cmd, "rm -rf '%s'", dir);
        if (system(cmd)) fprintf(stderr, "couldn't remove %s\n", dir);
    }
    printf("%d checks, %d failed\n", checks, fails);
    return !!fails;
}
