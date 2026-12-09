#include "media_codec.h"

#include <errno.h>
#include <inttypes.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <libavcodec/avcodec.h>
#include <libavutil/hwcontext.h>

// ---------------------------------------------------------------- AMediaFormat

#define FMT_MAX 48
typedef enum { V_INT, V_STR, V_BUF } ValueType;
typedef struct { char key[40]; ValueType type; int32_t i; void *data; size_t size; } Entry;
struct AMediaFormat { Entry e[FMT_MAX]; int n; char text[1024]; };

static Entry *entry(const AMediaFormat *f, const char *name) {
    for (int i = 0; f && name && i < f->n; i++)
        if (!strcmp(f->e[i].key, name)) return (Entry *)&f->e[i];
    return NULL;
}

static Entry *entry_for_write(AMediaFormat *f, const char *name) {
    Entry *e = entry(f, name);
    if (!e) {
        if (!f || !name || f->n == FMT_MAX) return NULL;
        e = &f->e[f->n++];
        snprintf(e->key, sizeof e->key, "%s", name);
    }
    free(e->data);
    e->data = NULL;
    e->size = 0;
    return e;
}

AMediaFormat *AMediaFormat_new(void) { return calloc(1, sizeof(AMediaFormat)); }

media_status_t AMediaFormat_delete(AMediaFormat *f) {
    if (!f) return AMEDIA_ERROR_UNKNOWN;
    for (int i = 0; i < f->n; i++) free(f->e[i].data);
    free(f);
    return AMEDIA_OK;
}

void AMediaFormat_setInt32(AMediaFormat *f, const char *name, int32_t value) {
    Entry *e = entry_for_write(f, name);
    if (e) { e->type = V_INT; e->i = value; }
}

static void set_bytes(AMediaFormat *f, const char *name, ValueType type, const void *data, size_t size) {
    Entry *e = entry_for_write(f, name);
    if (!e) return;
    e->type = type;
    e->data = malloc(size ? size : 1);
    if (e->data) { memcpy(e->data, data, size); e->size = size; }
}

void AMediaFormat_setString(AMediaFormat *f, const char *name, const char *value) {
    if (value) set_bytes(f, name, V_STR, value, strlen(value) + 1);
}
void AMediaFormat_setBuffer(AMediaFormat *f, const char *name, const void *data, size_t size) {
    set_bytes(f, name, V_BUF, data, size);
}

bool AMediaFormat_getInt32(AMediaFormat *f, const char *name, int32_t *out) {
    Entry *e = entry(f, name);
    if (!e || e->type != V_INT) return false;
    *out = e->i;
    return true;
}

bool AMediaFormat_getBuffer(AMediaFormat *f, const char *name, void **data, size_t *size) {
    Entry *e = entry(f, name);
    if (!e || e->type != V_BUF) return false;
    *data = e->data;
    *size = e->size;
    return true;
}

const char *AMediaFormat_toString(AMediaFormat *f) {
    if (!f) return "";
    size_t at = 0;
    f->text[0] = 0;
    for (int i = 0; i < f->n && at < sizeof f->text - 1; i++) {
        const Entry *e = &f->e[i];
        int n = e->type == V_INT   ? snprintf(f->text + at, sizeof f->text - at, "%s: %" PRId32 ", ", e->key, e->i)
                : e->type == V_STR ? snprintf(f->text + at, sizeof f->text - at, "%s: %s, ", e->key, (char *)e->data)
                                   : snprintf(f->text + at, sizeof f->text - at, "%s: %zu bytes, ", e->key, e->size);
        at += n > 0 ? (size_t)n : 0;
    }
    return f->text;
}

// ---------------------------------------------------------------- surface

static pthread_mutex_t g_surface_lock = PTHREAD_MUTEX_INITIALIZER;
static AVFrame *g_surface_frame;
static uint64_t g_surface_serial;

static void surface_post(AVFrame *frame) {
    pthread_mutex_lock(&g_surface_lock);
    if (!g_surface_frame) g_surface_frame = av_frame_alloc();
    if (g_surface_frame) {
        av_frame_unref(g_surface_frame);
        if (av_frame_ref(g_surface_frame, frame) == 0) g_surface_serial++;
    }
    pthread_mutex_unlock(&g_surface_lock);
}

