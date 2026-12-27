/* Adapted from q2-attune v1.2.1 (src/calib.c). */
/* Calibrate's signals, session and fit (calib.h). */
#include "calib.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define PI 3.14159265358979323846

const double CAL_FC[CAL_BANDS] = { 2000.0, 2519.84, 3174.80, 4000.0, 5039.68,
                                   6349.60, 8000.0, 10079.37, 12699.21 };
const char *const CAL_NAME[CAL_BANDS] = { "2 kHz", "2.5 kHz", "3.15 kHz", "4 kHz", "5 kHz",
                                          "6.3 kHz", "8 kHz", "10 kHz", "12.5 kHz" };

static unsigned rng(unsigned *seed) { /* xorshift32 */
    unsigned x = *seed ? *seed : 0x9e3779b9u;
    x ^= x << 13, x ^= x >> 17, x ^= x << 5;
    return *seed = x;
}

/* ---- The signals --------------------------------------------------------------------------- */

float *tone_burst(double fc) {
    float *burst = malloc(sizeof(float) * BURST);
    if (!burst) return 0;
    /* the narrow band of noise: white noise of a fixed seed through a band-pass at fc (RBJ, 0 dB
     * at its peak), run in a while first so it starts settled */
    double omega = 2 * PI * fc / TONE_RATE, al = sin(omega) / (2 * TONE_NOISE_Q), a0 = 1 + al;
    double b0 = al / a0, b2 = -al / a0, a1 = -2 * cos(omega) / a0, a2 = (1 - al) / a0;
    double x1 = 0, x2 = 0, y1 = 0, y2 = 0, ph = 0, sn = 0, ss = 0;
    unsigned seed = (unsigned)fc * 2654435761u | 1;
    static double noise[BURST];
    for (int i = -TONE_RATE / 10; i < BURST; ++i) {
        double white = (rng(&seed) >> 8) / 8388608.0 - 1, band = b0 * white + b2 * x2 - a1 * y1 - a2 * y2;
        x2 = x1, x1 = white, y2 = y1, y1 = band;
        if (i >= 0) noise[i] = band, sn += band * band;
    }
    double sd = sqrt(sn / BURST + 1e-30), nk = TONE_NOISE / sd * M_SQRT1_2; /* against the sine's RMS */
    for (int i = 0; i < BURST; ++i) {
        double hz = fc * (1 + TONE_WOBBLE * sin(2 * PI * TONE_WOBBLE_HZ * i / TONE_RATE));
        ph = fmod(ph + 2 * PI * hz / TONE_RATE, 2 * PI);
        /* the noise's rare spikes rounded off past 2.5 times its RMS, so the peak stays low */
        burst[i] = (float)(sin(ph) + nk * 2.5 * sd * tanh(noise[i] / (2.5 * sd)));
        if (i >= RAMP && i < BURST - RAMP) ss += (double)burst[i] * burst[i];
    }
    double gain = 1 / sqrt(ss / (BURST - 2 * RAMP)); /* unit RMS between the ramps */
    for (int i = 0; i < BURST; ++i) {
        int edge = i < RAMP ? i : BURST - 1 - i < RAMP ? BURST - 1 - i : RAMP;
        burst[i] = (float)(burst[i] * gain * (edge < RAMP ? 0.5 - 0.5 * cos(PI * edge / RAMP) : 1));
    }
    return burst;
}

/* the next sample of what plays */
static float tone_next(tones_t *tones, float ref) {
    int at = tones->at, test = at - (BURST + GAP);
    float sample = 0;
    if (tones->playing == T_NONE) return 0;
    if (at < BURST) {
        const float *first = tones->vs > 0 && tones->vs <= CAL_BANDS ? tones->test[tones->vs - 1] : tones->ref;
        sample = first ? first[at] * ref : 0;
    } else if (tones->playing == T_PAIR && test >= 0 && test < BURST && tones->cur >= 0 &&
               tones->cur < CAL_BANDS && tones->test[tones->cur])
        sample = tones->test[tones->cur][test] * tones->g;
    if (++tones->at >= (tones->playing == T_REF ? BURST : PAIR_LEN)) tones->playing = T_NONE, tones->at = 0;
    return sample > PEAK_MAX ? PEAK_MAX : sample < -PEAK_MAX ? -PEAK_MAX : sample;
}

