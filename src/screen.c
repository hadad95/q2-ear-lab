/* Adapted from q2-attune v1.2.0 (src/screen.c). */
/* The screen and input (screen.h). The framebuffer and the input socket follow q2-groovebox's
 * platform_q2.c (GPL-3.0), the text q2-videos' draw.c (GPL-3.0): stb_truetype over the Q2's own
 * font, in its rootfs. */
#include "screen.h"
#include "earlab.h"
#include <fcntl.h>
#include <linux/fb.h>
#include <math.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wcast-qual"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"
#pragma GCC diagnostic pop

pix canvas[VIEW_H][VIEW_W];

/* ---- The framebuffer ------------------------------------------------------------------------ */

static int fb = -1, sock = -1;
static struct fb_var_screeninfo var;
static uint32_t *mem;
static unsigned line, page0, back, mem_len;
static char sock_path[PATH_N];

int screen_open(void) {
    struct fb_fix_screeninfo fix;
    fb = open("/dev/fb0", O_RDWR | O_CLOEXEC);
    if (fb < 0 || ioctl(fb, FBIOGET_VSCREENINFO, &var) || ioctl(fb, FBIOGET_FSCREENINFO, &fix)) {
        LOG("screen: no framebuffer");
        return 0;
    }
    line = fix.line_length / 4, page0 = var.yoffset, back = page0 ? 0 : VIEW_W;
    /* the Q2's panel only: 320 x 375 portrait, 32 bpp, red at 16, two pages */
    if (var.xres != VIEW_H || var.yres != VIEW_W || var.yres_virtual < 2 * VIEW_W ||
        var.bits_per_pixel != 32 || var.red.offset != 16 || line < VIEW_H ||
        2 * VIEW_W * line * 4 > fix.smem_len) {
        LOG("screen: unexpected framebuffer %ux%u, %u bpp", var.xres, var.yres, var.bits_per_pixel);
        return 0;
    }
    mem_len = fix.smem_len;
    mem = mmap(0, mem_len, PROT_READ | PROT_WRITE, MAP_SHARED, fb, 0);
    if (mem == MAP_FAILED) return LOG("screen: can't map the framebuffer"), mem = 0, 0;
    LOG("screen: %ux%u, virtual %ux%u, showing page at %u, line %u bytes, %u bytes", var.xres,
        var.yres, var.xres_virtual, var.yres_virtual, var.yoffset, fix.line_length, fix.smem_len);
    screen_listen();
    return 1;
}

int screen_listen(void) {
    struct sockaddr_un addr = { .sun_family = AF_UNIX };
    snprintf(sock_path, sizeof sock_path, "%s/q2-ear-lab.input.sock", tmp_dir);
    snprintf(addr.sun_path, sizeof addr.sun_path, "%s", sock_path);
    sock = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    unlink(sock_path);
    if (sock >= 0 && bind(sock, (struct sockaddr *)&addr, sizeof addr)) close(sock), sock = -1;
    if (sock < 0) LOG("screen: can't bind %s", sock_path);
    return sock >= 0;
}

int screen_input_ok(void) { return sock >= 0; }

static int pan_failed;

void screen_show(void) {
    /* turned onto the portrait panel: view (x, y) is panel (H-1-y, x) */
    if (!mem) return;
    uint32_t *page = mem + back * line;
    for (int py = 0; py < VIEW_W; ++py) {
        uint32_t *row = page + py * line;
        /* the top byte is alpha to the Q2's display controller: 0 there shows black (Videos
         * writes 0xffRRGGBB for the same reason) */
        for (int px = 0; px < VIEW_H; ++px) row[px] = 0xff000000u | canvas[VIEW_H - 1 - px][py];
    }
    var.yoffset = back;
    if (ioctl(fb, FBIOPAN_DISPLAY, &var) && !pan_failed++) LOG("screen: the page flip to %u failed", back);
    back = back ? 0 : VIEW_W;
}

void screen_close(void) {
    if (mem && var.yoffset != page0) var.yoffset = page0, ioctl(fb, FBIOPAN_DISPLAY, &var);
    if (mem) munmap(mem, mem_len), mem = 0;
    if (fb >= 0) close(fb), fb = -1;
    if (sock >= 0) close(sock), sock = -1, unlink(sock_path);
}

/* ---- Input ---------------------------------------------------------------------------------- */

static int num(const char **s, int *h) {
    int n = 0, neg = 0;
    while (**s == ' ') ++*s;
    if (h) *h = **s == 'h', *s += *h;
    if (**s == '-') neg = 1, ++*s;
    if (**s < '0' || **s > '9') return -1;
    while (**s >= '0' && **s <= '9') n = n * 10 + *(*s)++ - '0';
    return neg ? -n : n;
}

