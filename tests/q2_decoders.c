/* Phase 0 (PLAN.md): which audio formats Q2 Pod's own FFmpeg 4.2 libraries decode. Built for the
 * Q2 and run under qemu-mipsel against the sysroot's libraries. For each decoder name, whether
 * avcodec_find_decoder_by_name finds it; for each file given, whether it opens, which decoder it
 * takes, and whether frames actually come out of it (a decoder found but failing counts as
 * missing).
 *   q2_decoders FILE ...
 * Prints one line per name and per file; exits 1 when any file didn't decode. */
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <stdio.h>

static const char *NAMES[] = { "flac", "mp3", "mp3float", "aac", "aac_fixed", "alac", "opus",
                               "libopus", "vorbis", "wavpack", "ape", "dsd_lsbf", "pcm_s16le" };

static int decode(const char *path) {
    AVFormatContext *fc = 0;
    AVCodecContext *dc = 0;
    AVPacket *pkt = av_packet_alloc();
    AVFrame *fr = av_frame_alloc();
    long long samples = 0;
    const char *why = 0, *name = "-";
    int st = -1;
    if (avformat_open_input(&fc, path, 0, 0) < 0) why = "open";
    else if (avformat_find_stream_info(fc, 0) < 0) why = "stream info";
    else if ((st = av_find_best_stream(fc, AVMEDIA_TYPE_AUDIO, -1, -1, 0, 0)) < 0) why = "no audio";
    else {
        const AVCodec *c = avcodec_find_decoder(fc->streams[st]->codecpar->codec_id);
        name = c ? c->name : avcodec_get_name(fc->streams[st]->codecpar->codec_id);
        if (!c) why = "no decoder";
        else if (!(dc = avcodec_alloc_context3(c)) ||
                 avcodec_parameters_to_context(dc, fc->streams[st]->codecpar) < 0 ||
                 avcodec_open2(dc, c, 0) < 0)
            why = "decoder open";
    }
    while (!why && av_read_frame(fc, pkt) >= 0) {
        if (pkt->stream_index == st && avcodec_send_packet(dc, pkt) >= 0)
            while (avcodec_receive_frame(dc, fr) >= 0) samples += fr->nb_samples;
        av_packet_unref(pkt);
    }
    if (!why && !samples) why = "no samples";
    if (why) printf("FAIL %-28s %-10s %s\n", path, name, why);
    else printf("ok   %-28s %-10s %d Hz, %d ch, %lld samples\n", path, name, dc->sample_rate,
                dc->channels, samples);
    av_frame_free(&fr), av_packet_free(&pkt), avcodec_free_context(&dc), avformat_close_input(&fc);
    return !why;
}

int main(int argc, char **argv) {
    printf("libavcodec %s, libavformat %s\n", AV_STRINGIFY(LIBAVCODEC_VERSION), AV_STRINGIFY(LIBAVFORMAT_VERSION));
    printf("runtime: libavcodec %u.%u.%u\n", avcodec_version() >> 16, avcodec_version() >> 8 & 255,
           avcodec_version() & 255);
    for (size_t i = 0; i < sizeof NAMES / sizeof *NAMES; ++i)
        printf("decoder %-10s %s\n", NAMES[i], avcodec_find_decoder_by_name(NAMES[i]) ? "yes" : "no");
    int bad = 0;
    for (int i = 1; i < argc; ++i) bad |= !decode(argv[i]);
    return bad;
}
