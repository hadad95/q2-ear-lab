/* Adapted from q2-attune v1.2.1 (src/dsp.c). */
/* The filters (dsp.h). The coefficients are q2-pod's patch/peq.c's (peq_compile), the RBJ
 * cookbook's peaking and shelving forms with alpha = sin(w) / 2Q, as Attune's. */
#include "dsp.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

#define PI 3.14159265358979323846

/* HiBy's MSEB, as Compás (src/audio/effects/mseb.c) and SonixOS (eq.c), both GPLv3, have it: the
 * filters and the dB a step are theirs, the names and end words Ear Lab's own. */
const slider_t SLIDER[SLIDERS] = {
    { "temp", "Temperature", "Cool", "Warm",
      { { F_HSC, 33, 0.4425, -0.06 }, { F_HSC, 231, 0.4425, -0.06 }, { F_HSC, 1617, 0.4425, -0.06 }, { F_HSC, 11319, 0.4425, -0.06 } } },
    { "extension", "Bass extension", "Light", "Deep", { { F_LSC, 70, 0.7289, 0.25 } } },
    { "texture", "Bass texture", "Tight", "Punchy", { { F_PK, 100, 0.8571, 0.20 } } },
    { "thickness", "Note thickness", "Lean", "Full", { { F_PK, 200, 0.6667, 0.12 } } },
    { "vocals", "Vocals", "Back", "Forward", { { F_PK, 650, 0.4041, 0.125 } } },
    { "overtones", "Overtones", "Smooth", "Vivid", { { F_PK, 3000, 1.414, 0.10 } } },
    { "sib_low", "Sibilance (low)", "Soft", "Crisp", { { F_PK, 5800, 0.9991, 0.10 } } },
    { "sib_high", "Sibilance (high)", "Soft", "Crisp", { { F_PK, 9200, 0.9991, 0.10 } } },
    { "impulse", "Definition", "Relaxed", "Sharp", { { F_PK, 7500, 0.4041, 0.10 } } },
    { "air", "Air", "Closed", "Open", { { F_HSC, 10000, 0.7289, 0.25 } } },
};

coeff_t band_coeff(const band_t *b, double rate) {
    coeff_t k = { 1, 0, 0, 0, 0 };
    if (!b->gain || b->fc >= rate * 0.5) return k;
    double a = pow(10, b->gain / 40), w = 2 * PI * b->fc / rate;
    double c = cos(w), alpha = sin(w) / (2 * b->q), r = 2 * sqrt(a) * alpha;
    double b0, b1, b2, a0, a1, a2;
    if (b->type == F_PK) {
        b0 = 1 + alpha * a, b1 = -2 * c, b2 = 1 - alpha * a;
        a0 = 1 + alpha / a, a1 = -2 * c, a2 = 1 - alpha / a;
    } else if (b->type == F_LSC) {
        b0 = a * ((a + 1) - (a - 1) * c + r);
        b1 = 2 * a * ((a - 1) - (a + 1) * c);
        b2 = a * ((a + 1) - (a - 1) * c - r);
        a0 = (a + 1) + (a - 1) * c + r;
        a1 = -2 * ((a - 1) + (a + 1) * c);
        a2 = (a + 1) + (a - 1) * c - r;
    } else {
        b0 = a * ((a + 1) + (a - 1) * c + r);
        b1 = -2 * a * ((a - 1) + (a + 1) * c);
        b2 = a * ((a + 1) + (a - 1) * c - r);
        a0 = (a + 1) - (a - 1) * c + r;
        a1 = 2 * ((a - 1) - (a + 1) * c);
        a2 = (a + 1) - (a - 1) * c - r;
    }
    k = (coeff_t){ b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0 };
    return k;
}

/* the preset's bands' coefficients at rate, worked out once for a sweep, as q2-pod's peq.c does */
static void coeffs(const preset_t *p, double rate, coeff_t *k) {
    for (int i = 0; i < p->n; ++i) k[i] = band_coeff(&p->b[i], rate);
}

/* |H|^2 of the n biquads in a row at f; the sines are the same for each, so taken once */
double power_all(const coeff_t *k, int n, double f, double rate) {
    double pw = 1, w = 2 * PI * f / rate;
    double c1 = cos(w), s1 = sin(w), c2 = cos(2 * w), s2 = sin(2 * w);
    for (; n > 0; --n, ++k) {
        double nr = k->b0 + k->b1 * c1 + k->b2 * c2, ni = -(k->b1 * s1 + k->b2 * s2);
        double dr = 1 + k->a1 * c1 + k->a2 * c2, di = -(k->a1 * s1 + k->a2 * s2);
        pw *= (nr * nr + ni * ni) / (dr * dr + di * di);
    }
    return pw;
}

double preset_db(const preset_t *p, double f, double rate) {
    coeff_t k[BANDS_MAX];
    coeffs(p, rate, k);
    return 10 * log10(power_all(k, p->n, f, rate));
}