void tones_fill(tones_t *tones, float *lr, int frames) {
    const float ref = (float)pow(10, REF_DBFS / 20);
    /* the ask first, once: one made between the reads would be dropped with the quiet before it, and what
     * it needs is set before it is raised */
    unsigned req = __atomic_load_n(&tones->req, __ATOMIC_ACQUIRE);
    int quiet = tones->quiet, ask = req != tones->seen, i = 0;
    /* what still plays fades out first: cut off, it would tick */
    if ((quiet || ask) && tones->playing != T_NONE)
        for (int fade = frames < CUT ? frames : CUT; i < fade; ++i)
            lr[2 * i] = lr[2 * i + 1] = tone_next(tones, ref) * (float)(fade - 1 - i) / (float)fade;
    if (quiet) tones->seen = req, tones->playing = T_NONE;
    else if (ask) { /* from the start */
        tones->seen = req, tones->playing = tones->kind, tones->at = 0, tones->cur = tones->band;
        tones->vs = tones->kind == T_PAIR ? tones->against : 0;
        tones->g = ref * powf(10, tones->level / 20);
    }
    for (; i < frames; ++i) lr[2 * i] = lr[2 * i + 1] = tone_next(tones, ref);
}

int tones_phase(int kind, long long ms, int *next) {
    static const int END[] = { 0, BURST, BURST + GAP, PAIR_LEN }; /* each phase's, in frames */
    int last = kind == T_PAIR ? P_TEST : kind == T_REF ? P_REF : -1;
    for (int phase = P_BEFORE; phase <= last; ++phase) {
        int end = END[phase] * 1000ll / TONE_RATE;
        if (ms < end) return *next = (int)(end - ms), phase;
    }
    return *next = -1, P_OVER;
}

/* ---- The session --------------------------------------------------------------------------- */

const cmp_t CAL_CMP[CAL_CMPS] = {
    { 0, -1, 1 }, /* 2 kHz against 1 kHz: an octave */
    { 1, 0, 1 },  { 2, 1, 1 }, { 3, 2, 1 }, { 4, 3, 1 }, { 5, 4, 1 },
    { 6, 5, 1 },  { 7, 6, 1 }, { 8, 7, 1 }, /* neighbours */
    { 3, -1, 0.5 }, { 6, -1, 0.5 }, { 7, -1, 0.5 }, /* 4, 8 and 10 kHz against 1 kHz */
};

static void next_cmp(session_t *session) {
    int left[CAL_CMPS], count = 0, other = 0;
    for (int i = 0; i < CAL_CMPS; ++i)
        if (!session->c[i].done) left[count++] = i, other += i != session->cur;
    if (!count) return;
    int pick;
    do pick = left[rng(&session->seed) % (unsigned)count];
    while (other && pick == session->cur); /* never the same twice running, while there is another */
    session->cur = pick;
}

#define NONE 2 /* edges_t.last: nothing asked of this edge yet */

void session_init(session_t *session, unsigned seed) {
    memset(session, 0, sizeof *session);
    session->seed = seed ? seed : 1;
    for (int i = 0; i < CAL_CMPS; ++i) {
        edges_t *edges = &session->c[i];
        edges->side = rng(&session->seed) % 2 ? 1 : -1; /* which edge first, and a dB either way: no pattern to learn */
        edges->level = edges->side * CAL_START + (int)(rng(&session->seed) % 3) - 1;
        edges->last = NONE, edges->same = NAN;
    }
    session->cur = -1;
    next_cmp(session);
}

static double in_range(double level) { return fmax(CAL_MIN, fmin(CAL_MAX, level)); }

static void settle(edges_t *edges, double match) { edges->match = match, edges->done = 1; }

