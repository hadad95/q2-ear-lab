/* The excerpt (excerpt.h). The decoding is Attune's preview decoder (q2-attune sound.c), made to
 * fill one buffer instead of a ring: the seek, the frame the seek lands in, a song that changes
 * format partway, and libswresample's leftovers are handled as there. */
#include "excerpt.h"
#include "ab.h"
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libswresample/swresample.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SWR_ROOM 16384 /* samples one swr_convert() call may give */

void excerpt_free(excerpt_t *e) {
    free(e->lr);
    e->lr = 0, e->frames = 0;
}

struct SwrContext *excerpt_resampler(int64_t layout, int format, int rate) {
    static const double BOTH[] = { 1, 1 };
    SwrContext *swr = swr_alloc_set_opts(0, AV_CH_LAYOUT_STEREO, AV_SAMPLE_FMT_FLT, AB_RATE, layout, format, rate, 0, 0);
    if (swr && ((av_get_channel_layout_nb_channels((uint64_t)layout) == 1 && swr_set_matrix(swr, BOTH, 1) < 0) ||
                swr_init(swr) < 0))
        swr_free(&swr);
    return swr;
}

static void put(excerpt_t *e, int want, const float *x, int n) {
    for (int i = 0; i < n && e->frames < want; ++i, ++e->frames)
        for (int ch = 0; ch < 2; ++ch) {
            float v = x[2 * i + ch] * 32768;
            e->lr[2 * e->frames + ch] = (short)(v > 32767 ? 32767 : v < -32768 ? -32768 : lrintf(v));
        }
}

/* FFmpeg asks between its reads, so that leaving doesn't wait for a slow card */
static int given_up(void *stop) { return *(volatile sig_atomic_t *)stop; }