static int ignored[4]; /* keys, 0 none */
static long long down_at[4]; /* when each was last said to be down */
#define NEW_PRESS_MS 1000 /* a held key's repeats come 258 ms after it, then every 50 ms (q2-pod docs/internals.md) */

void screen_ignore(int key) {
    for (int i = 0; i < 4; ++i)
        if (!ignored[i] || ignored[i] == key) { ignored[i] = key, down_at[i] = mono_ms(); return; }
}

/* key said to be down: a new press when its repeats had stopped, the release to leave out having got lost */
static void pressed(int key) {
    long long now = mono_ms();
    for (int i = 0; i < 4; ++i)
        if (key && ignored[i] == key) {
            if (now - down_at[i] > NEW_PRESS_MS) ignored[i] = 0;
            down_at[i] = now;
        }
}

/* 1 when key's release is one to leave out, this once */
static int was_ignored(int key) {
    for (int i = 0; i < 4; ++i)
        if (key && ignored[i] == key) return ignored[i] = 0, 1;
    return 0;
}

static event_t kept[32]; /* what came during screen_returned's waits */
static int kept_n;

static int event_read(int ms, event_t *e) {
    struct pollfd p = { sock, POLLIN, 0 };
    char msg[64];
    memset(e, 0, sizeof *e);
    if (poll(&p, sock >= 0, ms) <= 0) return 0;
    ssize_t n = recv(sock, msg, sizeof msg - 1, MSG_DONTWAIT);
    if (n <= 0) return 0;
    msg[n] = 0;
    const char *r = msg + 1;
    int h = 0;
    e->kind = msg[0];
    switch (e->kind) {
    case 'k':
    case 't':
        while (*r == ' ') ++r;
        e->act = *r ? *r++ : 0;
        e->a = num(&r, 0), e->b = num(&r, 0);
        if (e->kind == 'k' && e->act == 'd') pressed(e->a);
        if (e->kind == 'k' && e->act == 'u' && was_ignored(e->a)) e->kind = 0;
        break;
    case 'w': e->a = num(&r, 0); break;
    case 'v':
        e->a = num(&r, 0), e->b = num(&r, &h);
        if (h) e->b = -2;
        break;
    default: e->kind = 0;
    }
    return e->kind != 0;
}

int screen_wait(int ms, event_t *e) {
    if (!kept_n) return event_read(ms, e);
    *e = kept[0];
    memmove(kept, kept + 1, (size_t)--kept_n * sizeof *kept);
    return 1;
}

int screen_returned(int ms) {
    event_t e;
    for (long long now = mono_ms(), end = now + ms; now < end; now = mono_ms()) {
        if (!event_read((int)(end - now), &e)) continue;
        if (e.kind == 'k' && e.act == 'u' && e.a == KEY_RETURN) return 1;
        /* full: the wheel's travel gives way, which the run would drop anyway */
        if (kept_n < (int)(sizeof kept / sizeof *kept) - (e.kind == 'w' ? 8 : 0)) kept[kept_n++] = e;
    }
    return 0;
}

/* Q2 Pod's wheel: 448 sixteenths of travel a step at 50% sensitivity (q2-toolbox's input.go
 * reads it the same way), the user's percentage in /mnt/data/config.ini, [Q2POD]
 * WHEELSENSITIVITY. A pause of 140 ms, or a turn the other way, starts the count again. */
#define WHEEL_FINE 16
#define WHEEL_DEFAULT (28 * WHEEL_FINE)
static int wheel_units(void) {
    char *ini = file_get("/mnt/data/config.ini", 0), *s = ini;
    int units = WHEEL_DEFAULT, in = 0;
    for (char *l; s && *s; s += *s == '\n') {
        l = s, s += strcspn(s, "\n");
        int pct;
        if (*l == '[')
            in = !strncmp(l, "[Q2POD]", 7);
        else if (in && sscanf(l, " WHEELSENSITIVITY = %d", &pct) == 1 && pct >= 10 && pct <= 200 &&
                 pct % 10 == 0)
            units = (WHEEL_DEFAULT * 50 + pct / 2) / pct;
    }
    free(ini);
    return units;
}