/* the edge being sought lies at edge, or wasn't found (missed): the other one next, or the match */
static void edge_found(edges_t *edges, double edge, int missed) {
    if (edges->stage) {
        /* with one edge alone, the range's end stands for the other */
        settle(edges, edges->missed && missed ? NAN : (edges->first + edge) / 2);
        return;
    }
    edges->first = edge, edges->missed = missed, edges->stage = 1, edges->side = -edges->side, edges->last = NONE;
    /* from clearly past it again; further out when even the range's end wasn't clear */
    edges->level = in_range(missed ? edges->side * CAL_LOST : edges->same + edges->side * CAL_START);
}

/* a: +1 the test was louder, -1 quieter, 0 the same */
static void edges_answer(edges_t *edges, int answer) {
    ++edges->trials, edges->quiets += answer < 0;
    if (edges->quiets == edges->trials && edges->level >= CAL_LOST) { /* never anything but quieter */
        edges->lost = 1, settle(edges, edges->level);
        return;
    }
    if (edges->stage == 2) { /* halfway between a louder level and a quieter one, CAL_STEP apart */
        settle(edges, edges->level - answer * CAL_STEP / 4);
        return;
    }
    int past = answer == edges->side, turned = edges->last != NONE && past != (edges->last == edges->side);
    double at = edges->level, mid = (at + edges->prev) / 2;
    if (!answer && !edges->stage && !((edges->same - at) * edges->side <= 0)) edges->same = at; /* NAN at first */
    if (turned) {
        if (!edges->stage && (past ? edges->last : answer) == -edges->side) /* louder to quieter in one move */
            edges->stage = 2, edges->level = mid;
        else
            edge_found(edges, mid, 0);
        return;
    }
    edges->last = answer, edges->prev = at;
    edges->level = in_range(at + (past ? -edges->side : edges->side) * CAL_STEP); /* in while clear, out till it is */
    if (edges->level == at) { /* the range's end */
        if (past || answer) settle(edges, at); /* louder, or quieter, all the way */
        else edge_found(edges, at, 1);
    } else if (edges->stage && past && (edges->level - edges->same) * edges->side <= 0)
        edge_found(edges, (at + edges->same) / 2, 0); /* the next level in is known: past neither edge */
}

int session_answer(session_t *session, int ans) {
    if (session->cur < 0 || session->c[session->cur].done) return 1;
    edges_answer(&session->c[session->cur], ans == ANS_LOUDER ? 1 : ans == ANS_QUIETER ? -1 : 0);
    ++session->answers;
    for (int i = 0; i < CAL_CMPS; ++i)
        if (!session->c[i].done) return next_cmp(session), 0;
    return 1;
}

double session_diff(const session_t *session, int pair) { return session->c[pair].match; }

double session_progress(const session_t *session) {
    double progress = 0;
    for (int i = 0; i < CAL_CMPS; ++i) {
        const edges_t *edges = &session->c[i];
        progress += edges->done ? 1 : fmin(0.9, edges->trials / 5.0); /* about 5 answers each */
    }
    return progress / CAL_CMPS;
}

unsigned session_unheard(const session_t *session) {
    unsigned lost = 0, judged = 0;
    for (int pair = 0; pair < CAL_CMPS; ++pair) {
        if (session->c[pair].lost) lost |= 1u << CAL_CMP[pair].test;
        if (!isnan(session->c[pair].match)) judged |= 1u << CAL_CMP[pair].test;
    }
    unsigned unheard = lost | (~judged & ((1u << CAL_BANDS) - 1));
    /* a band nothing links to 1 kHz any more, not directly nor through others, has nothing left to say how loud
     * it is either: 12.5 kHz, compared with 10 kHz alone, or neighbours known only against each other */
    const unsigned ref = 1u << CAL_BANDS;
    unsigned linked = ref;
    for (int round = 0; round < CAL_BANDS; ++round) /* each at least one step further along */
        for (int pair = 0; pair < CAL_CMPS; ++pair) {
            int against = CAL_CMP[pair].against;
            unsigned both = 1u << CAL_CMP[pair].test | (against < 0 ? ref : 1u << against);
            if (!isnan(session->c[pair].match) && !(both & unheard) && both & linked) linked |= both;
        }
    return unheard | (~linked & (ref - 1));
}