int excerpt_load(const char *path, double from_s, double to_s, unsigned *seed, excerpt_t *e, volatile sig_atomic_t *stop,
                 char *why, size_t wn) {
    AVFormatContext *ic = 0;
    AVCodecContext *dc = 0;
    SwrContext *swr = 0;
    AVPacket *pkt = av_packet_alloc();
    AVFrame *fr = av_frame_alloc();
    AVDictionary *opts = 0;
    static float out[2 * SWR_ROOM];
    uint8_t *o = (uint8_t *)out;
    char url[PATH_N + 8];
    int si = -1, want = (int)(EXCERPT_S * AB_RATE), ok = 0;
    memset(e, 0, sizeof *e);
    snprintf(e->path, sizeof e->path, "%s", path);
    *why = 0;
    av_log_set_level(AV_LOG_ERROR); /* its warnings go to a stderr nobody reads */
    snprintf(url, sizeof url, "file:%s", path);
    av_dict_set(&opts, "protocol_whitelist", "file", 0); /* a playlist on the card opens nothing */
    if (!pkt || !fr || !(ic = avformat_alloc_context())) {
        snprintf(why, wn, "no memory");
        goto done;
    }
    ic->interrupt_callback = (AVIOInterruptCB){ given_up, (void *)stop };
    if (avformat_open_input(&ic, url, 0, &opts) < 0 || avformat_find_stream_info(ic, 0) < 0 ||
        (si = av_find_best_stream(ic, AVMEDIA_TYPE_AUDIO, -1, -1, 0, 0)) < 0) {
        snprintf(why, wn, "can't read it");
        goto done;
    }
    AVStream *st = ic->streams[si];
    const AVCodec *codec = avcodec_find_decoder(st->codecpar->codec_id);
    if (!codec || !(dc = avcodec_alloc_context3(codec)) || avcodec_parameters_to_context(dc, st->codecpar) < 0 ||
        avcodec_open2(dc, codec, 0) < 0) {
        snprintf(why, wn, "no decoder for %s", avcodec_get_name(st->codecpar->codec_id));
        goto done;
    }
    double tb = av_q2d(st->time_base);
    e->song_s = ic->duration != AV_NOPTS_VALUE ? (double)ic->duration / AV_TIME_BASE
                : st->duration != AV_NOPTS_VALUE ? (double)st->duration * tb : 0;
    /* the track's own: to the file's end at most, unless the length the file gives is missing or wrong, not
     * even reaching the track. A last track then has at least what an excerpt needs, or its decoding tells. */
    if (to_s > from_s && (to_s < e->song_s || e->song_s <= from_s)) e->song_s = to_s - from_s;
    else e->song_s = e->song_s > from_s ? e->song_s - from_s : EXCERPT_MIN_SONG_S;
    if (e->song_s < EXCERPT_MIN_SONG_S) {
        snprintf(why, wn, "too short (%.0f s)", e->song_s);
        goto done;
    }
    /* a random place in the middle half, clear of the intro and the fade */
    double lo = e->song_s * 0.25, hi = e->song_s * 0.75 - EXCERPT_S;
    e->start_s = hi > lo ? lo + (hi - lo) * (rand_next(seed) % 1000) / 1000.0 : (e->song_s - EXCERPT_S) / 2;
    e->start_s += from_s;
    if (!(e->lr = malloc(sizeof(short) * 2 * (size_t)want))) {
        snprintf(why, wn, "no memory");
        goto done;
    }
    av_seek_frame(ic, -1, (int64_t)(e->start_s * AV_TIME_BASE), AVSEEK_FLAG_BACKWARD);
    avcodec_flush_buffers(dc);
    int64_t in_layout = 0; /* what swr was made for: a song can change layout, format or rate */
    int in_fmt = -1, in_rate = 0;
    double next = e->start_s; /* where the frame after this one starts */
    while (e->frames < want && !*stop && av_read_frame(ic, pkt) >= 0) {
        if (pkt->stream_index != si) {
            av_packet_unref(pkt);
            continue;
        }
        int r = avcodec_send_packet(dc, pkt);
        av_packet_unref(pkt);
        while (r >= 0 && e->frames < want && avcodec_receive_frame(dc, fr) >= 0) {
            int64_t ts = fr->best_effort_timestamp;
            /* only the first of a packet's frames has a time in some formats, as APE */
            double t = ts == AV_NOPTS_VALUE ? next : (double)ts * tb;
            next = t + (double)fr->nb_samples / fr->sample_rate;
            if (next < e->start_s) continue; /* before the start */
            int64_t layout = (int64_t)fr->channel_layout;
            if (!layout || av_get_channel_layout_nb_channels((uint64_t)layout) != fr->channels)
                layout = av_get_default_channel_layout(fr->channels);
            if (!swr || layout != in_layout || fr->format != in_fmt || fr->sample_rate != in_rate) {
                swr_free(&swr);
                if (!(swr = excerpt_resampler(layout, fr->format, fr->sample_rate))) {
                    snprintf(why, wn, "can't resample it");
                    goto done;
                }
                in_layout = layout, in_fmt = fr->format, in_rate = fr->sample_rate;
            }
            /* the frame the seek landed in: from the start on, not from the frame's own start */
            int skip = t < e->start_s ? (int)((e->start_s - t) * AB_RATE) : 0;
            int n = swr_convert(swr, &o, SWR_ROOM, (const uint8_t **)fr->extended_data, fr->nb_samples);
            for (;;) {
                int drop = skip < n ? skip : n;
                skip -= drop;
                if (n > drop) put(e, want, out + 2 * drop, n - drop);
                if (n < SWR_ROOM) break;
                n = swr_convert(swr, &o, SWR_ROOM, (const uint8_t **)fr->extended_data, 0);
            }
        }
    }
    if (*stop) snprintf(why, wn, "stopped");
    else if (e->frames < want) ok = -1, snprintf(why, wn, "ended after %.1f s", (double)e->frames / AB_RATE);
    else ok = 1;
done:
    if (ok < 1) excerpt_free(e);
    av_frame_free(&fr), av_packet_free(&pkt), swr_free(&swr), avcodec_free_context(&dc);
    avformat_close_input(&ic), av_dict_free(&opts);
    return ok;
}
