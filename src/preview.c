/* Adapted from q2-attune v1.2.1 (src/sound.c). */
/* Tuning's song and Calibrate's tones (preview.h), on the shared output (output.c). A song has a
 * thread of its own: the decoder fills a ring of 48 kHz float stereo from it (FFmpeg 4.2, the Q2's
 * own libraries, resampled by libswresample), and the output's thread takes a block at a time from
 * the ring and filters it. */
#include "preview.h"
#include "ab.h"
#include "earlab.h"
#include "excerpt.h"
#include "fpu.h"
#include "loud.h"
#include "output.h"
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libswresample/swresample.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

_Static_assert(PREVIEW_RATE == OUT_RATE && TONE_RATE == OUT_RATE && AB_RATE == OUT_RATE, "both play at the output's rate");

#define SWR_ROOM 16384              /* samples one swr_convert() call may give */
#define UNREAD_MAX 10               /* seconds of a song passed over as unreadable, before it starts again */
#define RING (PREVIEW_RATE / 2)     /* frames the ring holds: half a second decoded ahead */

/* ---- The ring --------------------------------------------------------------------------------- */

static float ring[RING * 2];
static int ring_head, ring_len; /* frames: where the next is read, and how many are there */
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t room = PTHREAD_COND_INITIALIZER, filled = PTHREAD_COND_INITIALIZER;
static volatile int decoding; /* the decoder is on its song: a short ring is waited for */
static volatile int streaming; /* a song plays: the decoder goes on */
static volatile int song_rate; /* the song's own, 0 until it is decoded */
static const char *volatile error; /* the song's, 0 none; the output has its own */

/* frames pushed, waiting for room; 0 when the preview stops */
static int ring_push(const float *lr, int frames) {
    pthread_mutex_lock(&lock);
    for (int done = 0; done < frames;) {
        while (streaming && ring_len == RING) pthread_cond_wait(&room, &lock);
        if (!streaming) return pthread_mutex_unlock(&lock), 0;
        int at = (ring_head + ring_len) % RING, some = frames - done;
        if (some > RING - ring_len) some = RING - ring_len;
        if (some > RING - at) some = RING - at;
        memcpy(ring + 2 * at, lr + 2 * done, sizeof(float) * 2 * (size_t)some);
        ring_len += some, done += some;
        pthread_cond_signal(&filled);
    }
    pthread_mutex_unlock(&lock);
    return 1;
}

/* how many frames were read; silence for what the decoder hasn't given within PULL_MS (it stopped, or is that
 * far behind: on the Q2 the output then runs late, which ALSA's recovery takes care of) */
#define PULL_MS 200
static int ring_pull(float *lr, int frames) {
    struct timespec until;
    clock_gettime(CLOCK_REALTIME, &until);
    until.tv_nsec += PULL_MS * 1000000l;
    until.tv_sec += until.tv_nsec / 1000000000l, until.tv_nsec %= 1000000000l;
    pthread_mutex_lock(&lock);
    while (streaming && decoding && ring_len < frames &&
           pthread_cond_timedwait(&filled, &lock, &until) == 0) {
    }
    int got = 0;
    while (got < frames && ring_len) {
        int some = frames - got;
        if (some > ring_len) some = ring_len;
        if (some > RING - ring_head) some = RING - ring_head;
        memcpy(lr + 2 * got, ring + 2 * ring_head, sizeof(float) * 2 * (size_t)some);
        ring_head = (ring_head + some) % RING, ring_len -= some, got += some;
    }
    pthread_cond_signal(&room);
    pthread_mutex_unlock(&lock);
    memset(lr + 2 * got, 0, sizeof(float) * 2 * (size_t)(frames - got));
    return got;
}

/* ---- The decoder ------------------------------------------------------------------------------ */

static char song[PATH_N];
static place_t song_at;

/* FFmpeg asks between its reads: opening a song can take many on a slow card, and closing waits for it */
static int given_up(void *arg) {
    (void)arg;
    return !streaming;
}

/* the formats that find a time by reading up to it, and their next frame from any byte */
static int resyncs(const char *format) { return !strcmp(format, "mp3") || !strcmp(format, "wv") || !strcmp(format, "aac"); }

