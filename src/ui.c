/* Adapted from q2-attune v1.2.0 (src/ui.c). */
/* What the full-screen runs draw alike (screen.h): the header, the curve, list rows and the
 * footer, over the screen's 375 x 320 view and within the glass's rounded corners. */
#include "screen.h"
#include "earlab.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CURVE_DB 12.0 /* the curve's top and bottom, or as many times that as it takes (curve) */
static double top_db = CURVE_DB, curve_rate = 48000; /* the last curve's, which curve_over follows */

void centred(int y, const char *s, int px, pix rgb, int w) {
    char fit[300];
    text_fit(s, px, w, fit, sizeof fit);
    text_at((VIEW_W - text_w(fit, px)) / 2, y, fit, px, rgb);
}

void header(const char *title, const char *sub, int bright) {
    centred(4, title, 18, TEXT, 200);
    if (sub && *sub) centred(26, sub, 15, bright ? TEXT : HINT, 270);
}

void footer(const char *hint) { centred(HINT_Y, hint, 15, HINT, 290); }

int wrap(const char *msg, int px, int w, char (*lines)[160], int max) {
    int n = 0;
    for (const char *s = msg; *s && n < max;) {
        size_t len = 0, fit = 0;
        char try[160];
        while (s[len] && s[len] != '\n') {
            size_t end = len;
            while (s[end] == ' ') ++end;
            while (s[end] && s[end] != ' ' && s[end] != '\n') ++end;
            if (end >= sizeof try) break;
            memcpy(try, s, end), try[end] = 0;
            if (fit && text_w(try, px) > w) break;
            fit = len = end;
        }
        if (!fit) fit = len = strcspn(s, "\n") < sizeof try - 1 ? strcspn(s, "\n") : sizeof try - 1;
        snprintf(lines[n++], 160, "%.*s", (int)fit, s);
        s += len;
        while (*s == ' ' || *s == '\n') ++s;
    }
    return n;
}

void spin_arrows(int cx, int cy, int w, pix c) {
    for (int r = 0; r < w / 2; ++r) {
        fill(cx - r, cy - 4 - w / 2 + r, 2 * r + 1, 1, c);    /* up, its point at the top */
        fill(cx - (w / 2 - 1 - r), cy + 4 + r, 2 * (w / 2 - 1 - r) + 1, 1, c); /* down */
    }
}

void note_draw(int y, const char *msg) {
    char lines[3][160];
    int n = wrap(msg, 15, 320, lines, 3);
    for (int i = 0; i < n; ++i) centred(y + i * 22, lines[i], 15, HINT, 330);
}

void popup(const char *msg) {
    /* msg's words wrapped to the box (a \n breaks a line too), three lines at most */
    enum { PX = 17, LINE = PX + 7, W = 290, PAD = 16 };
    char lines[3][160];
    int n = wrap(msg, PX, W - 2 * PAD, lines, 3);
    int h = n * LINE + 2 * PAD - 7, x = (VIEW_W - W) / 2, y = (VIEW_H - h) / 2 - 10;
    fill(x - 2, y - 2, W + 4, h + 4, ACCENT);
    fill(x, y, W, h, BOX);
    for (int i = 0; i < n; ++i) centred(y + PAD + i * LINE - 2, lines[i], PX, TEXT, W - 2 * PAD + 10);
}

void volume_box(int level) {
    char n[8];
    int w = 250, h = 74, x = (VIEW_W - w) / 2, y = 112, bw = w - 40;
    level = level < 0 ? 0 : level > 100 ? 100 : level;
    fill(x - 1, y - 1, w + 2, h + 2, AXIS);
    fill(x, y, w, h, BOX);
    snprintf(n, sizeof n, "%d", level);
    text_at(x + 20, y + 12, "Volume", 17, TEXT);
    text_at(x + w - 20 - text_w(n, 20), y + 10, n, 20, TEXT);
    fill(x + 20, y + 48, bw, 8, SEL);
    fill(x + 20, y + 48, bw * level / 100, 8, ACCENT);
}

