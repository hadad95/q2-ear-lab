#include "pcmwrite.h"
#include <errno.h>
#include <unistd.h>

int pcm_write_all(void *pcm, const short *lr, unsigned frames, pcm_writei_fn writei, pcm_recover_fn recover,
                  unsigned *underruns) {
    int fails = 0, idle = 0;
    for (unsigned sent = 0; sent < frames;) {
        long k = writei(pcm, lr + 2 * sent, frames - sent);
        if (k > 0) {
            sent += (unsigned long)k < frames - sent ? (unsigned)k : frames - sent;
            fails = idle = 0;
            continue;
        }
        if (!k) {
            if (++idle >= PCM_IDLE_MAX) return -EIO;
            usleep(1000);
            continue;
        }
        if (k == -EPIPE) ++*underruns;
        if (++fails > PCM_RECOVER_MAX) return (int)k;
        int err = recover(pcm, (int)k);
        if (err < 0) return err;
    }
    return 0;
}