static void surface_clear(void) { // a new stream must not start on the last picture of the one before
    pthread_mutex_lock(&g_surface_lock);
    if (g_surface_frame) av_frame_unref(g_surface_frame);
    pthread_mutex_unlock(&g_surface_lock);
}

bool media_surface_latest(AVFrame *dst, uint64_t *serial) {
    bool fresh = false;
    pthread_mutex_lock(&g_surface_lock);
    if (g_surface_frame && g_surface_frame->data[0] && g_surface_serial != *serial) {
        av_frame_unref(dst);
        if (av_frame_ref(dst, g_surface_frame) == 0) { *serial = g_surface_serial; fresh = true; }
    }
    pthread_mutex_unlock(&g_surface_lock);
    return fresh;
}

// ---------------------------------------------------------------- AMediaCodec

#define IN_COUNT 4
#define IN_SIZE (4 * 1024 * 1024)
#define OUT_COUNT 8

typedef enum { OUT_FREE, OUT_READY, OUT_HELD } OutState;
typedef struct { AVFrame *frame; OutState state; uint64_t order; } Output;

struct AMediaCodec {
    pthread_mutex_t lock;        // buffers and queues
    pthread_cond_t changed;
    pthread_mutex_t decode_lock; // the FFmpeg context
    enum AVCodecID id;
    AVCodecContext *ctx;
    AVBufferRef *hw;
    uint8_t *in[IN_COUNT];
    bool in_taken[IN_COUNT];
    uint8_t *config; // codec config data waiting to be sent with the next frame
    size_t config_len;
    Output out[OUT_COUNT];
    uint64_t order;
    int width, height; // as last announced
    bool started;
};

const char *media_decoder_for_mime(const char *mime) {
    if (!mime) return NULL;
    if (!strcmp(mime, "video/avc")) return "slink.h264";
    if (!strcmp(mime, "video/hevc")) return "slink.hevc";
    return NULL; // no AV1 hardware on the Switch
}

static AMediaCodec *create(enum AVCodecID id) {
    AMediaCodec *c = calloc(1, sizeof *c);
    if (!c) return NULL;
    c->id = id;
    pthread_mutex_init(&c->lock, NULL);
    pthread_mutex_init(&c->decode_lock, NULL);
    pthread_cond_init(&c->changed, NULL);
    for (int i = 0; i < IN_COUNT; i++) c->in[i] = malloc(IN_SIZE + AV_INPUT_BUFFER_PADDING_SIZE);
    for (int i = 0; i < OUT_COUNT; i++) c->out[i].frame = av_frame_alloc();
    for (int i = 0; i < IN_COUNT; i++)
        if (!c->in[i]) { AMediaCodec_delete(c); return NULL; }
    return c;
}

AMediaCodec *AMediaCodec_createCodecByName(const char *name) {
    if (name && !strcmp(name, "slink.h264")) return create(AV_CODEC_ID_H264);
    if (name && !strcmp(name, "slink.hevc")) return create(AV_CODEC_ID_HEVC);
    media_log("[video] no decoder called %s\n", name ? name : "(null)");
    return NULL;
}
AMediaCodec *AMediaCodec_createDecoderByType(const char *mime) {
    const char *name = media_decoder_for_mime(mime);
    return name ? AMediaCodec_createCodecByName(name) : NULL;
}

static void close_decoder(AMediaCodec *c) {
    pthread_mutex_lock(&c->decode_lock);
    avcodec_free_context(&c->ctx);
    av_buffer_unref(&c->hw);
    pthread_mutex_unlock(&c->decode_lock);
}

media_status_t AMediaCodec_delete(AMediaCodec *c) {
    if (!c) return AMEDIA_ERROR_UNKNOWN;
    AMediaCodec_stop(c);
    close_decoder(c);
    for (int i = 0; i < IN_COUNT; i++) free(c->in[i]);
    for (int i = 0; i < OUT_COUNT; i++) av_frame_free(&c->out[i].frame);
    free(c->config);
    pthread_mutex_destroy(&c->lock);
    pthread_mutex_destroy(&c->decode_lock);
    pthread_cond_destroy(&c->changed);
    free(c);
    return AMEDIA_OK;
}

