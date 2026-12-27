/* Adapted from q2-attune v1.2.0 (src/ui.c). */
/* What the full screens draw alike (screen.h): cards, graphs, bars, pages of text and boxes, over the
 * screen's 375 x 320 view and within the glass's rounded corners. */
#include "screen.h"
#include "earlab.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

void db_text(double v, char *out, size_t n) {
    if (!v)
        snprintf(out, n, "0 dB");
    else
        snprintf(out, n, "%s%.1f dB", v > 0 ? "+" : "\xe2\x88\x92", fabs(v));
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


void line_over(int x, int y, int w, int h, int strength) {
    for (int py = y; py < y + h; ++py)
        for (int px = x; px < x + w; ++px) blend_px(px, py, TEXT, strength);
}

void trace(int x, const float *y, int w, float half, pix rgb, int strength) {
    for (int i = 0; i < w; ++i) {
        float slope = (y[i < w - 1 ? i + 1 : i] - y[i ? i - 1 : i]) / (i && i < w - 1 ? 2 : 1);
        float near = 1 / sqrtf(1 + slope * slope), reach = (half + 0.5f) / near;
        for (int py = (int)floorf(y[i] - reach); py <= (int)ceilf(y[i] + reach); ++py) {
            float cover = half + 0.5f - fabsf((float)py + 0.5f - y[i]) * near;
            if (cover > 0) blend_px(x + i, py, rgb, (int)(fminf(cover, 1) * (float)strength));
        }
    }
}

void knob_at(float cx, float cy, float r) {
    if (theme_contrast(BG, 0) > theme_contrast(BG, 0xffffff)) { /* white wouldn't show on Light Mode's paper: a ring round it */
        round_rect(cx - r, cy - r, 2 * r, 2 * r, r, CARD_ACCENT);
        r -= r > 5 ? 2.5f : 1.25f;
        round_rect(cx - r, cy - r, 2 * r, 2 * r, r, 0xffffff);
    } else {
        round_rect(cx - r, cy - r, 2 * r, 2 * r, r, TEXT);
    }
}

#define GRAPH_DB 9.0
#define LABELS_H 13 /* the labels' line under the plot: a dip or its dot doesn't reach it */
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
    double top = GRAPH_DB * fmax(1, ceil(peak / GRAPH_DB - 0.01)), plot = h - LABELS_H, mid = y + plot / 2, scale = plot / 2 / top;
    for (int k = -1; k <= 1; ++k) line_over(x, (int)lround(mid - k * top * 2 / 3 * scale), w, 1, k ? CARD_LINE : CARD_MID);
    for (int i = 0; i < 3; ++i) {
        int at = x + (int)lround(log10(F[i] / 20) / 3 * w);
        line_over(at, y, 1, h - LABELS_H, CARD_LINE);
        text_mid(at, y + h - 5, MIDDLE, L[i], 13, TEXT);
    }
    if (top > GRAPH_DB) { /* another scale than usual is said */
        char said[24];
        snprintf(said, sizeof said, "\xc2\xb1%.0f dB", top);
        text_mid(x, y + h - 5, LEFT, said, 13, TEXT);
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
        knob_at((float)(x + log10(f[i] / 20) / 3 * (w - 1)) + 0.5f, (float)(mid - db_at[i] * scale) + 0.5f, 3);
}

void value_bar(int x, int cy, int w, int thick, int knob, const bar_t *b) {
    float zero = (float)(x + (b->zero - b->lo) / (b->hi - b->lo) * w), at = (float)(x + (b->v - b->lo) / (b->hi - b->lo) * w);
    float top = (float)cy - (float)thick / 2;
    round_rect((float)x, top, (float)w, (float)thick, (float)thick / 2, theme.track);
    if (fabsf(at - zero) > 1) round_rect(fminf(at, zero), top, fabsf(at - zero), (float)thick, (float)thick / 2, CARD_ACCENT);
    if (b->zero > b->lo) line_over((int)zero, cy - thick / 2 - 3, 2, thick + 6, 128);
    if (knob) knob_at(at, (float)cy, (float)knob);
}

void page_title(const char *title, const char *corner) {
    text_mid(VIEW_W / 2, 17, MIDDLE, title, 19 | BOLD, TEXT);
    if (corner) text_mid(318, 17, RIGHT, corner, 13, TEXT); /* clear of the glass's corner */
}

void option_card(int y, int h, int sel, const char *name, const char *val) {
    card(EDGE, y, WIDE, h, 14, sel);
    text_mid(TEXT_X, y + h / 2, LEFT, name, 18 | BOLD, TEXT);
    if (val) text_mid(VIEW_W - TEXT_X, y + h / 2, RIGHT, val, 17, TEXT);
}

void value_card(const char *val, const bar_t *bar, const char *low, const char *high) {
    card(EDGE, 183, WIDE, 113, 18, 0);
    text_mid(VIEW_W / 2, 208, MIDDLE, val, 31 | BOLD, TEXT);
    value_bar(TEXT_X + 12, 244, WIDE - 56, 6, 10, bar);
    text_mid(TEXT_X + 12, 273, LEFT, low, 16, TEXT);
    text_mid(VIEW_W - TEXT_X - 12, 273, RIGHT, high, 16, TEXT);
}

void key_line(const char *centre, const char *back) {
    char line[64];
    snprintf(line, sizeof line, "Centre: %s \xc2\xb7 Return: %s", centre, back);
    text_mid(VIEW_W / 2, HINT_LINE, MIDDLE, line, HINT_PX, TEXT);
}

void key_card(int x, int y, int w, int h, const char *name, const char *key, pix rgb) {
    card(x, y, w, h, 14, 0);
    text_mid(x + w / 2, y + h / 2 - 11, MIDDLE, name, 18 | BOLD, rgb);
    text_mid(x + w / 2, y + h / 2 + 11, MIDDLE, key, 15, rgb);
}

int para(int y, const char *msg) {
    char lines[4][160];
    int count = wrap(msg, 15, WIDE - 32, lines, 4);
    for (int i = 0; i < count; ++i) text_mid(TEXT_X, y + i * 19, LEFT, lines[i], 15, TEXT);
    return y + count * 19;
}

void side_cards(int y, int h, int b) {
    enum { W = (WIDE - 6) / 2, ROUND = 26, PX = 18 | BOLD };
    static const char *const LETTER[] = { "A", "B" }, *const NAME[] = { "Flat", "EQ" };
    for (int i = 0; i < 2; ++i) {
        int on = i == b, x = i ? EDGE + WIDE - W : EDGE, mid = y + h / 2;
        int at = x + (W - ROUND - 9 - text_w(NAME[i], PX)) / 2;
        round_rect((float)x, (float)y, W, (float)h, 14, on ? ACCENT : CARD);
        round_rect((float)at, (float)mid - ROUND / 2, ROUND, ROUND, ROUND / 2, on ? ON_ACCENT : theme.track);
        text_mid(at + ROUND / 2, mid, MIDDLE, LETTER[i], 16 | BOLD, on ? ACCENT : TEXT);
        text_mid(at + ROUND + 9, mid, LEFT, NAME[i], PX, on ? ON_ACCENT : TEXT);
    }
}

void load_page(const char *title, const char *what) {
    fill(0, 0, VIEW_W, VIEW_H, BG);
    page_title(title, 0);
    text_mid(TEXT_X, 55, LEFT, "Getting ready", 18 | BOLD, TEXT);
    para(81, what);
    screen_show();
}

void fail_page(const char *title, const char *what, const char *why, const char *way_out) {
    page_title(title, 0);
    text_mid(TEXT_X, 55, LEFT, what, 18 | BOLD, TEXT);
    para(81, why);
    option_card(139, 47, 1, way_out, 0);
}

/* a box over the screen, what is under it greyed */
static void over(int x, int y, int w, int h) {
    for (int py = 0; py < VIEW_H; ++py)
        for (int px = 0; px < VIEW_W; ++px) blend_px(px, py, theme.veil, 165);
    card(x, y, w, h, 18, 1);
}

void popup(const char *msg) {
    enum { PX = 17, LINE = 24, W = 300, PAD = 16, MAX = 4 };
    char lines[MAX][160], head[160];
    size_t first = strcspn(msg, "\n");
    int bold = 0;
    if (msg[first]) snprintf(head, sizeof head, "%.*s", (int)first, msg), bold = wrap(head, PX | BOLD, W - 2 * PAD, lines, MAX - 1);
    int n = bold + wrap(bold ? msg + first + 1 : msg, PX, W - 2 * PAD, lines + bold, MAX - bold);
    int h = n * LINE + 2 * PAD - 4, y = (VIEW_H - h) / 2 - 10;
    over((VIEW_W - W) / 2, y, W, h);
    for (int i = 0; i < n; ++i) {
        char fit[164];
        int px = i < bold ? PX | BOLD : PX;
        text_mid(VIEW_W / 2, y + h / 2 + (2 * i - n + 1) * LINE / 2, MIDDLE, text_fit(lines[i], px, W - 2 * PAD + 10, fit, sizeof fit), px, TEXT);
    }
}

void volume_box(int level) {
    enum { W = 250, H = 74, X = (VIEW_W - W) / 2, Y = 112 };
    char number[8];
    level = level < 0 ? 0 : level > 100 ? 100 : level;
    bar_t bar = { 0, 100, 0, level };
    snprintf(number, sizeof number, "%d", level);
    over(X, Y, W, H);
    text_mid(X + 20, Y + 26, LEFT, "Volume", 17, TEXT);
    text_mid(X + W - 20, Y + 26, RIGHT, number, 22 | BOLD, TEXT);
    value_bar(X + 20, Y + 52, W - 40, 6, 8, &bar);
}