/* On from byte at: past a place the card can't read, in those formats. MP3's next frame is found by itself,
 * WavPack's block is looked for. 0 when there is nothing to read there. */
static int seek_byte(AVFormatContext *ic, int64_t at, int wavpack) {
    if (av_seek_frame(ic, -1, at, AVSEEK_FLAG_BYTE) < 0) return 0;
    if (!wavpack) return 1;
    unsigned last = 0;
    for (int i = 0; i < 1 << 20 && !avio_feof(ic->pb) && streaming; ++i) {
        last = last << 8 | (unsigned)avio_r8(ic->pb);
        if (last != MKBETAG('w', 'v', 'p', 'k')) continue;
        return avio_seek(ic->pb, -4, SEEK_CUR) >= 0;
    }
    return 0; /* none, or that can't be read either: the demuxer would take it for the file's end */
}

static void *decode_thread(void *arg) {
    (void)arg;
    flush_denormals();
    AVFormatContext *ic = 0;
    AVCodecContext *dc = 0;
    SwrContext *swr = 0;
    AVPacket *pkt = av_packet_alloc();
    AVFrame *fr = av_frame_alloc();
    AVDictionary *opts = 0;
    static float out[2 * SWR_ROOM];
    uint8_t *room = (uint8_t *)out;
    char url[PATH_N + 8];
    int si = -1, err = 0, empty = 0; /* empty: passes in a row that gave no sound */
    int unread = 0, damaged = 0;     /* reads failed since the last sound; damaged: said in the log */
    int64_t bad = 0;                 /* the byte the first of them failed at */
    int jumped = 0;                  /* sought by bytes: the times FFmpeg gives count from there */
    double end = song_at.end_s, from = song_at.at_s; /* from: this pass's start */
    if (from < song_at.start_s || (end > 0 && from >= end)) from = song_at.start_s;
    snprintf(url, sizeof url, "file:%s", song);
again:
    av_dict_set(&opts, "protocol_whitelist", "file", 0); /* a playlist on the card opens nothing */
    if (!pkt || !fr || !(ic = avformat_alloc_context())) {
        error = "Out of memory";
        goto done;
    }
    ic->interrupt_callback = (AVIOInterruptCB){ given_up, 0 };
    if ((err = avformat_open_input(&ic, url, 0, &opts)) < 0 || avformat_find_stream_info(ic, 0) < 0 ||
        (si = av_find_best_stream(ic, AVMEDIA_TYPE_AUDIO, -1, -1, 0, 0)) < 0) {
        error = "Can't read this song";
        goto done;
    }
    AVStream *st = ic->streams[si];
    const AVCodec *codec = avcodec_find_decoder(st->codecpar->codec_id);
    if (!codec || !(dc = avcodec_alloc_context3(codec)) ||
        avcodec_parameters_to_context(dc, st->codecpar) < 0 || avcodec_open2(dc, codec, 0) < 0) {
        error = "Can't decode this song's format";
        goto done;
    }
    LOG("preview: %s, %s, %d Hz, %d ch, from %.1f s to %s", song, codec->name, dc->sample_rate,
        dc->channels, from, end > 0 ? "the cue's end" : "the end");
    double tb = av_q2d(st->time_base), next = from; /* next: where the frame after this one starts */
    /* a second of the file, in bytes */
    int64_t second = ic->duration > AV_TIME_BASE ? avio_size(ic->pb) / (ic->duration / AV_TIME_BASE) : 40000;
    int64_t in_layout = 0; /* what swr was made for: a song can change layout, format or rate */
    int in_fmt = -1, in_rate = 0;
    for (int seek = 1, ended = 0; streaming;) {
        if (ended) { /* again from the song's start, unless the start gives nothing either */
            if (++empty > 1) {
                error = "Can't play this song", LOG("preview: nothing to play from its place on");
                break;
            }
            from = song_at.start_s, seek = 1, ended = 0;
            if (jumped) { /* its index of times is no good any more */
                jumped = 0, swr_free(&swr), avcodec_free_context(&dc), avformat_close_input(&ic);
                goto again;
            }
        }
        int there = 1;
        if (seek) {
            jumped = jumped || (unread && resyncs(ic->iformat->name));
            if (!jumped) av_seek_frame(ic, -1, (int64_t)(from * AV_TIME_BASE), AVSEEK_FLAG_BACKWARD);
            else
                there = seek_byte(ic, bad + unread * second, codec->id == AV_CODEC_ID_WAVPACK);
            avcodec_flush_buffers(dc);
            seek = 0, next = from;
        }
        int got = there ? av_read_frame(ic, pkt) : AVERROR(EIO);
        if (got < 0) { /* the end; or a place the card can't read, passed over a second further each time */
            if (!unread) bad = avio_tell(ic->pb);
            if (got == AVERROR_EOF || ++unread > UNREAD_MAX) ended = 1, unread = 0;
            else from = (from > next ? from : next) + 1, seek = 1;
            if (seek && !damaged++) LOG("preview: a part of %s can't be read (%d)", song, got);
            continue;
        }
        if (pkt->stream_index != si) {
            av_packet_unref(pkt);
            continue;
        }
        got = avcodec_send_packet(dc, pkt);
        av_packet_unref(pkt);
        while (streaming && got >= 0 && avcodec_receive_frame(dc, fr) >= 0) {
            int64_t ts = fr->best_effort_timestamp;
            /* only the first of a packet's frames has a time in some formats, as APE */
            double at = ts == AV_NOPTS_VALUE || jumped ? next : (double)ts * tb;
            double len = (double)fr->nb_samples / fr->sample_rate;
            next = at + len;
            if (at + len < from) continue; /* before the start, past the seek's key frame */
            if (end > 0 && at >= end) {
                ended = 1;
                break;
            }
            int64_t layout = (int64_t)fr->channel_layout;
            if (!layout || av_get_channel_layout_nb_channels((uint64_t)layout) != fr->channels)
                layout = av_get_default_channel_layout(fr->channels);
            if (!swr || layout != in_layout || fr->format != in_fmt || fr->sample_rate != in_rate) {
                if (swr) LOG("preview: now %d Hz, %d ch", fr->sample_rate, fr->channels);
                swr_free(&swr);
                if (!(swr = excerpt_resampler(layout, fr->format, fr->sample_rate))) {
                    error = "Can't play this song", LOG("preview: can't resample it");
                    goto done;
                }
                in_layout = layout, in_fmt = fr->format, in_rate = song_rate = fr->sample_rate;
            }
            /* the frame the seek landed in: from the start on, not from the frame's own start */
            int skip = at < from ? (int)((from - at) * PREVIEW_RATE) : 0;
            /* and the one the track ends in: up to there */
            int keep = INT_MAX;
            if (end > 0 && next > end) keep = (int)((end - (at < from ? from : at)) * PREVIEW_RATE), ended = 1;
            /* a frame can give more than one room's worth, and swr keeps the rest until it is asked:
             * so ask again, with no new input, before the next frame is read */
            int frames = swr_convert(swr, &room, SWR_ROOM, (const uint8_t **)fr->extended_data, fr->nb_samples);
            for (;;) {
                int drop = skip < frames ? skip : frames;
                int give = frames - drop < keep ? frames - drop : keep;
                skip -= drop, keep -= give;
                if (give > 0) {
                    empty = 0, unread = 0;
                    if (!ring_push(out + 2 * drop, give)) goto done;
                }
                if (frames < SWR_ROOM) break;
                frames = swr_convert(swr, &room, SWR_ROOM, (const uint8_t **)fr->extended_data, 0);
            }
        }
    }
done:
    decoding = 0;
    if (!streaming) error = 0; /* stopped while it opened: nothing went wrong */
    if (error) LOG("preview: %s: %s (%d)", song, error, err);
    av_frame_free(&fr), av_packet_free(&pkt), swr_free(&swr), avcodec_free_context(&dc);
    avformat_close_input(&ic), av_dict_free(&opts);
    return 0;
}

