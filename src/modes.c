/* The modes (modes.h). Q 1.41 is an octave wide (Toole & Olive: the Q sets audibility, so a level
 * names it); third octaves take Q 4.32, at their exact centres, 1000 * 2^(k/3) Hz. Peaks start at
 * +12 dB; dips, which Bucklein found much harder to hear, start easier, at -15 dB, and may go to -18.
 * Every number here is a starting value, to be tuned by testing on the Q2. */
#include "modes.h"
#include "words.h"
#include "earlab.h"
#include <string.h>

#define OCT { 31.25, 62.5, 125, 250, 500, 1000, 2000, 4000, 8000, 16000 }
#define OCT_L { "31", "63", "125", "250", "500", "1k", "2k", "4k", "8k", "16k" }
/* big steps of 3 dB until two reversals, then 1.5 dB: every level a multiple of 1.5 */
#define PEAKS { 12, 3, 12, 3, 1.5 }
#define DIPS { 15, 3, 18, 3, 1.5 }
/* the words' level: a peak's or a shelf's gain, a tilt's span; from 9 dB, as most of Attune's
 * sliders go no further than a few dB */
#define WORDS_RULES { 9, 1.5, 12, 3, 1.5 }
#define THIRD_LO { 62.5, 78.7451, 99.2126, 125, 157.490, 198.425, 250 }, { "63", "80", "100", "125", "160", "200", "250" }
#define THIRD_MID { 500, 629.961, 793.701, 1000, 1259.92, 1587.40, 2000 }, { "500", "630", "800", "1k", "1.25k", "1.6k", "2k" }
#define THIRD_HI { 2519.84, 3174.80, 4000, 5039.68, 6349.60, 8000, 10079.4 }, { "2.5k", "3.15k", "4k", "5k", "6.3k", "8k", "10k" }

const drill_t MODES[] = {
    { "peakdip", "Peak or dip?", "8 octave bands", "peakdip", "octave", MODE_PEAKDIP, 0, 8,
      { 62.5, 125, 250, 500, 1000, 2000, 4000, 8000 }, { "63", "125", "250", "500", "1k", "2k", "4k", "8k" },
      1.41, 1, { 12, 1.5, 12, 3, 1.5 }, { 0 } },
    { "peak3", "Find the peak", "Low, mid or high", "band-peak", "3", MODE_BAND, 1, 3,
      { 125, 1000, 8000 }, { "Low", "Mid", "High" }, 1.41, 1, PEAKS, { 0 } },
    { "peakoct", "Find the peak", "10 octave bands", "band-peak", "octave", MODE_BAND, 1, 10, OCT, OCT_L, 1.41, 1,
      PEAKS, { 0 } },
    { "peak3lo", "Find the peak", "Bass in fine steps, 63\xe2\x80\x93" "250 Hz", "band-peak", "third-low", MODE_BAND, 1, 7,
      THIRD_LO, 4.32, 1 / 3.0, PEAKS, { 0 } },
    { "peak3mid", "Find the peak", "Mids in fine steps, 500 Hz\xe2\x80\x93" "2 kHz", "band-peak", "third-mid", MODE_BAND, 1, 7,
      THIRD_MID, 4.32, 1 / 3.0, PEAKS, { 0 } },
    { "peak3hi", "Find the peak", "Treble in fine steps, 2.5\xe2\x80\x93" "10 kHz", "band-peak", "third-high", MODE_BAND, 1, 7,
      THIRD_HI, 4.32, 1 / 3.0, PEAKS, { 0 } },
    { "dip3", "Find the dip", "Low, mid or high", "band-dip", "3", MODE_BAND, -1, 3,
      { 125, 1000, 8000 }, { "Low", "Mid", "High" }, 1.41, 1, DIPS, { 0 } },
    { "dipoct", "Find the dip", "10 octave bands", "band-dip", "octave", MODE_BAND, -1, 10, OCT, OCT_L, 1.41, 1, DIPS, { 0 } },
    { "dip3lo", "Find the dip", "Bass in fine steps, 63\xe2\x80\x93" "250 Hz", "band-dip", "third-low", MODE_BAND, -1, 7,
      THIRD_LO, 4.32, 1 / 3.0, DIPS, { 0 } },
    { "dip3mid", "Find the dip", "Mids in fine steps, 500 Hz\xe2\x80\x93" "2 kHz", "band-dip", "third-mid", MODE_BAND, -1, 7,
      THIRD_MID, 4.32, 1 / 3.0, DIPS, { 0 } },
    { "dip3hi", "Find the dip", "Treble in fine steps, 2.5\xe2\x80\x93" "10 kHz", "band-dip", "third-high", MODE_BAND, -1, 7,
      THIRD_HI, 4.32, 1 / 3.0, DIPS, { 0 } },
    /* each level's words mix both ends, so an answer can't lean on boost or cut alone, except the
     * boosts' and the cuts' levels, which ask where */
    { "words4", "Name the change", "4 basic words", "name", "4", MODE_WORD, 0, 4, { 0 }, { 0 }, 0, 0, WORDS_RULES,
      { W_FULLER, W_THINNER, W_BRIGHTER, W_DARKER } },
    { "words8", "Name the change", "8 words in opposite pairs", "name", "opposites", MODE_WORD, 0, 8, { 0 }, { 0 }, 0, 0,
      WORDS_RULES, { W_FULLER, W_THINNER, W_WARMER, W_CLEARER, W_BRIGHTER, W_DARKER, W_MORE_AIR, W_LESS_AIR } },
    { "wordsup", "Name the change", "9 words for boosts", "name", "boosts", MODE_WORD, 0, 9, { 0 }, { 0 }, 0, 0,
      WORDS_RULES,
      { W_MORE_RUMBLE, W_FULLER, W_WARMER, W_BOXY, W_NASAL, W_MORE_PRESENCE, W_EDGIER, W_SIBILANT, W_MORE_AIR } },
    { "wordsdown", "Name the change", "8 words for cuts", "name", "cuts", MODE_WORD, 0, 8, { 0 }, { 0 }, 0, 0,
      WORDS_RULES,
      { W_LESS_RUMBLE, W_THINNER, W_CLEARER, W_LESS_PRESENCE, W_SMOOTHER, W_LESS_SIBILANT, W_LESS_AIR, W_DARKER } },
};
const int MODE_COUNT = sizeof MODES / sizeof *MODES;

int choice_step(const drill_t *m, int sel, int n, int nchoice) {
    int s = sel + n, stops = nchoice + 1;
    if (m->kind == MODE_BAND) return (s % stops + stops) % stops;
    return s < 0 ? 0 : s > nchoice ? nchoice : s;
}

int catch_next(unsigned *seed, int done, int last) {
    return done > 0 && !last && rand_next(seed) % CATCH_EVERY == 0;
}

const drill_t *mode_find(const char *key) {
    for (int i = 0; key && i < MODE_COUNT; ++i)
        if (!strcmp(MODES[i].key, key)) return &MODES[i];
    return 0;
}

int mode_choices(const drill_t *m, const char **label) {
    if (m->kind == MODE_PEAKDIP) {
        label[0] = "Peak", label[1] = "Dip";
        return 2;
    }
    for (int i = 0; i < m->n; ++i) label[i] = m->kind == MODE_WORD ? WORD[m->word[i]].word : m->label[i];
    return m->n;
}
