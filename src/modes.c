/* The modes (modes.h). Q 1.41 is an octave wide (Toole & Olive: the Q sets audibility, so a level
 * names it); third octaves take Q 4.32, at their exact centres, 1000 * 2^(k/3) Hz. Peaks start at +12 dB (Bucklein: peaks are the easier
 * kind). Every number here is a starting value, to be tuned by testing on the Q2. */
#include "modes.h"
#include <string.h>

#define OCT { 31.25, 62.5, 125, 250, 500, 1000, 2000, 4000, 8000, 16000 }
#define OCT_L { "31", "63", "125", "250", "500", "1k", "2k", "4k", "8k", "16k" }
/* big steps of 3 dB until two reversals, then 1.5 dB: every level a multiple of 1.5 */
#define PEAKS { 12, 3, 12, 3, 1.5 }

const drill_t MODES[] = {
    { "peakdip", "Peak or dip?", "octave bands", "peakdip", "octave", MODE_PEAKDIP, 0, 8,
      { 62.5, 125, 250, 500, 1000, 2000, 4000, 8000 }, { "63", "125", "250", "500", "1k", "2k", "4k", "8k" },
      1.41, 1, { 12, 1.5, 12, 3, 1.5 } },
    { "peak3", "Which band: peaks", "3 bands: low, mid, high", "band-peak", "3", MODE_BAND, 1, 3,
      { 125, 1000, 8000 }, { "Low", "Mid", "High" }, 1.41, 1, PEAKS },
    { "peakoct", "Which band: peaks", "octave bands", "band-peak", "octave", MODE_BAND, 1, 10, OCT, OCT_L, 1.41, 1,
      PEAKS },
    { "peak3lo", "Which band: peaks", "third octaves, 63 to 250 Hz", "band-peak", "third-low", MODE_BAND, 1, 7,
      { 62.5, 78.7451, 99.2126, 125, 157.490, 198.425, 250 }, { "63", "80", "100", "125", "160", "200", "250" },
      4.32, 1 / 3.0, PEAKS },
    { "peak3mid", "Which band: peaks", "third octaves, 500 Hz to 2 kHz", "band-peak", "third-mid", MODE_BAND, 1, 7,
      { 500, 629.961, 793.701, 1000, 1259.92, 1587.40, 2000 }, { "500", "630", "800", "1k", "1.25k", "1.6k", "2k" },
      4.32, 1 / 3.0, PEAKS },
    { "peak3hi", "Which band: peaks", "third octaves, 2.5 to 10 kHz", "band-peak", "third-high", MODE_BAND, 1, 7,
      { 2519.84, 3174.80, 4000, 5039.68, 6349.60, 8000, 10079.4 }, { "2.5k", "3.15k", "4k", "5k", "6.3k", "8k", "10k" },
      4.32, 1 / 3.0, PEAKS },
};
const int MODE_COUNT = sizeof MODES / sizeof *MODES;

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
    for (int i = 0; i < m->n; ++i) label[i] = m->label[i];
    return m->n;
}
