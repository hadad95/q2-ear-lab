/* The band-energy check (bands.h). Each third octave's level is the energy of the excerpt's mid
 * (L + R) / 2 through two cascaded RBJ band-passes at the band's centre: 24 dB an octave down an
 * octave away, so a band the music lacks doesn't borrow its neighbours' level. */
#include "bands.h"
#include "dsp.h"
#include <math.h>
#include <stdlib.h>

#define PI 3.14159265358979323846
#define BW_EACH 0.5 /* octaves: two of these in a row are about a third of an octave at -3 dB */
#define BLOCK 4096

double third_fc(int k) { return 1000 * pow(2, (k - 15) / 3.0); }

/* RBJ's band-pass, 0 dB at the centre, its width in octaves: the cookbook's bandwidth form, which
 * keeps the width as it is near Nyquist, where a fixed Q would narrow it */
static coeff_t bandpass(double fc, double bw, double rate) {
    double w = 2 * PI * fc / rate, alpha = sin(w) * sinh(log(2) / 2 * bw * w / sin(w)), a0 = 1 + alpha;
    return (coeff_t){ alpha / a0, 0, -alpha / a0, -2 * cos(w) / a0, (1 - alpha) / a0 };
}

void bands_measure(const short *lr, int frames, double rate, double db[THIRDS]) {
    float *x = malloc(sizeof(float) * BLOCK);
    for (int k = 0; k < THIRDS; ++k) {
        coeff_t c = bandpass(third_fc(k), BW_EACH, rate);
        float b0 = (float)c.b0, b2 = (float)c.b2, a1 = (float)c.a1, a2 = (float)c.a2;
        float z[2][2] = { { 0 } };
        double e = 0;
        for (int at = 0; x && at < frames; at += BLOCK) {
            int n = frames - at < BLOCK ? frames - at : BLOCK;
            for (int i = 0; i < n; ++i) x[i] = (lr[2 * (at + i)] + lr[2 * (at + i) + 1]) / 65536.0f;
            for (int s = 0; s < 2; ++s) { /* transposed direct form II; b1 is 0 */
                float z1 = z[s][0], z2 = z[s][1];
                for (int i = 0; i < n; ++i) {
                    float in = x[i], y = b0 * in + z1;
                    z1 = -a1 * y + z2, z2 = b2 * in - a2 * y;
                    x[i] = y;
                }
                z[s][0] = z1, z[s][1] = z2;
            }
            for (int i = 0; i < n; ++i) e += (double)x[i] * x[i];
        }
        db[k] = 10 * log10(e / (frames > 0 ? frames : 1) + 1e-20);
    }
    free(x);
}

double band_level(const double db[THIRDS], double lo, double hi) {
    double all = 0, in = 0;
    int n = 0;
    for (int k = 0; k < THIRDS; ++k) {
        double p = pow(10, db[k] / 10), f = third_fc(k);
        all += p;
        if (f >= lo * 0.99 && f <= hi * 1.01) in += p, ++n;
    }
    if (!n) return -INFINITY;
    return 10 * log10(in / n) - 10 * log10(all / THIRDS);
}

int band_revealed(const double db[THIRDS], double lo, double hi) { return band_level(db, lo, hi) >= -BANDS_MARGIN; }