void preset_response(const preset_t *p, double rate, const double *f, double *db, int n) {
    coeff_t k[BANDS_MAX];
    coeffs(p, rate, k);
    for (int i = 0; i < n; ++i) db[i] = 10 * log10(power_all(k, p->n, f[i], rate));
}

double preset_auto_preamp(const preset_t *preset, double rate) {
    double nyq = rate / 2, peak = 1;
    coeff_t filters[BANDS_MAX];
    coeffs(preset, rate, filters);
    for (int k = 0; k <= 1025 + preset->n; ++k) {
        double hz = k < 1024 ? pow(nyq, k / 1023.0) : k == 1024 ? 0 : k == 1025 ? nyq : preset->b[k - 1026].fc;
        if (hz > nyq) continue;
        double pw = power_all(filters, preset->n, hz, rate);
        if (pw > peak) peak = pw;
    }
    double db = -10 * log10(peak);
    return db < -60 ? -60 : db;
}

size_t preset_text(const preset_t *preset, char *out, size_t room) {
    static const char *const TYPE[] = { "PK", "LSC", "HSC" };
    size_t at = 0;
    int k;
    if (!preset->n)
        k = snprintf(out, room, "Filter 1: OFF PK Fc 1000 Hz Gain 0 dB Q 1\n"), at = k > 0 ? (size_t)k : room;
    for (int i = 0; i < preset->n && at < room; ++i) {
        const band_t *band = &preset->b[i];
        k = snprintf(out + at, room - at, "Filter %d: ON %s Fc %.10g Hz Gain %.10g dB Q %.10g\n", i + 1,
                     TYPE[band->type], band->fc, band->gain, band->q);
        at += k > 0 ? (size_t)k : room;
    }
    return at < room ? at : 0;
}

double slider_clamp(double value) {
    value = value == value ? round(value) : 0;
    if (value < -SLIDER_END) value = -SLIDER_END;
    if (value > SLIDER_END) value = SLIDER_END;
    return value + 0.0; /* no -0 */
}

static void add(preset_t *preset, int keep, int type, double fc, double gain, double q) {
    if ((gain || keep) && preset->n < BANDS_MAX) preset->b[preset->n++] = (band_t){ type, fc, gain + 0.0, q };
}

void tuning_bands(const double values[SLIDERS], preset_t *preset, int keep) {
    for (int i = 0; i < SLIDERS; ++i)
        for (const slider_band_t *band = SLIDER[i].band; band < SLIDER[i].band + SLIDER_BANDS && band->fc; ++band)
            add(preset, keep, band->type, band->fc, values[i] * band->step, band->q);
}

/* ---- The chain ------------------------------------------------------------------------------ */

void chain_make(const preset_t *p, double rate, double gain_db, chain_t *c) {
    c->n = p->n;
    for (int i = 0; i < p->n; ++i) c->c[i] = band_coeff(&p->b[i], rate);
    c->g = (float)pow(10, gain_db / 20);
}

/* transposed direct form II, one band over a block */
static void band_run(const coeff_t *k, float z[2][2], float *lr, int frames) {
    float b0 = (float)k->b0, b1 = (float)k->b1, b2 = (float)k->b2, a1 = (float)k->a1,
          a2 = (float)k->a2;
    for (int ch = 0; ch < 2; ++ch) {
        float z1 = z[ch][0], z2 = z[ch][1];
        for (int i = 0; i < frames; ++i) {
            float x = lr[2 * i + ch], y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            lr[2 * i + ch] = y;
        }
        z[ch][0] = z1, z[ch][1] = z2;
    }
}

void chain_run(const chain_t *c, chain_mem_t *m, float *lr, int frames) {
    for (int i = 0; i < c->n; ++i) band_run(&c->c[i], m->z[i], lr, frames);
    for (int i = 0; i < 2 * frames; ++i) lr[i] *= c->g;
}

#define FADE_MAX 4096
void chain_fade(const chain_t *from, const chain_t *to, chain_mem_t *m, float *lr, int frames) {
    static float old[2 * FADE_MAX];
    chain_mem_t mo = *m;
    if (frames > FADE_MAX) frames = FADE_MAX; /* the callers' blocks are smaller */
    memcpy(old, lr, sizeof(float) * 2 * (size_t)frames);
    chain_run(from, &mo, old, frames);
    /* to's memory is from's: the two chains have their bands in the same places */
    chain_run(to, m, lr, frames);
    for (int i = 0; i < frames; ++i) {
        float t = (float)(i + 1) / (float)frames;
        lr[2 * i] = old[2 * i] + (lr[2 * i] - old[2 * i]) * t;
        lr[2 * i + 1] = old[2 * i + 1] + (lr[2 * i + 1] - old[2 * i + 1]) * t;
    }
}