/* ---- The blocks ------------------------------------------------------------------------------- */

static pthread_t dec_th;
static tones_t *tones; /* Calibrate's signals instead of a song */
static chain_t chain_eq, chain_now, chain_next; /* the EQ; what plays: that, or its bands at 0 dB; the next EQ */
static double louder_next;
static chain_mem_t mem;
static fair_t fair;
static int bypassed;
static volatile int chain_new, paused, bypass;
static float level; /* 0 silent, 1 playing: where the last block ended */

/* the bands at 0 dB, in their places: the player fades from one chain to the next band by band */
static chain_t without(const chain_t *eq) {
    chain_t flat = { .n = eq->n, .g = fair_gain(&fair) };
    for (int i = 0; i < flat.n; ++i) flat.c[i] = (coeff_t){ 1, 0, 0, 0, 0 };
    return flat;
}

static void fill(float *lr, int frames) {
    static float dry[2 * OUT_PERIOD];
    float to = paused ? 0 : 1;
    int changed = chain_new, fresh = changed || bypass != bypassed; /* each read once: they are set at any time */
    chain_t next;
    if (changed) {
        pthread_mutex_lock(&lock);
        chain_eq = chain_next, fair_guess(&fair, louder_next), chain_new = 0;
        pthread_mutex_unlock(&lock);
    }
    if (fresh) bypassed = bypass, next = bypassed ? without(&chain_eq) : chain_eq;
    if (!level && !to) { /* silent: the song waits, and there is nothing to fade */
        if (fresh) chain_now = next;
        memset(lr, 0, sizeof(float) * 2 * (size_t)frames);
        return;
    }
    int got = frames;
    if (tones) tones_fill(tones, lr, frames);
    else got = ring_pull(lr, frames);
    /* the decoder is late: out with what there is, and in again with the next sound, not cut */
    int ramp = got ? got : frames;
    if (got < frames) to = 0;
    if (fresh) chain_fade(&chain_now, &next, &mem, lr, frames), chain_now = next;
    else {
        int hear = !tones && !bypassed && got == frames && frames <= OUT_PERIOD;
        if (hear) memcpy(dry, lr, sizeof(float) * 2 * (size_t)frames);
        chain_run(&chain_now, &mem, lr, frames);
        if (hear) fair_hear(&fair, dry, lr, frames, PREVIEW_RATE);
    }
    for (int i = 0; (level != to || got < frames) && i < frames; ++i) {
        float gain = i < ramp ? level + (to - level) * (float)(i + 1) / (float)ramp : to;
        lr[2 * i] *= gain, lr[2 * i + 1] *= gain;
    }
    level = to;
}