int wheel_steps(int travel) {
    static int units, carry;
    static long long last;
    long long now = mono_ms();
    if (!units) units = wheel_units();
    if (now - last > 140 || (carry && (travel ^ carry) < 0)) carry = 0;
    last = now;
    if (travel > 200) travel = 200;
    if (travel < -200) travel = -200;
    carry += travel * WHEEL_FINE;
    int ticks = carry / units;
    carry %= units;
    return -ticks; /* travel rises anticlockwise */
}

/* ---- Drawing -------------------------------------------------------------------------------- */

void fill(int x, int y, int w, int h, pix rgb) {
    if (x < 0) w += x, x = 0;
    if (y < 0) h += y, y = 0;
    if (x + w > VIEW_W) w = VIEW_W - x;
    if (y + h > VIEW_H) h = VIEW_H - y;
    for (int j = 0; j < h; ++j)
        for (int i = 0; i < w; ++i) canvas[y + j][x + i] = rgb;
}

void blend_px(int x, int y, pix rgb, int a) {
    if (x < 0 || y < 0 || x >= VIEW_W || y >= VIEW_H || a <= 0) return;
    if (a > 255) a = 255;
    pix d = canvas[y][x], o = 0;
    for (int sh = 0; sh < 24; sh += 8) {
        int dc = (int)(d >> sh & 255), sc = (int)(rgb >> sh & 255);
        o |= (pix)(dc + (sc - dc) * a / 255) << sh;
    }
    canvas[y][x] = o;
}

#define GLASS 80 /* the radius of the glass's corners */
int inset(int y) {
    int d = y < VIEW_H - 1 - y ? y : VIEW_H - 1 - y;
    if (d < 0) d = 0;
    if (d >= GLASS) return 0;
    return (int)ceilf(GLASS - sqrtf((float)(GLASS * GLASS - (GLASS - d) * (GLASS - d))));
}

/* ---- Text ----------------------------------------------------------------------------------- */

#define FONTS "/release/assets/default/raw/fonts/"
#define GLYPHS 512

typedef struct {
    unsigned key; /* the code point, the size and the face; 0 an empty slot */
    short w, h, x0, top;
    float advance;
    unsigned char *bits;
} glyph_t;

static struct {
    stbtt_fontinfo info;
    int ok, up;
    int low, capital, tall, round; /* how high x, H and l stand, and how far o goes past x; the font's units */
} face[2];                         /* regular, bold */
static glyph_t cache[GLYPHS];
static int cached;

static int height(const stbtt_fontinfo *font, int cp) {
    int x0, y0, x1, y1 = 0;
    return stbtt_GetCodepointBox(font, cp, &x0, &y0, &x1, &y1) ? y1 : 0;
}