void session_solve(const double *diffs, unsigned unheard, double match[CAL_BANDS]) {
    /* each comparison says match[test] - match[against] = its diff (1 kHz's match is 0): the normal
     * equations A'WA match = A'W diffs, in rows, solved by Gaussian elimination with partial pivoting */
    double rows[CAL_BANDS][CAL_BANDS + 1] = { { 0 } };
    for (int pair = 0; pair < CAL_CMPS; ++pair) {
        int test = CAL_CMP[pair].test, against = CAL_CMP[pair].against;
        double weight = CAL_CMP[pair].weight;
        if (isnan(diffs[pair]) || unheard >> test & 1 || (against >= 0 && unheard >> against & 1)) continue;
        rows[test][test] += weight, rows[test][CAL_BANDS] += weight * diffs[pair];
        if (against >= 0)
            rows[against][against] += weight, rows[test][against] -= weight, rows[against][test] -= weight,
                rows[against][CAL_BANDS] -= weight * diffs[pair];
    }
    for (int k = 0; k < CAL_BANDS && unheard; ++k) {
        if (unheard >> k & 1) rows[k][k] = 1, rows[k][CAL_BANDS] = 0; /* left at 0, tied to nothing */
        /* a band cut off from 1 kHz by an unheard one (a link of the chain gone, no anchor its
         * side) is held near 0 rather than left free */
        else rows[k][k] += 1e-6;
    }
    for (int k = 0; k < CAL_BANDS; ++k) {
        int piv = k;
        for (int i = k + 1; i < CAL_BANDS; ++i)
            if (fabs(rows[i][k]) > fabs(rows[piv][k])) piv = i;
        for (int j = 0; j <= CAL_BANDS; ++j) {
            double swap = rows[k][j];
            rows[k][j] = rows[piv][j], rows[piv][j] = swap;
        }
        for (int i = k + 1; i < CAL_BANDS; ++i) {
            double factor = rows[i][k] / rows[k][k];
            for (int j = k; j <= CAL_BANDS; ++j) rows[i][j] -= factor * rows[k][j];
        }
    }
    for (int k = CAL_BANDS - 1; k >= 0; --k) {
        double sum = rows[k][CAL_BANDS];
        for (int j = k + 1; j < CAL_BANDS; ++j) sum -= rows[k][j] * match[j];
        match[k] = sum / rows[k][k];
    }
}

/* ---- The fit ------------------------------------------------------------------------------- */

double calib_target(const calib_t *cal, double hz) {
    double thirds = log2(hz / CAL_REF_HZ) * 3; /* third octaves above 1 kHz: the centres at 3 to 11 */
    if (thirds <= 0) return 0;
    if (thirds < 3) return cal->corr[0] * thirds / 3;
    if (thirds >= 3 + CAL_BANDS - 1) return cal->corr[CAL_BANDS - 1];
    int i = (int)thirds - 3;
    double part = thirds - 3 - i;
    return cal->corr[i] + (cal->corr[i + 1] - cal->corr[i]) * part;
}

/* the fit's grid: twelfth octaves from 1 kHz to 12.5 kHz, the last band (nothing is known past it),
 * at 48 kHz (Q2 Pod's EQ runs at the song's rate; 44.1 and 48 kHz differ by under 0.1 dB up to
 * there for these filters); misses under the answers' own step are left */
#define GRID 45
#define FIT_RATE 48000.0
#define FIT_TOL 0.5
static double grid_f(int k) { return CAL_REF_HZ * pow(2, k / 12.0); }
static double GRID_F[GRID];

static void response(const calib_t *cal, double *resp) {
    preset_t preset = { 0 };
    calib_bands(cal, 100, &preset, 0);
    preset_response(&preset, FIT_RATE, GRID_F, resp, GRID);
}

static double r1(double value, double step) { return round(value / step) * step + 0.0; }