static int db_y(double db) {
    if (fabs(db) < 1e-3) db = 0; /* 0 dB is half a pixel: a rounding error would flip a flat line between two rows */
    db = fmax(-top_db, fmin(top_db, db));
    return CURVE_Y + (int)lround((top_db - db) / (2 * top_db) * (CURVE_H - 1));
}

#define CX0 34
#define CX1 (VIEW_W - 34)
static int f_x(double f) { return CX0 + (int)lround(log10(f / 20) / 3 * (CX1 - CX0 - 1)); }

/* past half the rate there is no sound: the line goes on level from there */
static void curve_points(const preset_t *p, double *hz, double *db) {
    for (int x = 0; x < CX1 - CX0; ++x) hz[x] = fmin(20 * pow(1000, (double)x / (CX1 - CX0 - 1)), curve_rate / 2);
    preset_response(p, curve_rate, hz, db, CX1 - CX0);
}

void curve(const preset_t *p, double rate, int grey, const double *f, const double *db, int n) {
    static const double F[] = { 100, 1000, 10000 };
    static const char *const L[] = { "100", "1k", "10k" };
    const int w = CX1 - CX0;
    double fx[CX1 - CX0], rx[CX1 - CX0], peak = 0;
    curve_rate = rate, curve_points(p, fx, rx);
    for (int i = 0; i < w; ++i) peak = fmax(peak, fabs(rx[i]));
    for (int i = 0; i < n; ++i) peak = fmax(peak, fabs(db[i]));
    top_db = CURVE_DB * fmax(1, ceil(peak / CURVE_DB - 0.01));
    for (int k = -2; k <= 2; ++k) fill(CX0, db_y(k * top_db / 2), w, 1, k ? GRID : AXIS);
    if (top_db > CURVE_DB) { /* another scale than usual is said */
        char scale[24];
        snprintf(scale, sizeof scale, "\xc2\xb1%.0f dB", top_db);
        text_at(CX0 + 3, CURVE_Y + CURVE_H - 16, scale, 14, DIM);
    }
    for (int i = 0; i < 3; ++i) {
        int x = f_x(F[i]);
        fill(x, CURVE_Y, 1, CURVE_H, GRID);
        text_at(x + 3, CURVE_Y + CURVE_H - 16, L[i], 14, DIM);
    }
    curve_over(p, grey);
    for (int i = 0; i < n; ++i) fill(f_x(f[i]) - 2, db_y(db[i]) - 2, 5, 5, TEXT);
}

void curve_over(const preset_t *p, int grey) {
    pix line = grey ? DIM : ACCENT;
    int zero = db_y(0), prev = -1;
    double fx[CX1 - CX0], rx[CX1 - CX0];
    curve_points(p, fx, rx);
    for (int x = CX0; x < CX1; ++x) {
        int y = db_y(rx[x - CX0]);
        if (!grey) /* a faint fill from the line to 0 dB */
            for (int k = y < zero ? y : zero; k <= (y < zero ? zero : y); ++k) blend_px(x, k, ACCENT, 48);
        int a = prev < 0 ? y : prev, lo = a < y ? a : y, hi = a < y ? y : a;
        fill(x, lo, 1, hi - lo + 1, line);
        fill(x, y + 1, 1, 1, line); /* two pixels thick */
        prev = y;
    }
}

void db_text(double v, char *out, size_t n) {
    if (!v)
        snprintf(out, n, "0 dB");
    else
        snprintf(out, n, "%s%.1f dB", v > 0 ? "+" : "\xe2\x88\x92", fabs(v));
}