static int face_open(int bold, const char *path) {
    struct stat st;
    int fd = open(path, O_RDONLY | O_CLOEXEC), down, gap;
    if (fd < 0) return LOG("screen: no font at %s", path), 0;
    void *data =
        fstat(fd, &st) ? MAP_FAILED : mmap(0, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (data == MAP_FAILED) return 0;
    if (!stbtt_InitFont(&face[bold].info, data, stbtt_GetFontOffsetForIndex(data, 0)))
        return munmap(data, (size_t)st.st_size), 0;
    stbtt_GetFontVMetrics(&face[bold].info, &face[bold].up, &down, &gap);
    const stbtt_fontinfo *font = &face[bold].info;
    face[bold].low = height(font, 'x'), face[bold].capital = height(font, 'H'), face[bold].tall = height(font, 'l');
    face[bold].round = height(font, 'o') - face[bold].low;
    return face[bold].ok = 1;
}

int font_open(void) {
    const char *dir = getenv("EARLAB_FONTS"); /* another folder, for tests */
    char path[PATH_N];
    if (!dir || !*dir) dir = FONTS;
    snprintf(path, sizeof path, "%s/bold.ttf", dir), face_open(1, path);
    snprintf(path, sizeof path, "%s/default.ttf", dir);
    return face_open(0, path);
}

/* px's face: the bold one when it is asked for and there */
static int face_of(int px) { return px & BOLD && face[1].ok; }

static unsigned utf8_next(const char **s) {
    const unsigned char *p = (const unsigned char *)*s;
    unsigned c = *p, n = c >= 0xf0 && c < 0xf8 ? 3 : c >= 0xe0 && c < 0xf0 ? 2 : c >= 0xc2 && c < 0xe0 ? 1 : 0;
    if (!c) return 0;
    if (n) {
        unsigned v = c & (0x3fu >> n), k = 1;
        for (; k <= n && (p[k] & 0xc0) == 0x80; ++k) v = v << 6 | (p[k] & 0x3f);
        if (k > n) return *s += n + 1, v;
    }
    return *s += 1, c;
}

/* Letters fitted to the pixels. At these sizes a stroke is a pixel or two wide: left where the outline has it, it
 * smears over its neighbours. So the heights letters share (the line, x's, H's, l's) are moved to whole pixels, and
 * each upright stem to start on one and to be a whole number wide where that is near. What lies between moves
 * along with them. */
#define FITS 12
typedef struct {
    float from[FITS], to[FITS];
    int n;
} fit_t;

static void fit_add(fit_t *fit, float from, float to) { /* in order, and never folding back */
    if (fit->n == FITS || (fit->n && from < fit->from[fit->n - 1] + 0.01f)) return;
    if (fit->n && to < fit->to[fit->n - 1]) to = fit->to[fit->n - 1];
    fit->from[fit->n] = from, fit->to[fit->n++] = to;
}

static float fit_at(const fit_t *fit, float v) { /* past either end, moved as the end is */
    int last = fit->n - 1, i = 0;
    if (last < 0) return v;
    if (v <= fit->from[0]) return v + fit->to[0] - fit->from[0];
    if (v >= fit->from[last]) return v + fit->to[last] - fit->from[last];
    while (v > fit->from[i + 1]) ++i;
    return fit->to[i] + (v - fit->from[i]) * (fit->to[i + 1] - fit->to[i]) / (fit->from[i + 1] - fit->from[i]);
}

static fit_t fit_heights(int bold, float sc) {
    fit_t fit = { .n = 0 };
    float low = (float)face[bold].low * sc, capital = (float)face[bold].capital * sc, tall = (float)face[bold].tall * sc;
    float past = (float)face[bold].round * sc * 1.05f; /* a round letter's: flattened onto the straight ones' */
    fit_add(&fit, -past, 0), fit_add(&fit, 0, 0);
    fit_add(&fit, low, roundf(low)), fit_add(&fit, low + past, roundf(low));
    fit_add(&fit, capital, roundf(capital));
    if (tall > capital + 0.3f) fit_add(&fit, tall, roundf(tall));
    else fit_add(&fit, capital + past, roundf(capital));
    return fit;
}

static int by_value(const void *a, const void *b) {
    float left = *(const float *)a, right = *(const float *)b;
    return (left > right) - (left < right);
}

/* The upright stems: a TrueType outline goes up a stroke's left side and down its right one. low: x's height. */
static fit_t fit_stems(const stbtt_vertex *v, int n, float sc, float low) {
    enum { SIDES = 16 };
    fit_t fit = { .n = 0 };
    float left[SIDES], right[SIDES], x = 0, y = 0, end = -1e9f;
    int lefts = 0, rights = 0;
    for (int i = 0; i < n; ++i) {
        float was_x = x, was_y = y;
        x = (float)v[i].x * sc, y = (float)v[i].y * sc;
        if (v[i].type != STBTT_vline || fabsf(x - was_x) > 0.05f || fabsf(y - was_y) < low * 0.45f) continue;
        if (y > was_y && lefts < SIDES) left[lefts++] = x;
        if (y < was_y && rights < SIDES) right[rights++] = x;
    }
    qsort(left, (size_t)lefts, sizeof *left, by_value), qsort(right, (size_t)rights, sizeof *right, by_value);
    for (int i = 0, k = 0; i < lefts; ++i) {
        while (k < rights && right[k] <= left[i]) ++k;
        if (k == rights) break;
        float wide = right[k] - left[i], at = roundf(left[i]);
        if (left[i] < end || wide > low * 0.45f) continue; /* inside the last stem, or a letter's width, not a stroke's */
        if (fit.n) at = fmaxf(at, fit.to[fit.n - 1] + 1);  /* a pixel between two stems at least */
        fit_add(&fit, left[i], at);
        fit_add(&fit, right[k], at + (wide < 1.35f ? 1 : wide < 1.6f ? wide : roundf(wide)));
        end = right[k];
    }
    return fit;
}

/* the glyph drawn from its fitted outline */
static void glyph_draw(glyph_t *g, int bold, int index, float sc) {
    enum { FINE = 16 }; /* a pixel's parts, in the outline's whole numbers: 255 px of them fit */
    const stbtt_fontinfo *font = &face[bold].info;
    stbtt_vertex *v;
    int n = stbtt_GetGlyphShape(font, index, &v);
    if (n <= 0) return;
    fit_t across = fit_stems(v, n, sc, (float)face[bold].low * sc), up = fit_heights(bold, sc);
    float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
    for (int i = 0; i < n; ++i) {
        for (int k = 0; k < (v[i].type == STBTT_vcurve ? 2 : 1); ++k) { /* the point, and a curve's control */
            stbtt_vertex_type *px = k ? &v[i].cx : &v[i].x, *py = k ? &v[i].cy : &v[i].y;
            float x = fit_at(&across, (float)*px * sc), y = fit_at(&up, (float)*py * sc);
            x0 = fminf(x0, x), x1 = fmaxf(x1, x), y0 = fminf(y0, y), y1 = fmaxf(y1, y);
            *px = (stbtt_vertex_type)lroundf(x * FINE), *py = (stbtt_vertex_type)lroundf(y * FINE);
        }
    }
    int left = (int)floorf(x0 + 0.02f), top = (int)floorf(-y1 + 0.02f);
    g->x0 = (short)left, g->top = (short)top;
    g->w = (short)((int)ceilf(x1 - 0.02f) - left), g->h = (short)((int)ceilf(-y0 - 0.02f) - top);
    if (g->w > 0 && g->h > 0 && (g->bits = calloc((size_t)g->w * (size_t)g->h, 1))) {
        stbtt__bitmap to = { g->w, g->h, g->w, g->bits };
        stbtt_Rasterize(&to, 0.2f, v, n, 1.0f / FINE, 1.0f / FINE, 0, 0, left, top, 1, 0);
    } else
        g->w = g->h = 0;
    stbtt_FreeShape(font, v);
}

static const glyph_t *glyph(unsigned cp, int px) {
    static const glyph_t none;
    int bold = face_of(px);
    const stbtt_fontinfo *font = &face[bold].info;
    px &= ~BOLD;
    if (!face[bold].ok || px < 4 || px > 255) return &none;
    if (bold && !stbtt_FindGlyphIndex(font, (int)cp)) return glyph(cp, px); /* the bold face has no Chinese, Japanese or Korean */
    unsigned key = cp | (unsigned)px << 21 | (unsigned)bold << 30 | 1u << 31, at = key * 2654435761u % GLYPHS;
    for (; cache[at].key; at = (at + 1) % GLYPHS)
        if (cache[at].key == key) return &cache[at];
    if (cached >= GLYPHS * 3 / 4) { /* full: emptied whole (a screen of text is far less) */
        for (int i = 0; i < GLYPHS; ++i) free(cache[i].bits);
        memset(cache, 0, sizeof cache), cached = 0;
        at = key * 2654435761u % GLYPHS;
    }
    glyph_t *g = &cache[at];
    float sc = stbtt_ScaleForPixelHeight(font, (float)px);
    int index = stbtt_FindGlyphIndex(font, (int)cp), adv, lsb;
    stbtt_GetGlyphHMetrics(font, index, &adv, &lsb);
    g->key = key, g->advance = roundf((float)adv * sc); /* whole pixels, as Q2 Pod's: letters stand evenly apart */
    glyph_draw(g, bold, index, sc);
    ++cached;
    return g;
}

int text_w(const char *s, int px) {
    float w = 0;
    for (unsigned cp; (cp = utf8_next(&s));) w += glyph(cp, px)->advance;
    return (int)(w + 0.5f);
}

void text_at(int x, int y, const char *s, int px, pix rgb) {
    int bold = face_of(px);
    if (!face[bold].ok) return;
    float pen = (float)x, sc = stbtt_ScaleForPixelHeight(&face[bold].info, (float)(px & ~BOLD));
    int base = y + (int)((float)face[bold].up * sc + 0.5f);
    for (unsigned cp; (cp = utf8_next(&s));) {
        const glyph_t *g = glyph(cp, px);
        int gx = (int)floorf(pen + 0.5f) + g->x0, gy = base + g->top;
        for (int k = 0; k < g->h; ++k)
            for (int i = 0; i < g->w; ++i) blend_px(gx + i, gy + k, rgb, g->bits[k * g->w + i]);
        pen += g->advance;
    }
}

#define DOTS "\xe2\x80\xa6"
const char *text_fit(const char *s, int px, int w, char *out, int n) {
    if (text_w(s, px) <= w && (int)strlen(s) < n) return strcpy(out, s);
    int used = text_w(DOTS, px);
    const char *p = s, *end = s;
    float pen = (float)used;
    for (unsigned cp; (cp = utf8_next(&p));) {
        pen += glyph(cp, px)->advance;
        if (pen > (float)w || (int)(p - s) + (int)sizeof DOTS > n) break;
        if (cp != ' ') end = p;
    }
    snprintf(out, (size_t)n, "%.*s%s", (int)(end - s), s, DOTS);
    return out;
}