void calib_fit(calib_t *cal) {
    static const double QS[] = { 0.7, 1.0, 1.4, 2.0, 2.8, 4.0 };
    double tgt[GRID], resp[GRID];
    /* the correction: smoothed (1 2 1 across neighbours), boosts halved, capped */
    for (int i = 0; i < CAL_BANDS; ++i) {
        /* an unheard band stays at 0, and its 0 doesn't pull on its neighbours */
        if (cal->unheard >> i & 1) { cal->corr[i] = 0; continue; }
        double match = cal->match[i], smooth;
        double lo = i && !(cal->unheard >> (i - 1) & 1) ? cal->match[i - 1] : match;
        double hi = i < CAL_BANDS - 1 && !(cal->unheard >> (i + 1) & 1) ? cal->match[i + 1] : match;
        if (i == 0) smooth = (2 * match + hi) / 3;
        else if (i == CAL_BANDS - 1) smooth = (2 * match + lo) / 3;
        else smooth = (lo + 2 * match + hi) / 4;
        if (smooth > 0) smooth /= 2;
        cal->corr[i] = r1(fmax(-CAL_CAP, fmin(CAL_CAP, smooth)), 0.1);
    }
    for (int k = 0; k < GRID; ++k) GRID_F[k] = grid_f(k);
    for (int k = 0; k < GRID; ++k) tgt[k] = calib_target(cal, grid_f(k)), resp[k] = 0;
    cal->nf = 0;
    while (cal->nf < CAL_FILTERS) {
        int at = 0;
        for (int k = 1; k < GRID; ++k)
            if (fabs(tgt[k] - resp[k]) > fabs(tgt[at] - resp[at])) at = k;
        double miss = tgt[at] - resp[at];
        if (fabs(miss) < FIT_TOL) break;
        band_t best = { F_PK, grid_f(at), miss, 1 };
        double best_e = INFINITY;
        for (unsigned which = 0; which < sizeof QS / sizeof *QS; ++which) {
            preset_t one = { 1, { { F_PK, grid_f(at), miss, QS[which] } } };
            double error = 0, bdb[GRID];
            preset_response(&one, FIT_RATE, GRID_F, bdb, GRID);
            for (int k = 0; k < GRID; ++k) {
                double miss_k = tgt[k] - resp[k] - bdb[k];
                error += miss_k * miss_k;
            }
            if (error < best_e) best_e = error, best = one.b[0];
        }
        cal->f[cal->nf++] = best;
        /* the gains settled together: each moved by the miss at its centre */
        for (int pass = 0; pass < 6; ++pass) {
            response(cal, resp);
            for (int j = 0; j < cal->nf; ++j) {
                double fj = cal->f[j].fc, mj = calib_target(cal, fj);
                preset_t preset = { 0 };
                calib_bands(cal, 100, &preset, 0);
                mj -= preset_db(&preset, fj, FIT_RATE);
                cal->f[j].gain = fmax(-2 * CAL_CAP, fmin(2 * CAL_CAP, cal->f[j].gain + 0.8 * mj));
            }
        }
        response(cal, resp);
    }
    /* as the preset text gives them, so the preview and Apply run the same filters */
    int kept = 0;
    for (int j = 0; j < cal->nf; ++j) {
        band_t band = { F_PK, round(cal->f[j].fc), r1(cal->f[j].gain, 0.1), r1(cal->f[j].q, 0.01) };
        if (fabs(band.gain) >= 0.1) cal->f[kept++] = band;
    }
    cal->nf = kept;
    response(cal, resp);
    cal->err = 0;
    for (int k = 0; k < GRID; ++k)
        if (grid_f(k) >= 1600) cal->err = fmax(cal->err, fabs(tgt[k] - resp[k]));
}

void calib_bands(const calib_t *cal, int strength, preset_t *preset, int keep) {
    if (!cal->have && !cal->nf) return;
    for (int j = 0; j < cal->nf && preset->n < BANDS_MAX; ++j) {
        band_t band = cal->f[j];
        band.gain = r1(band.gain * strength / 100, 0.01);
        if (band.gain || keep) preset->b[preset->n++] = band;
    }
}

double calib_diff(const calib_t *one, const calib_t *other) {
    double most = 0;
    for (int i = 0; i < CAL_BANDS; ++i) most = fmax(most, fabs(one->corr[i] - other->corr[i]));
    return most;
}
