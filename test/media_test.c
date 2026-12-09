// source/media/media_codec.c driven the way libmain drives AMediaCodec, decoding real streams.
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <libavcodec/avcodec.h>
#include "media/media_codec.h"

void media_log(const char *fmt, ...) { (void)fmt; }
static int g_fail;
#define CHECK(label, c) do { if (c) printf("ok   %s\n", label); else { printf("FAIL %s (line %d)\n", label, __LINE__); g_fail++; } } while (0)

typedef struct { uint8_t *data; int size; } Unit;

// Split an Annex-B file into access units, one per frame, as the network delivers them.
static int split(const char *path, enum AVCodecID id, Unit *units, int max) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    static uint8_t file[4 << 20];
    int len = (int)fread(file, 1, sizeof file - AV_INPUT_BUFFER_PADDING_SIZE, f), n = 0;
    fclose(f);
    AVCodecParserContext *p = av_parser_init(id);
    AVCodecContext *c = avcodec_alloc_context3(avcodec_find_decoder(id));
    const uint8_t *in = file;
    for (;;) {
        uint8_t *out;
        int out_size, used = av_parser_parse2(p, c, &out, &out_size, in, len, AV_NOPTS_VALUE, AV_NOPTS_VALUE, 0);
        in += used;
        len -= used;
        if (out_size && n < max) {
            units[n].data = malloc(out_size);
            memcpy(units[n].data, out, out_size);
            units[n++].size = out_size;
        }
        if (!len && !out_size && !used) break;
    }
    av_parser_close(p);
    avcodec_free_context(&c);
    return n;
}

static void run(const char *label, const char *path, enum AVCodecID id, const char *mime) {
    static Unit units[64];
    const int n = split(path, id, units, 64);
    printf("-- %s: %d frames\n", label, n);
    CHECK("stream split into 30 frames", n == 30);

    CHECK("decoder offered for this type", media_decoder_for_mime(mime) != NULL);
    AMediaCodec *c = AMediaCodec_createCodecByName(media_decoder_for_mime(mime));
    AMediaFormat *f = AMediaFormat_new();
    AMediaFormat_setString(f, "mime", mime);
    AMediaFormat_setInt32(f, "width", 640);
    AMediaFormat_setInt32(f, "height", 360);
    ANativeWindow *w = ANativeWindow_fromSurface(NULL, (void *)1);
    CHECK("configure and start", c && AMediaCodec_configure(c, f, w, NULL, 0) == AMEDIA_OK && AMediaCodec_start(c) == AMEDIA_OK);
    AMediaFormat_delete(f);

    AVFrame *shown = av_frame_alloc();
    uint64_t serial = 0;
    int out = 0, format_changes = 0, order_ok = 1, max_delay = 0;
    for (int i = 0; i < n; i++) {
        ssize_t in = AMediaCodec_dequeueInputBuffer(c, 10000);
        size_t room = 0;
        uint8_t *buf = in >= 0 ? AMediaCodec_getInputBuffer(c, in, &room) : NULL;
        if (!buf || room < (size_t)units[i].size) { CHECK("input buffer available", 0); break; }
        memcpy(buf, units[i].data, units[i].size);
        AMediaCodec_queueInputBuffer(c, in, 0, units[i].size, 1000 + i * 16667u, 0);
        for (;;) {
            AMediaCodecBufferInfo info;
            ssize_t o = AMediaCodec_dequeueOutputBuffer(c, &info, 0);
            if (o == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
                AMediaFormat *of = AMediaCodec_getOutputFormat(c);
                int32_t ow = 0, oh = 0, right = 0;
                AMediaFormat_getInt32(of, "width", &ow);
                AMediaFormat_getInt32(of, "height", &oh);
                AMediaFormat_getInt32(of, "crop-right", &right);
                CHECK("output format describes the picture", ow == 640 && oh == 360 && right == 639);
                AMediaFormat_delete(of);
                format_changes++;
                continue;
            }
            if (o < 0) break;
            if (info.presentationTimeUs != 1000 + out * 16667) order_ok = 0;
            if (i - out > max_delay) max_delay = i - out;
            AMediaCodec_releaseOutputBuffer(c, o, true);
            out++;
        }
    }
    printf("   frames out %d, worst delay %d frame(s)\n", out, max_delay);
    CHECK("every frame comes out", out == n);
    CHECK("timestamps preserved, in order", order_ok);
    CHECK("no frames held back (low latency)", max_delay == 0);
    CHECK("format announced once", format_changes == 1);
    CHECK("surface holds the last frame", media_surface_latest(shown, &serial) && shown->width == 640 && shown->pts == 1000 + (n - 1) * 16667);
    CHECK("nothing newer afterwards", !media_surface_latest(shown, &serial));

    // flush, then restart from the keyframe
    AMediaCodec_flush(c);
    ssize_t in = AMediaCodec_dequeueInputBuffer(c, 0);
    size_t room;
    memcpy(AMediaCodec_getInputBuffer(c, in, &room), units[0].data, units[0].size);
    AMediaCodec_queueInputBuffer(c, in, 0, units[0].size, 5, 0);
    AMediaCodecBufferInfo info;
    ssize_t o = AMediaCodec_dequeueOutputBuffer(c, &info, 0);
    CHECK("decodes again after flush", o >= 0 && info.presentationTimeUs == 5);
    CHECK("releasing without render shows nothing", AMediaCodec_releaseOutputBuffer(c, o, false) == AMEDIA_OK && !media_surface_latest(shown, &serial));
    CHECK("double release is refused", AMediaCodec_releaseOutputBuffer(c, o, true) != AMEDIA_OK);

    // garbage must not wedge the decoder
    in = AMediaCodec_dequeueInputBuffer(c, 0);
    memset(AMediaCodec_getInputBuffer(c, in, &room), 0x5a, 100);
    CHECK("corrupt data is tolerated", AMediaCodec_queueInputBuffer(c, in, 0, 100, 6, 0) == AMEDIA_OK);
    CHECK("oversized input is refused", AMediaCodec_queueInputBuffer(c, 0, 0, 100u << 20, 7, 0) != AMEDIA_OK);

    AMediaCodec_stop(c);
    CHECK("nothing after stop", AMediaCodec_dequeueOutputBuffer(c, &info, 1000) < 0 && AMediaCodec_dequeueInputBuffer(c, -1) < 0);
    AMediaCodec_delete(c);
    ANativeWindow_release(w);
    av_frame_free(&shown);
    for (int i = 0; i < n; i++) free(units[i].data);
}

int main(void) {
    CHECK("no AV1 decoder", !media_decoder_for_mime("video/av01") && !AMediaCodec_createDecoderByType("video/av01"));
    run("H.264", "t.h264", AV_CODEC_ID_H264, "video/avc");
    run("HEVC", "t.hevc", AV_CODEC_ID_HEVC, "video/hevc");
    printf("video decoder: %s (%d failures)\n", g_fail ? "FAILED" : "ALL PASSED", g_fail);
    return g_fail != 0;
}