#ifdef __SWITCH__
static enum AVPixelFormat pick_hardware(AVCodecContext *ctx, const enum AVPixelFormat *formats) {
    (void)ctx;
    for (const enum AVPixelFormat *f = formats; *f != AV_PIX_FMT_NONE; f++)
        if (*f == AV_PIX_FMT_NVTEGRA) return *f;
    media_log("[video] hardware decoding not offered for this stream\n");
    return formats[0];
}
#endif

media_status_t AMediaCodec_configure(AMediaCodec *c, const AMediaFormat *f, ANativeWindow *w, void *crypto, uint32_t flags) {
    (void)w; (void)crypto; (void)flags;
    if (!c) return AMEDIA_ERROR_UNKNOWN;
    close_decoder(c);
    surface_clear();
    media_log("[video] configure: %s\n", AMediaFormat_toString((AMediaFormat *)f));

    const AVCodec *codec = avcodec_find_decoder(c->id);
    if (!codec) return AMEDIA_ERROR_UNKNOWN;
    pthread_mutex_lock(&c->decode_lock);
    c->ctx = avcodec_alloc_context3(codec);
    if (c->ctx) {
        Entry *e = entry(f, "width");
        if (e) c->ctx->width = e->i;
        e = entry(f, "height");
        if (e) c->ctx->height = e->i;
        c->ctx->flags |= AV_CODEC_FLAG_LOW_DELAY;
        c->ctx->thread_count = 1; // frame threading would add latency
#ifdef __SWITCH__
        int err = av_hwdevice_ctx_create(&c->hw, AV_HWDEVICE_TYPE_NVTEGRA, NULL, NULL, 0);
        if (err >= 0) {
            c->ctx->hw_device_ctx = av_buffer_ref(c->hw);
            c->ctx->get_format = pick_hardware;
        } else {
            media_log("[video] no video hardware (%d); decoding in software\n", err);
        }
#endif
        if (avcodec_open2(c->ctx, codec, NULL) < 0) avcodec_free_context(&c->ctx);
    }
    const bool ok = c->ctx != NULL;
    c->width = c->height = 0;
    c->config_len = 0;
    pthread_mutex_unlock(&c->decode_lock);
    return ok ? AMEDIA_OK : AMEDIA_ERROR_UNKNOWN;
}

media_status_t AMediaCodec_start(AMediaCodec *c) {
    if (!c || !c->ctx) return AMEDIA_ERROR_UNKNOWN;
    pthread_mutex_lock(&c->lock);
    c->started = true;
    pthread_mutex_unlock(&c->lock);
    return AMEDIA_OK;
}

static void drop_all(AMediaCodec *c) { // c->lock held
    for (int i = 0; i < IN_COUNT; i++) c->in_taken[i] = false;
    for (int i = 0; i < OUT_COUNT; i++) { av_frame_unref(c->out[i].frame); c->out[i].state = OUT_FREE; }
}

media_status_t AMediaCodec_stop(AMediaCodec *c) {
    if (!c) return AMEDIA_ERROR_UNKNOWN;
    pthread_mutex_lock(&c->lock);
    c->started = false;
    drop_all(c);
    pthread_cond_broadcast(&c->changed);
    pthread_mutex_unlock(&c->lock);
    return AMEDIA_OK;
}

media_status_t AMediaCodec_flush(AMediaCodec *c) {
    if (!c) return AMEDIA_ERROR_UNKNOWN;
    pthread_mutex_lock(&c->decode_lock);
    if (c->ctx) avcodec_flush_buffers(c->ctx);
    c->config_len = 0;
    pthread_mutex_lock(&c->lock);
    drop_all(c);
    pthread_cond_broadcast(&c->changed);
    pthread_mutex_unlock(&c->lock);
    pthread_mutex_unlock(&c->decode_lock);
    return AMEDIA_OK;
}

// Wait for a change; false when the time is up. c->lock held. timeout_us < 0 waits without limit.
static bool wait_change(AMediaCodec *c, const struct timespec *until) {
    if (!until) return pthread_cond_wait(&c->changed, &c->lock) == 0;
    return pthread_cond_timedwait(&c->changed, &c->lock, until) != ETIMEDOUT;
}

