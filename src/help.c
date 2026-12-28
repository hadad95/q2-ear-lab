/* How it works (help.h). */
#include "help.h"
#include "earlab.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const help_t HELP[] = {
    { HELP_INTRO, "Getting started", "A and B, answering, your score, volume", 4, {
      { "A and B",
        "A is the music as it is. B usually has a change. Play/Pause switches between them at the same spot. "
        "They're always equally loud, so listen to the tone, not the volume. Sound source, in Training, picks the music." },
      { "Answering",
        "Turn the wheel to pick, press Centre to answer. Hear no difference? Answer No change. A right "
        "answer makes the next change smaller, a wrong one bigger. About 7 in 10 right is normal." },
      { "Your score",
        "It's the smallest change you can hear, in dB. Smaller is better. A training ends by itself "
        "once your score settles." },
      { "Volume",
        "Use < and > for a comfortable level, like everyday listening, and keep it the same each time. "
        "Your Q2's EQ is off while you train." } }, 0 },
    { "peakdip", "Peak or dip?", "Turned up or down", 1, {
      { "Peak or dip?",
        "Part of the sound in B is turned up or down. Did B gain something (a peak) or lose something "
        "(a dip)?" } }, 0 },
    { "peak", "Find the peak", "Which range was turned up", 1, {
      { "Find the peak",
        "One range in B is turned up. Find which: low, mid or high, or the exact band at harder levels. "
        "Listen for what stands out." } }, 0 },
    { "dip", "Find the dip", "Which range was turned down", 1, {
      { "Find the dip",
        "One range in B is turned down. Dips are harder to hear than peaks: listen for what's missing, "
        "not what's added." } }, 0 },
    { "words", "Name the change", "Picking the word", 1, {
      { "Name the change",
        "B sounds different in a way one word describes: warmer, brighter, boxy\xe2\x80\xa6 Pick the word "
        "that fits best." } }, 0 },
    { "fixit", FIXIT_TITLE, "Finding and undoing a hidden change", 2, {
      { FIXIT_TITLE,
        "B has a hidden peak or dip. Use your own EQ to undo it, until B sounds like A. Turn the wheel "
        "to choose Frequency or Gain, press Centre to change it, and Centre again when done. Then "
        "choose Check." },
      { "Finding it: sweep",
        "If B has too much of something, start with a 9 dB cut. If something's missing, try a 9 dB boost. "
        "Then move the frequency until B sounds most like A, and fine-tune the gain. Turn fast to jump, "
        "slowly for small steps." } }, 0 },
    { "graph", "Hear a graph", "What EQ curves sound like", 1, {
      { "Hear a graph",
        "Turn the wheel to pick an EQ curve, then switch A and B to hear what that shape sounds like. "
        "Practice only, no score." } }, 0 },
    { "listen", "A/B check", "Flat against test EQs", 1, {
      { "A/B check",
        "Compare the music as it is with a few test EQs. The first, \"No change\", lets you check that "
        "switching is silent and seamless." } }, 0 },
    { "calibrate", "Calibrate", "Matching the EQ to your IEMs", 2, {
      { "Calibrate",
        "Your IEMs and ears make some treble bands louder than others. You hear two sounds: say if the "
        "second was louder, quieter or the same. It takes about 5 minutes." },
      { "What it changes",
        "Your answers become an EQ that evens out the treble. It's saved in your current profile, and "
        "Strength sets how much of it you hear. Your music doesn't change until you choose Apply." } }, 1 },
    { "tuning", "Tuning sliders", "Shaping the sound", 2, {
      { "Tuning sliders",
        "Each slider changes one quality, such as Vocals or Air, while your song plays. Press "
        "Centre on a slider to change it. When you like the sound, scroll down and choose Apply to use it for all "
        "your music." },
      { "More options",
        "Hold Play/Pause in Tuning sliders. Turn EQ preview off to hear the song "
        "without your EQ, at the same volume. You can also reset your sliders or save them to the EQ folder." } }, 1 },
};
const int HELP_COUNT = sizeof HELP / sizeof *HELP;

const help_t *help_find(const char *key) {
    for (int i = 0; key && i < HELP_COUNT; ++i)
        if (!strcmp(HELP[i].key, key)) return &HELP[i];
    return 0;
}

const char *help_key(const drill_t *m) {
    if (m->kind == MODE_PEAKDIP) return "peakdip";
    if (m->kind == MODE_WORD) return "words";
    return m->sign < 0 ? "dip" : "peak";
}

static char *seen_read(void) {
    char path[PATH_N];
    snprintf(path, sizeof path, "%s/" HELP_FILE, app_dir);
    return file_get(path, 0);
}

int help_seen(const char *key) {
    char *s = seen_read(), *line, *save = 0;
    int found = 0;
    for (line = s ? strtok_r(s, "\r\n", &save) : 0; line && !found; line = strtok_r(0, "\r\n", &save))
        found = !strcmp(line, key);
    free(s);
    return found;
}

int help_mark(const char *key) {
    if (help_seen(key)) return 1;
    char path[PATH_N], *s = seen_read(), *out;
    size_t n = s ? strlen(s) : 0, k = strlen(key);
    if (!(out = malloc(n + k + 2))) return free(s), 0;
    memcpy(out, s ? s : "", n);
    if (n && out[n - 1] != '\n') out[n++] = '\n';
    memcpy(out + n, key, k), out[n + k] = '\n';
    snprintf(path, sizeof path, "%s/" HELP_FILE, app_dir);
    int ok = file_put(path, out, n + k + 1, 1);
    if (!ok) LOG("help: \"%s\" not saved as seen: %s", key, write_error());
    free(s), free(out);
    return ok;
}
