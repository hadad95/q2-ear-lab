/* BS.1770-4's loudness (loud.h). The K-weighting filters are worked out from their analogue
 * prototypes as libebur128 does (its constants: the shelf at 1681.97 Hz, +4 dB, and the high-pass
 * at 38.14 Hz), and the gating follows the standard's annex 1 and EBU Tech 3341. */
#include "loud.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define PI 3.14159265358979323846
#define BLOCK 1024 /* frames filtered at a time */

void kweight(double rate, coeff_t k[2]) {
    double f0 = 1681.974450955533, g = 3.999843853973347, q = 0.7071752369554196;
    double K = tan(PI * f0 / rate), vh = pow(10, g / 20), vb = pow(vh, 0.4996667741545416);
    double a0 = 1 + K / q + K * K;
    k[0] = (coeff_t){ (vh + vb * K / q + K * K) / a0, 2 * (K * K - vh) / a0, (vh - vb * K / q + K * K) / a0,
                      2 * (K * K - 1) / a0, (1 - K / q + K * K) / a0 };
    f0 = 38.13547087602444, q = 0.5003270373238773, K = tan(PI * f0 / rate);
    a0 = 1 + K / q + K * K;
    k[1] = (coeff_t){ 1, -2, 1, 2 * (K * K - 1) / a0, (1 - K / q + K * K) / a0 };
}

loud_t loudness(const short *lr, int frames, double rate, const chain_t *c) {
    static float x[2 * BLOCK];
    loud_t r = { LOUD_SILENT, 0 };
    chain_t kw = { .n = 2, .g = 1 };
    chain_mem_t km = { 0 }, cm = { 0 };
    coeff_t k[2];
    kweight(rate, k);
    kw.c[0] = k[0], kw.c[1] = k[1];
    /* the mean square of each 100 ms quarter-block, both channels summed (weights 1) */
    int q = (int)lround(rate / 10), quarters = frames / q;
    double *z = calloc(quarters ? (size_t)quarters : 1, sizeof *z);
    if (!z) return r;
    for (int at = 0; at < frames; at += BLOCK) {
        int n = frames - at < BLOCK ? frames - at : BLOCK;
        for (int i = 0; i < 2 * n; ++i) x[i] = lr[2 * at + i] / 32768.0f;
        if (c) chain_run(c, &cm, x, n);
        for (int i = 0; i < 2 * n; ++i)
            if (fabs(x[i]) > r.peak) r.peak = fabs(x[i]);
        chain_run(&kw, &km, x, n);
        for (int i = 0; i < n; ++i) {
            int j = (at + i) / q;
            if (j < quarters) z[j] += (double)x[2 * i] * x[2 * i] + (double)x[2 * i + 1] * x[2 * i + 1];
        }
    }
    /* the 400 ms blocks, overlapping by 75%: each the mean of four quarters */
    int blocks = quarters - 3;
    double sum = 0, gate;
    int n = 0;
    for (int b = 0; b < blocks; ++b) {
        double e = (z[b] + z[b + 1] + z[b + 2] + z[b + 3]) / (4.0 * q);
        z[b] = e; /* the blocks after this one never read quarter b */
        if (e > 0 && -0.691 + 10 * log10(e) > -70) sum += e, ++n;
    }
    if (n) {
        gate = sum / n * pow(10, -1.0); /* 10 LU under the absolutely gated loudness */
        sum = 0, n = 0;
        for (int b = 0; b < blocks; ++b)
            if (z[b] > 0 && -0.691 + 10 * log10(z[b]) > -70 && z[b] > gate) sum += z[b], ++n;
        if (n) r.lufs = -0.691 + 10 * log10(sum / n);
    }
    free(z);
    return r;
}

double loud_change(const preset_t *preset, double rate) {
    enum { POINTS = 61 }; /* 20 Hz to 20 kHz, six an octave */
    double hz[POINTS], db[POINTS], flat = 0, with = 0;
    coeff_t coeffs[2];
    kweight(rate, coeffs);
    for (int i = 0; i < POINTS; ++i) hz[i] = 20 * pow(2, i / 6.0);
    preset_response(preset, rate, hz, db, POINTS);
    for (int i = 0; i < POINTS; ++i) {
        /* pink noise, falling off over 1 kHz and under 45 Hz as music does */
        double music = 1 / (1 + pow(hz[i] / 1000, 2)) / (1 + pow(45 / hz[i], 4));
        double weight = music * power_all(coeffs, 2, hz[i], rate);
        flat += weight, with += weight * pow(10, db[i] / 10);
    }
    return 10 * log10(with / flat);
}
