/* Adapted from q2-attune v1.2.0 (src/theme.c). */
/* The full-screen runs' colours (screen.h's theme_t), from the theme's pop-up colours Q2 Pod hands
 * a run in Q2_POPUP (q2-pod docs/librespot.md; patch/games.c popup_env): "<style> <box> <frame>
 * <title> <text> <pick> <pick_text>", RRGGBB as the screen shows them, in Light Mode too, then more
 * fields to ignore. Whatever they are, what Ear Lab draws stays readable: its greys are mixed from
 * the background toward the text until they reach a contrast ratio (WCAG's), and the accent and
 * the text on it likewise. No screen here, so the checks run it on the host. */
#include "screen.h"
#include "earlab.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

theme_t theme = { 0x000000, 0xffffff, 0xbdbdbd, 0xdcdcdc, 0x262626, 0x4a4a4a, 0x2a2a2a, 0x161616,
                  0x2670d2, 0xffffff, 0x2a2a2a, 0x3b3b3b, 0x2670d2, 0x4c4c4c, 0x141414 };

static pix mix(pix a, pix b, double t) { /* a toward b by t */
    pix o = 0;
    for (int sh = 0; sh <= 16; sh += 8) {
        double x = (a >> sh & 255) + ((int)(b >> sh & 255) - (int)(a >> sh & 255)) * t;
        o |= (pix)lround(x) << sh;
    }
    return o;
}

static double lin(int c) { /* sRGB to linear light */
    double v = c / 255.0;
    return v <= 0.04045 ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4);
}

double theme_contrast(pix a, pix b) {
    double la = 0.2126 * lin(a >> 16 & 255) + 0.7152 * lin(a >> 8 & 255) + 0.0722 * lin(a & 255);
    double lb = 0.2126 * lin(b >> 16 & 255) + 0.7152 * lin(b >> 8 & 255) + 0.0722 * lin(b & 255);
    return (fmax(la, lb) + 0.05) / (fmin(la, lb) + 0.05);
}

/* bg toward text from t on, until it reads at ratio[i] against on[i] for each of the n */
static pix grey(pix bg, pix text, double t, int n, const pix *on, const double *ratio) {
    for (;; t += 0.02) {
        pix c = mix(bg, text, fmin(t, 1));
        int ok = 1;
        for (int i = 0; i < n; ++i) ok &= theme_contrast(c, on[i]) >= ratio[i];
        if (ok || t >= 1) return c;
    }
}

/* the better of black and white on c */
static pix ink_on(pix c) { return theme_contrast(c, 0) >= theme_contrast(c, 0xffffff) ? 0x000000 : 0xffffff; }

/* pick, moved toward text until it stands out from on */
static pix stand_out(pix pick, pix text, pix on) {
    pix c = pick;
    for (double t = 0.1; theme_contrast(c, on) < 3 && t <= 1; t += 0.1) c = mix(pick, text, t);
    return c;
}

void theme_set(pix bg, pix text, pix pick, pix pick_text) {
    theme.bg = bg, theme.text = text;
    /* the faint ones: lines and fills, no text on them but the selected row's */
    theme.grid = mix(bg, text, 0.15), theme.axis = mix(bg, text, 0.30);
    theme.sel = mix(bg, text, 0.16), theme.box = mix(bg, text, 0.09);
    /* dim: status lines, the curve's and the chart's labels; hint: subtitles, footers, notes.
     * WCAG's AAA (7:1) at least, and hint brighter still (10:1, as far as the text goes): the
     * screen is small and held at arm's length, and AA's 4.5 read as barely there on the Q2 */
    theme.dim = grey(bg, text, 0.7, 2, (pix[]){ bg, theme.sel }, (double[]){ 7, 7 });
    theme.hint = grey(bg, text, 0.8, 3, (pix[]){ bg, theme.box, theme.sel }, (double[]){ 10, 10, 7 });
    /* the accent: the theme's pick, moved toward the text until it stands out from the
     * background (a pale accent on Light Mode's paper deepens, keeping its hue) */
    theme.accent = stand_out(pick, text, bg);
    /* and when the theme's own text almost reads on it, a little deeper, sooner than black text */
    if (theme_contrast(pick_text, theme.accent) >= 3)
        for (double t = 0; t <= 0.3; t += 0.02) {
            pix deep = mix(theme.accent, 0, t);
            if (theme_contrast(deep, bg) < 3) break;
            if (theme_contrast(pick_text, deep) < 4.5) continue;
            theme.accent = deep;
            break;
        }
    theme.on_accent = theme_contrast(pick_text, theme.accent) >= 4.5 ? pick_text : ink_on(theme.accent);
    /* a card stands out from the background by its fill alone: black takes more of it than a grey does, and paper less */
    int light = theme_contrast(bg, 0) > theme_contrast(bg, 0xffffff);
    theme.card = mix(bg, text, light ? 0.06 : theme_contrast(bg, 0) < 1.1 ? 0.165 : 0.10);
    theme.card_accent = stand_out(theme.accent, text, theme.card);
    theme.track = mix(theme.card, text, 0.16);
    theme.veil = mix(bg, text, light ? 0.5 : 0.08);
    theme.card_sel = light ? mix(theme.card, theme.accent, 0.14) : mix(theme.card, text, 0.08);
}

void theme_init(void) {
    const char *env = getenv("Q2_POPUP");
    char style[16];
    unsigned box, frame, title, text, pick, pick_text;
    if (!env || sscanf(env, "%15s %6x %6x %6x %6x %6x %6x", style, &box, &frame, &title, &text, &pick,
                       &pick_text) != 7) {
        theme_set(0x000000, 0xffffff, 0x2670d2, 0xffffff);
        LOG("theme: none from Q2 Pod, Ear Lab's own");
        return;
    }
    /* the title's colour is the theme's strongest ink (text is its unchosen rows', grey in
     * Minimal and Modern); text when the title's can't be read */
    pix ink = theme_contrast(title, box) >= theme_contrast(text, box) ? title : text;
    if (theme_contrast(ink, box) < 7) ink = ink_on(box); /* even so too faint: black or white */
    theme_set(box, ink, pick, pick_text);
    LOG("theme: %s, background %06x, text %06x, accent %06x", style, theme.bg, theme.text, theme.accent);
}