static const struct timespec *deadline(struct timespec *ts, int64_t timeout_us) {
    if (timeout_us < 0) return NULL;
    clock_gettime(CLOCK_REALTIME, ts);
    ts->tv_sec += timeout_us / 1000000;
    ts->tv_nsec += (timeout_us % 1000000) * 1000;
    if (ts->tv_nsec >= 1000000000L) { ts->tv_sec++; ts->tv_nsec -= 1000000000L; }
    return ts;
}

ssize_t AMediaCodec_dequeueInputBuffer(AMediaCodec *c, int64_t timeout_us) {
    if (!c) return AMEDIA_ERROR_UNKNOWN;
    struct timespec ts;
    const struct timespec *until = deadline(&ts, timeout_us);
    ssize_t index = AMEDIACODEC_INFO_TRY_AGAIN_LATER;
    pthread_mutex_lock(&c->lock);
    while (c->started) {
        for (int i = 0; i < IN_COUNT; i++)
            if (!c->in_taken[i]) { c->in_taken[i] = true; index = i; break; }
        if (index >= 0 || timeout_us == 0 || !wait_change(c, until)) break;
    }
    pthread_mutex_unlock(&c->lock);
    return index;
}

uint8_t *AMediaCodec_getInputBuffer(AMediaCodec *c, size_t index, size_t *out_size) {
    if (!c || index >= IN_COUNT) return NULL;
    if (out_size) *out_size = IN_SIZE;
    return c->in[index];
}

// Move every frame the decoder has ready into an output slot. decode_lock held.
static void collect_frames(AMediaCodec *c) {
    AVFrame *got = av_frame_alloc();
    if (!got) return;
    while (avcodec_receive_frame(c->ctx, got) == 0) {
#ifdef __SWITCH__
        if (got->format == AV_PIX_FMT_NVTEGRA) { // copy out of the hardware surface (NV12)
            AVFrame *plain = av_frame_alloc();
            if (plain && av_hwframe_transfer_data(plain, got, 0) >= 0) {
                av_frame_copy_props(plain, got);
                av_frame_unref(got);
                av_frame_move_ref(got, plain);
            }
            av_frame_free(&plain);
        }
#endif
        pthread_mutex_lock(&c->lock);
        Output *slot = NULL, *oldest = NULL;
        for (int i = 0; i < OUT_COUNT; i++) {
            Output *o = &c->out[i];
            if (o->state == OUT_FREE) { slot = o; break; }
            if (o->state == OUT_READY && (!oldest || o->order < oldest->order)) oldest = o;
        }
        if (!slot) slot = oldest; // the app is not keeping up: drop the oldest frame it has not seen
        if (slot) {
            av_frame_unref(slot->frame);
            av_frame_move_ref(slot->frame, got);
            slot->state = OUT_READY;
            slot->order = ++c->order;
            pthread_cond_broadcast(&c->changed);
        } else {
            av_frame_unref(got);
        }
        pthread_mutex_unlock(&c->lock);
    }
    av_frame_free(&got);
}

media_status_t AMediaCodec_queueInputBuffer(AMediaCodec *c, size_t index, off_t offset, size_t size, uint64_t time_us, uint32_t flags) {
    if (!c || index >= IN_COUNT || offset < 0 || (size_t)offset > IN_SIZE || size > IN_SIZE - (size_t)offset)
        return AMEDIA_ERROR_UNKNOWN;
    media_status_t status = AMEDIA_OK;
    uint8_t *data = c->in[index] + offset;

    pthread_mutex_lock(&c->decode_lock);
    if (!c->ctx || !c->started) {
        status = AMEDIA_ERROR_UNKNOWN;
    } else if (flags & AMEDIACODEC_BUFFER_FLAG_CODEC_CONFIG) {
        uint8_t *more = realloc(c->config, c->config_len + size);
        if (more) { memcpy(more + c->config_len, data, size); c->config = more; c->config_len += size; }
    } else if (size) {
        AVPacket *pkt = av_packet_alloc();
        if (pkt && av_new_packet(pkt, (int)(c->config_len + size)) == 0) {
            if (c->config_len) memcpy(pkt->data, c->config, c->config_len);
            memcpy(pkt->data + c->config_len, data, size);
            c->config_len = 0;
            pkt->pts = (int64_t)time_us;
            int err = avcodec_send_packet(c->ctx, pkt);
            if (err == AVERROR(EAGAIN)) { collect_frames(c); err = avcodec_send_packet(c->ctx, pkt); }
            if (err < 0) media_log("[video] frame rejected by the decoder (%d)\n", err);
            collect_frames(c);
        } else {
            status = AMEDIA_ERROR_UNKNOWN;
        }
        av_packet_free(&pkt);
    }
    pthread_mutex_unlock(&c->decode_lock);

    pthread_mutex_lock(&c->lock);
    c->in_taken[index] = false;
    pthread_cond_broadcast(&c->changed);
    pthread_mutex_unlock(&c->lock);
    return status;
}

