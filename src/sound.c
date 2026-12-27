/* Adapted from q2-attune v1.2.0 (src/sound.c). */
/* The A/B player (sound.h): ab_block (ab.c) run a block at a time over the excerpt in memory, on the
 * shared output's thread (output.c), whose block is the A/B switch's fade. */
#include "sound.h"
#include "output.h"
#include <pthread.h>

_Static_assert(AB_RATE == OUT_RATE, "the excerpt plays at the output's rate");

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static ab_t ab;
static ab_cfg_t cfg_next;
static volatile int cfg_new, side, on, restarts;
static int restarts_seen; /* the output thread's */

static void fill(float *lr, int frames) {
    ab_cfg_t c, *cp = 0;
    if (cfg_new) {
        pthread_mutex_lock(&lock);
        c = cfg_next, cfg_new = 0, cp = &c;
        pthread_mutex_unlock(&lock);
    }
    int r = restarts != restarts_seen;
    restarts_seen = restarts;
    ab_block(&ab, cp, side, on, r, lr, frames);
}

int play_start(const short *lr, int loop, const ab_cfg_t *cfg) {
    if (out_running()) return 0;
    side = 0, on = 1, cfg_new = 0, restarts = restarts_seen = 0;
    ab_init(&ab, lr, loop, cfg);
    return out_start(fill);
}

void play_stop(void) {
    if (out_running()) on = 0, out_fade_wait();
    out_stop();
}

void play_config(const ab_cfg_t *c) {
    pthread_mutex_lock(&lock);
    cfg_next = *c, cfg_new = 1;
    pthread_mutex_unlock(&lock);
}

void play_side(int b) { side = b; }
void play_pause(int p) { on = !p; }
void play_restart(void) { ++restarts; }
const char *play_error(void) { return out_error(); }