void list_row(int y, int sel, const char *name) {
    /* one margin for every row, the corners' at the last row's foot */
    int left = 10 + inset(ROW_Y + VISIBLE * ROW_H - 4), right = VIEW_W - left;
    char fit[128];
    if (sel) fill(left - 6, y + 1, right - left + 12, ROW_H - 2, SEL);
    text_at(left, y + 6, text_fit(name, 15, right - left, fit, sizeof fit), 15, TEXT);
}

/* ---- Cards ---------------------------------------------------------------------------------- */

void text_mid(int x, int cy, int align, const char *s, int px, pix rgb) {
    text_at(x - align * text_w(s, px) / 2, cy - (px & ~BOLD) / 2, s, px, rgb);
}

void round_rect(float x, float y, float w, float h, float r, pix rgb) {
    r = fminf(r, fminf(w, h) / 2);
    int x0 = (int)floorf(x), x1 = (int)ceilf(x + w), in0 = (int)ceilf(x + r), in1 = (int)floorf(x + w - r);
    for (int py = (int)floorf(y); py < (int)ceilf(y + h); ++py) {
        float cy = (float)py + 0.5f, dy = fmaxf(fmaxf(y + r - cy, cy - (y + h - r)), 0);
        for (int px = x0; px < x1; ++px) {
            if (px == in0 && in1 > in0 && dy <= r - 0.5f) { /* between the corners: no edge to smooth */
                fill(in0, py, in1 - in0, 1, rgb), px = in1 - 1;
                continue;
            }
            float cx = (float)px + 0.5f, dx = fmaxf(fmaxf(x + r - cx, cx - (x + w - r)), 0);
            float cover = r - sqrtf(dx * dx + dy * dy) + 0.5f;
            if (cover > 0) blend_px(px, py, rgb, (int)(fminf(cover, 1) * 255));
        }
    }
}

void card(int x, int y, int w, int h, int r, int sel) {
    round_rect((float)x, (float)y, (float)w, (float)h, (float)r, sel ? CARD_ACCENT : CARD);
    if (sel) round_rect((float)x + 2, (float)y + 2, (float)w - 4, (float)h - 4, (float)r - 2, CARD_SEL);
}

/* over a card, from it toward the text: the scale's lines, and the middle one and what is thin and grey */
#define CARD_LINE 28
#define CARD_MID 77

static void line_over(int x, int y, int w, int h, int strength) {
    for (int py = y; py < y + h; ++py)
        for (int px = x; px < x + w; ++px) blend_px(px, py, TEXT, strength);
}

/* the line through y[0..w), half as thick as half says, smooth */
static void trace(int x, const float *y, int w, float half, pix rgb, int strength) {
    for (int i = 0; i < w; ++i) {
        float slope = (y[i < w - 1 ? i + 1 : i] - y[i ? i - 1 : i]) / (i && i < w - 1 ? 2 : 1);
        float near = 1 / sqrtf(1 + slope * slope), reach = (half + 0.5f) / near;
        for (int py = (int)floorf(y[i] - reach); py <= (int)ceilf(y[i] + reach); ++py) {
            float cover = half + 0.5f - fabsf((float)py + 0.5f - y[i]) * near;
            if (cover > 0) blend_px(x + i, py, rgb, (int)(fminf(cover, 1) * (float)strength));
        }
    }
}

