/* make check: Ear Lab's host checks, under ASan and UBSan. The page, log, socket, idle and
 * handover checks are adapted from q2-attune v1.2.0's tests/check.c. */
#include "ab.h"
#include "bands.h"
#include "earlab.h"
#include "fix.h"
#include "help.h"
#include "history.h"
#include "loud.h"
#include "results.h"
#include "run.h"
#include "modes.h"
#include "pcmwrite.h"
#include "words.h"
#include "screen.h"
#include "sound.h"
#include <errno.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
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

static const char *ask(const char *req) {
    size_t n = serve_reply(req, strlen(req), reply);
    reply[n] = 0;
    return reply;
}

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

static void check_menu(void) {
    put("q2-addon.caps", "screen audio2");
    ask("Q2SPOT/1\n4\tmenu\n");
    CHECK(strstr(reply, "info\t\tNeeds a newer Q2 Pod\t") && !strstr(reply, "screen\tlisten"));
    put("q2-addon.caps", "screen audio2 volume player");
    ask("Q2SPOT/1\n5\tmenu\n");
    CHECK(!strncmp(reply, "Q2SPOT/1\n5\tok\t\t\n", 16) && strstr(reply, "screen\tlisten\tA/B check\t") &&
          strstr(reply, "list\tabout\tAbout\t") && !strstr(reply, "Needs a newer"));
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
    CHECK(sound_take());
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
    CHECK(st.done == STAIR_FLOOR && st.level == 3);
    stair_init(&st, &r);
    while (!st.done) stair_answer(&st, 0);
    CHECK(st.done == STAIR_CAP && st.level == 12 && stair_threshold(&st) < 0);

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
    ask("Q2SPOT/1\n40\tmenu\n");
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
    ask("Q2SPOT/1\n45\tmenu\n");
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
#undef AT
    unsetenv("EARLAB_CLOCK_S");
}

static void check_page2(void) {
    put("q2-addon.caps", "screen audio2 volume player pages");
    ask("Q2SPOT/1\n20\tmenu\n");
    CHECK(strstr(reply, "list\tmaterial\tSound source\t") && strstr(reply, "screen\ttrain\tPeak or dip?\t") &&
          strstr(reply, "\tpeakdip\t\n") && strstr(reply, "list\tpeaks\tFind the peak\t") &&
          strstr(reply, "screen\tfixit\t" FIXIT_TITLE "\t") && strstr(reply, "screen\tlisten\tHear a graph\t") &&
          strstr(reply, "\tgraph\t\n"));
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
    material_get(&m);
    CHECK(m.kind == MAT_FOLDER);
    snprintf(req, sizeof req, "status=paused\npath=%s/top.flac\ntitle=Top\n", card_dir);
    put("q2-player", req);
    CHECK(playing_song(path, sizeof path, title, sizeof title) && !strcmp(title, "Top"));
    put("q2-player", "status=paused\npath=/etc/top.flac\ntitle=Top\n"); /* not the card's */
    CHECK(!playing_song(path, sizeof path, title, sizeof title));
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
    int ok = theme_contrast(TEXT, BG) >= 7 && theme_contrast(TEXT, SEL) >= 7 && theme_contrast(TEXT, BOX) >= 7 &&
             theme_contrast(HINT, BG) >= fmin(10, theme_contrast(TEXT, BG)) && theme_contrast(HINT, BOX) >= 7 &&
             theme_contrast(HINT, SEL) >= 7 && theme_contrast(DIM, BG) >= 7 && theme_contrast(DIM, SEL) >= 7 &&
             theme_contrast(ACCENT, BG) >= 3 &&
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
        for (int k = 0; k < HELP[i].n; ++k) /* eight lines of about 30 characters on the screen */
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
    ask("Q2SPOT/1\n50\tmenu\n");
    CHECK(strstr(reply, "list\thowto\tHow it works\t"));
    ask("Q2SPOT/1\n51\thowto\n");
    CHECK(strstr(reply, "screen\thelp\tGetting started\t") && strstr(reply, "\tintro\t") && strstr(reply, "\tfixit\t") &&
          strstr(reply, "\tlisten\t"));
    ask("Q2SPOT/1\n52\tabout\n");
    CHECK(strstr(reply, "info\t\tListening level\t"));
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
    if (!fails) {
        char cmd[PATH_N];
        snprintf(cmd, sizeof cmd, "rm -rf '%s'", dir);
        if (system(cmd)) fprintf(stderr, "couldn't remove %s\n", dir);
    }
    printf("%d checks, %d failed\n", checks, fails);
    return !!fails;
}
