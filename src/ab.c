/* A against B (ab.h). */
#include "ab.h"
#include "loud.h"
#include <math.h>
#include <string.h>

#define PI 3.14159265358979323846
#define FRAMES_MAX 4096

int ab_loop(short *lr, int frames, int fade) {
    int loop = frames - fade;
    if (fade <= 0 || loop < fade) return frames;
    for (int i = 0; i < fade; ++i) {
        double t = (i + 0.5) / fade, in = sin(PI / 2 * t), out = cos(PI / 2 * t);
        for (int ch = 0; ch < 2; ++ch) {
            double v = lr[2 * i + ch] * in + lr[2 * (loop + i) + ch] * out;
            lr[2 * i + ch] = (short)(v > 32767 ? 32767 : v < -32768 ? -32768 : lrint(v));
        }
    }
    return loop;
}

ab_match_t ab_match_of(double a_lufs, double a_peak, double b_lufs, double b_peak, double head_db) {
    ab_match_t m = { 0, 0, 0, a_lufs, b_lufs };
    if (a_lufs > LOUD_SILENT && b_lufs > LOUD_SILENT) {
        if (b_lufs > a_lufs) m.b_db = a_lufs - b_lufs;
        else m.a_db = b_lufs - a_lufs;
    }
    double pa = a_peak * pow(10, m.a_db / 20), pb = b_peak * pow(10, m.b_db / 20);
    double top = pa > pb ? pa : pb, room = pow(10, AB_HEADROOM_DB / 20);
    double h = top > room ? 20 * log10(room / top) : 0;
    if (h > head_db) h = head_db;
    m.a_db += h, m.b_db += h, m.head_db = h;
    return m;
}

ab_cfg_t ab_config(const short *lr, int loop, const preset_t *p, const loud_t *known, double head_db, ab_match_t *m) {
    ab_cfg_t c;
    chain_make(p, AB_RATE, 0, &c.b);
    loud_t a = known ? *known : loudness(lr, loop, AB_RATE, 0), b = loudness(lr, loop, AB_RATE, &c.b);
    *m = ab_match_of(a.lufs, a.peak, b.lufs, b.peak, head_db);
    c.b.g = (float)pow(10, m->b_db / 20);
    c.ga = (float)pow(10, m->a_db / 20);
    return c;
}

void ab_init(ab_t *s, const short *lr, int loop, const ab_cfg_t *cfg) {
    memset(s, 0, sizeof *s);
    s->lr = lr, s->loop = loop, s->cfg = *cfg;
}

void ab_block(ab_t *s, const ab_cfg_t *cfg, int b, int on, int restart, float *out, int frames) {
    static float xa[2 * FRAMES_MAX], xb[2 * FRAMES_MAX];
    if (frames > FRAMES_MAX) frames = FRAMES_MAX;
    if (restart) s->restarting = 1;
    float level_to = on && !s->restarting ? 1 : 0, side_to = b ? 1 : 0;
    if (cfg && !s->level && !level_to) s->cfg = *cfg, cfg = 0; /* silent: nothing to fade */
    if (!s->level && !level_to) {
        memset(out, 0, sizeof(float) * 2 * (size_t)frames);
        s->side = side_to;
        if (s->restarting) s->pos = 0, s->restarting = 0;
        return;
    }
    for (int i = 0; i < frames; ++i) {
        const short *x = s->lr + 2 * s->pos;
        xa[2 * i] = x[0] / 32768.0f, xa[2 * i + 1] = x[1] / 32768.0f;
        if (++s->pos >= s->loop) s->pos = 0;
    }
    memcpy(xb, xa, sizeof(float) * 2 * (size_t)frames);
    float ga0 = s->cfg.ga, ga1 = cfg ? cfg->ga : ga0;
    if (cfg) {
        /* a band the old chain hadn't starts from rest, not from a filter that's gone */
        for (int i = s->cfg.b.n; i < cfg->b.n; ++i) memset(s->mem.z[i], 0, sizeof s->mem.z[i]);
        chain_fade(&s->cfg.b, &cfg->b, &s->mem, xb, frames), s->cfg = *cfg;
    }
    else chain_run(&s->cfg.b, &s->mem, xb, frames);
    for (int i = 0; i < frames; ++i) {
        float t = (float)(i + 1) / (float)frames;
        float ga = ga0 + (ga1 - ga0) * t, sd = s->side + (side_to - s->side) * t,
              lv = s->level + (level_to - s->level) * t;
        for (int ch = 0; ch < 2; ++ch)
            out[2 * i + ch] = lv * ((1 - sd) * ga * xa[2 * i + ch] + sd * xb[2 * i + ch]);
    }
    s->side = side_to, s->level = level_to;
    if (s->restarting && !s->level) s->pos = 0, s->restarting = 0;
}
