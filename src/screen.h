/* Adapted from q2-attune v1.2.0 (src/screen.h). */
/* The full-screen run's screen and input: Q2 Pod's framebuffer and the datagrams on
 * tmp_dir/q2-ear-lab.input.sock (q2-pod docs/internals.md, Card games), and what the runs draw with. */
#ifndef SCREEN_H
#define SCREEN_H
#include <stddef.h>
#include <stdint.h>

/* The view: the panel turned, 375 x 320, as Q2 Pod's touches count it. */
#define VIEW_W 375
#define VIEW_H 320
typedef uint32_t pix; /* 0xRRGGBB */
extern pix canvas[VIEW_H][VIEW_W];

/* 1 when the framebuffer and the input socket are open. */
int screen_open(void);
int screen_listen(void); /* the input socket alone; screen_open's */
void screen_show(void); /* the canvas, onto the panel */
void screen_close(void);

/* A datagram: k d|u CODE, w N, t d|m|u X Y, or v LEVEL [GAIN]. */
enum { KEY_RETURN = 170, KEY_PLAY = 171, KEY_CENTRE = 218, KEY_PREV = 222, KEY_NEXT = 223 };
typedef struct {
    char kind;   /* 'k', 'w', 't', 'v'; 0 none */
    char act;    /* 'd', 'u', 'm' */
    int a, b, c; /* k: the code; w: the travel; t: x, y; v: the level, then the gain (-1 none, on the
                  * jack; -2 for hNN, which a USB DAC applies) */
} event_t;
/* Waits up to ms for one; 1 with it in e, 0 none (or a signal). */
int screen_wait(int ms, event_t *e);
/* For a wait outside the run's loop: up to ms, 1 as soon as Return was let go. Everything else that comes is kept
 * for screen_wait. */
int screen_returned(int ms);
void screen_ignore(int key); /* its next release isn't given: the press was dropped (run_drain) */
/* A wheel's travel as steps of the Q2's own wheel at the user's sensitivity: + is clockwise. */
int wheel_steps(int travel);
/* The input socket's path, for the volume's answers (bound by screen_open). */
int screen_input_ok(void);

/* ---- Drawing on the canvas: flat colours, text with the Q2's own font ---------------------- */

void fill(int x, int y, int w, int h, pix rgb);
void blend_px(int x, int y, pix rgb, int alpha); /* alpha 0-255 */

int font_open(void); /* 1 when the font could be read; the bold one beside it too, else the same */
#define BOLD 0x100   /* or'd to a size below: that size in bold */
int text_w(const char *s, int px);
void text_at(int x, int y, const char *s, int px, pix rgb); /* y: the top of the line */
/* s cut to w pixels with an ellipsis, into out */
const char *text_fit(const char *s, int px, int w, char *out, int n);

/* ---- ui.c: what the full-screen runs draw alike ------------------------------------------- */

#include "dsp.h"
/* The colours, from the theme's pop-ups (Q2_POPUP) when Q2 Pod gives them, else these: black,
 * white text, light greys (small grey text must stay readable on the Q2's screen), a blue accent. theme_init sets them; the rest are mixes of the background and text. */
typedef struct { pix bg, text, dim, hint, grid, axis, sel, box, accent, on_accent, card, card_sel, card_accent, track, veil; } theme_t;
extern theme_t theme;
void theme_init(void); /* from Q2_POPUP; logs what it took */
void theme_set(pix bg, pix text, pix pick, pix pick_text); /* the rest mixed from these, readable */
double theme_contrast(pix a, pix b); /* WCAG's contrast ratio, 1 to 21 */
#define BG (theme.bg)
#define TEXT (theme.text)
#define DIM (theme.dim)
#define HINT (theme.hint) /* the footer: brighter than DIM, small as it is */
#define GRID (theme.grid)
#define AXIS (theme.axis)
#define SEL (theme.sel)
#define BOX (theme.box) /* a box over the screen, such as the volume's */
#define ACCENT (theme.accent)
#define ON_ACCENT (theme.on_accent) /* text and marks over ACCENT */
#define CARD (theme.card)           /* a card, the selected one, and the accent on one (track: a bar's; veil: what a screen is greyed with under a box) */
#define CARD_SEL (theme.card_sel)
#define CARD_ACCENT (theme.card_accent)