/* ---- The player ------------------------------------------------------------------------------- */

static void begin(void) {
    error = 0, paused = 0, level = 0, decoding = 0, song_rate = 0; /* faded in */
    memset(&mem, 0, sizeof mem);
    fair_begin(&fair), fair_guess(&fair, louder_next);
    chain_now = bypass ? without(&chain_eq) : chain_eq, bypassed = bypass, chain_new = 0;
}

int tones_start(tones_t *signals) {
    if (out_running() || streaming) return 0;
    begin();
    chain_now = (chain_t){ .n = 0, .g = 1 }, chain_new = 0;
    tones = signals;
    return out_start(fill) || (tones = 0, 0);
}

int preview_start(const char *path, place_t at) {
    if (out_running() || streaming) return 0;
    begin();
    snprintf(song, sizeof song, "%s", path);
    song_at = at;
    ring_head = ring_len = 0;
    av_log_set_level(AV_LOG_ERROR); /* its warnings go to a stderr nobody reads */
    streaming = decoding = 1;
    if (pthread_create(&dec_th, 0, decode_thread, 0)) return streaming = decoding = 0;
    if (!out_start(fill)) return preview_stop(), 0;
    return 1;
}

void preview_stop(void) {
    if (out_running()) paused = 1, out_fade_wait();
    if (streaming) {
        pthread_mutex_lock(&lock);
        streaming = 0; /* under the lock, so neither thread misses it on its way into a wait */
        pthread_cond_broadcast(&room), pthread_cond_broadcast(&filled);
        pthread_mutex_unlock(&lock);
        pthread_join(dec_th, 0);
    }
    out_stop();
    tones = 0;
}

void preview_chain(const chain_t *chain, double louder) {
    pthread_mutex_lock(&lock);
    chain_next = *chain, louder_next = louder, chain_new = 1;
    pthread_mutex_unlock(&lock);
    if (!out_running()) chain_eq = *chain; /* begin's */
}

void preview_bypass(int on) { bypass = on; }

void preview_pause(int on) { paused = on; }
int preview_rate(void) { return song_rate; }
const char *preview_error(void) { return error ? error : out_error(); }