ssize_t AMediaCodec_dequeueOutputBuffer(AMediaCodec *c, AMediaCodecBufferInfo *info, int64_t timeout_us) {
    if (!c) return AMEDIA_ERROR_UNKNOWN;
    struct timespec ts;
    const struct timespec *until = deadline(&ts, timeout_us);
    ssize_t result = AMEDIACODEC_INFO_TRY_AGAIN_LATER;
    pthread_mutex_lock(&c->lock);
    while (c->started) {
        int next = -1;
        for (int i = 0; i < OUT_COUNT; i++)
            if (c->out[i].state == OUT_READY && (next < 0 || c->out[i].order < c->out[next].order)) next = i;
        if (next >= 0) {
            const AVFrame *f = c->out[next].frame;
            if (f->width != c->width || f->height != c->height) { // announce the format before the first such frame
                c->width = f->width;
                c->height = f->height;
                result = AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED;
                break;
            }
            c->out[next].state = OUT_HELD;
            if (info) *info = (AMediaCodecBufferInfo){ 0, 1, f->pts, 0 };
            result = next;
            break;
        }
        if (timeout_us == 0 || !wait_change(c, until)) break;
    }
    pthread_mutex_unlock(&c->lock);
    return result;
}

AMediaFormat *AMediaCodec_getOutputFormat(AMediaCodec *c) {
    AMediaFormat *f = AMediaFormat_new();
    if (!f || !c) return f;
    pthread_mutex_lock(&c->lock);
    AMediaFormat_setInt32(f, "width", c->width);
    AMediaFormat_setInt32(f, "height", c->height);
    AMediaFormat_setInt32(f, "display-width", c->width);
    AMediaFormat_setInt32(f, "display-height", c->height);
    AMediaFormat_setInt32(f, "stride", c->width);
    AMediaFormat_setInt32(f, "crop-left", 0); // FFmpeg frames are already cropped
    AMediaFormat_setInt32(f, "crop-top", 0);
    AMediaFormat_setInt32(f, "crop-right", c->width - 1);
    AMediaFormat_setInt32(f, "crop-bottom", c->height - 1);
    AMediaFormat_setInt32(f, "color-format", 21); // semi-planar YUV 4:2:0
    pthread_mutex_unlock(&c->lock);
    return f;
}

media_status_t AMediaCodec_releaseOutputBuffer(AMediaCodec *c, size_t index, bool render) {
    if (!c || index >= OUT_COUNT) return AMEDIA_ERROR_UNKNOWN;
    media_status_t status = AMEDIA_ERROR_UNKNOWN;
    pthread_mutex_lock(&c->lock);
    if (c->out[index].state == OUT_HELD) {
        if (render) surface_post(c->out[index].frame);
        av_frame_unref(c->out[index].frame);
        c->out[index].state = OUT_FREE;
        pthread_cond_broadcast(&c->changed);
        status = AMEDIA_OK;
    }
    pthread_mutex_unlock(&c->lock);
    return status;
}

media_status_t AMediaCodec_releaseOutputBufferAtTime(AMediaCodec *c, size_t index, int64_t time_ns) {
    (void)time_ns; // shown at the next present
    return AMediaCodec_releaseOutputBuffer(c, index, true);
}