#define ROW_Y 124 /* the list: VISIBLE rows of ROW_H from here, then the hint line, which the
                   * glass's corners leave room for only in the middle */
#define ROW_H 28
#define VISIBLE 6
#define HINT_Y (ROW_Y + VISIBLE * ROW_H + 4)
#define CURVE_Y 46
#define CURVE_H 72

void centred(int y, const char *s, int px, pix rgb, int w);
/* The title, and under it sub (TEXT when bright, else DIM). */
void header(const char *title, const char *sub, int bright);
void footer(const char *hint);
/* msg's words wrapped to lines w px wide at px (a \n breaks a line too), max at most; how many. */
int wrap(const char *msg, int px, int w, char (*lines)[160], int max);
/* A scroll box's up and down arrows, w wide, one over the other, centred on (cx, cy). */
void spin_arrows(int cx, int cy, int w, pix c);
/* A run's note (why nothing plays), wrapped to three lines from y. */
void note_draw(int y, const char *msg);
/* A message in a box over the middle, framed in the accent, wrapped to three lines; what is before a \n in bold. */
void popup(const char *msg);
/* The volume, 0-100, in a box over the middle, while it changes. */
void volume_box(int level);
/* p's response from 20 Hz to 20 kHz, +-12 dB, in the accent colour or grey; dots (n of them,
 * may be 0) marked at f[i], db[i]. */
void curve(const preset_t *p, double rate, int grey, const double *f, const double *db, int n);
/* Another response over the last curve's grid. */
void curve_over(const preset_t *p, int grey);
/* "+1.5 dB", "-2.0 dB" (a real minus), "0 dB" */
void db_text(double v, char *out, size_t n);

/* The full screens. A graph is on top, and only what a key or the wheel acts on is on a card of its own: text on
 * one would look like a button. */
typedef struct {
    double lo, hi, zero, v; /* a bar from lo to hi, filled from zero to v */
} bar_t;
enum { LEFT, MIDDLE, RIGHT };
/* s on the line whose middle is cy: its left end, middle or right end at x */
void text_mid(int x, int cy, int align, const char *s, int px, pix rgb);
void round_rect(float x, float y, float w, float h, float r, pix rgb); /* its edge smooth */
void card(int x, int y, int w, int h, int r, int sel);                /* sel: lighter, outlined in the accent */
/* p's response on a card, from 20 Hz to 20 kHz, +-9 dB or as many times that as it takes, in the accent or grey;
 * without, when not 0, is another as a thin line behind it; n dots at f Hz and db. */
void graph(int x, int y, int w, int h, const preset_t *p, const preset_t *without, double rate, int grey,
           const double *f, const double *db, int n);
/* Over a card, from it toward the text: a scale's lines, and its middle or end one and what is thin and grey */
#define CARD_LINE 28
#define CARD_MID 77
void line_over(int x, int y, int w, int h, int strength);
/* The line through y[0..w) from x, half as thick as half says, smooth */
void trace(int x, const float *y, int w, float half, pix rgb, int strength);
/* A bar round cy, thick high; a knob on it of that radius, 0 none */
void value_bar(int x, int cy, int w, int thick, int knob, const bar_t *bar);
#define EDGE 16 /* the cards' left, which the glass's corners leave free from CARDS_TOP to 296 */
#define WIDE (VIEW_W - 2 * EDGE)
#define CARDS_TOP 34
void page_title(const char *title, const char *corner); /* corner: small, on its right; 0 none */
void option_card(int y, int h, int sel, const char *name, const char *val); /* a wide one; val 0: none */
void key_card(int x, int y, int w, int h, const char *name, const char *key, pix rgb); /* what a key does, and the key */
int para(int y, const char *msg); /* msg wrapped on a wide card from line y, a line each 19: where the next would go */
void side_cards(int y, int h, int b); /* A and B: the side playing filled with the accent */
void load_page(const char *title, const char *what);                  /* a run getting its music ready, shown at once */
void fail_page(const char *title, const char *what, const char *why); /* nothing to do but leave */
/* The page of one value, under a graph's card 142 high: the value large, its bar, and what its ends are */
void value_card(const char *val, const bar_t *bar, const char *low, const char *high);

#endif