#define GRAPH_DB 9.0
void graph(int x, int y, int w, int h, const preset_t *p, const preset_t *without, double rate, int grey,
           const double *f, const double *db_at, int n) {
    static const double F[] = { 100, 1000, 10000 };
    static const char *const L[] = { "100", "1k", "10k" };
    double hz[VIEW_W], db[2][VIEW_W], peak = 0;
    float line[VIEW_W];
    if (w > VIEW_W) return;
    for (int i = 0; i < w; ++i) hz[i] = fmin(20 * pow(1000, (double)i / (w - 1)), rate / 2);
    preset_response(p, rate, hz, db[0], w);
    if (without) preset_response(without, rate, hz, db[1], w);
    for (int i = 0; i < w; ++i) peak = fmax(peak, fmax(fabs(db[0][i]), without ? fabs(db[1][i]) : 0));
    for (int i = 0; i < n; ++i) peak = fmax(peak, fabs(db_at[i]));
    double top = GRAPH_DB * fmax(1, ceil(peak / GRAPH_DB - 0.01)), mid = y + h / 2.0, scale = h / 2.0 / top;
    for (int k = -1; k <= 1; ++k) line_over(x, (int)lround(mid - k * top * 2 / 3 * scale), w, 1, k ? CARD_LINE : CARD_MID);
    for (int i = 0; i < 3; ++i) {
        int at = x + (int)lround(log10(F[i] / 20) / 3 * w);
        line_over(at, y, 1, h, CARD_LINE);
        text_mid(at + 4, y + h - 6, LEFT, L[i], 13, TEXT);
    }
    if (top > GRAPH_DB) { /* another scale than usual is said */
        char said[24];
        snprintf(said, sizeof said, "\xc2\xb1%.0f dB", top);
        text_mid(x + 2, y + h - 6, LEFT, said, 13, TEXT);
    }
    if (without) {
        for (int i = 0; i < w; ++i) line[i] = (float)(mid - db[1][i] * scale);
        trace(x, line, w, 0.75f, TEXT, CARD_MID);
    }
    for (int i = 0; i < w; ++i) {
        line[i] = (float)(mid - db[0][i] * scale);
        int from = (int)fminf(line[i], (float)mid), to = (int)fmaxf(line[i], (float)mid);
        for (int py = from; py <= to && !grey; ++py) blend_px(x + i, py, CARD_ACCENT, 70);
    }
    trace(x, line, w, 1.25f, grey ? DIM : CARD_ACCENT, 255);
    for (int i = 0; i < n; ++i)
        round_rect((float)(x + log10(f[i] / 20) / 3 * (w - 1)) - 2.5f, (float)(mid - db_at[i] * scale) - 2.5f, 6, 6, 3, TEXT);
}

void value_bar(int x, int cy, int w, int thick, int knob, const bar_t *b) {
    float zero = (float)(x + (b->zero - b->lo) / (b->hi - b->lo) * w), at = (float)(x + (b->v - b->lo) / (b->hi - b->lo) * w);
    float top = (float)cy - (float)thick / 2;
    round_rect((float)x, top, (float)w, (float)thick, (float)thick / 2, theme.track);
    if (fabsf(at - zero) > 1) round_rect(fminf(at, zero), top, fabsf(at - zero), (float)thick, (float)thick / 2, CARD_ACCENT);
    if (b->zero > b->lo) line_over((int)zero, cy - thick / 2 - 3, 2, thick + 6, 128);
    if (knob) round_rect(at - (float)knob, (float)(cy - knob), 2 * (float)knob, 2 * (float)knob, (float)knob, TEXT);
}

void page_title(const char *title, const char *corner) {
    text_mid(VIEW_W / 2, 17, MIDDLE, title, 19 | BOLD, TEXT);
    if (corner) text_mid(338, 17, RIGHT, corner, 13, TEXT);
}

void option_card(int y, int h, int sel, const char *name, const char *val) {
    card(EDGE, y, WIDE, h, 14, sel);
    text_mid(32, y + h / 2, LEFT, name, 18 | BOLD, TEXT);
    if (val) text_mid(VIEW_W - 32, y + h / 2, RIGHT, val, 17, TEXT);
}

void value_card(const char *val, const bar_t *bar, const char *low, const char *high) {
    card(EDGE, 183, WIDE, 113, 18, 0);
    text_mid(VIEW_W / 2, 208, MIDDLE, val, 31 | BOLD, TEXT);
    value_bar(44, 244, VIEW_W - 88, 6, 10, bar);
    text_mid(44, 273, LEFT, low, 16, TEXT);
    text_mid(VIEW_W - 44, 273, RIGHT, high, 16, TEXT);
}
