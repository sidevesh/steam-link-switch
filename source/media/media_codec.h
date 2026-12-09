// The parts of Android's NDK media API that Steam Link imports (AMediaCodec, AMediaFormat,
// ANativeWindow), implemented on FFmpeg. On the Switch FFmpeg decodes H.264/HEVC on the video
// hardware (nvtegra). Decoded frames released "to the surface" are picked up by the presenter.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#include <libavutil/frame.h>

#include "window.h"

typedef struct AMediaCodec AMediaCodec;
typedef struct AMediaFormat AMediaFormat;
typedef int media_status_t;

#define AMEDIA_OK 0
#define AMEDIA_ERROR_UNKNOWN (-10000)
#define AMEDIACODEC_INFO_TRY_AGAIN_LATER (-1)
#define AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED (-2)
#define AMEDIACODEC_BUFFER_FLAG_CODEC_CONFIG 2
#define AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM 4

typedef struct {
    int32_t offset;
    int32_t size;
    int64_t presentationTimeUs;
    uint32_t flags;
} AMediaCodecBufferInfo;

AMediaFormat *AMediaFormat_new(void);
media_status_t AMediaFormat_delete(AMediaFormat *f);
void AMediaFormat_setInt32(AMediaFormat *f, const char *name, int32_t value);
void AMediaFormat_setString(AMediaFormat *f, const char *name, const char *value);
void AMediaFormat_setBuffer(AMediaFormat *f, const char *name, const void *data, size_t size);
bool AMediaFormat_getInt32(AMediaFormat *f, const char *name, int32_t *out);
bool AMediaFormat_getBuffer(AMediaFormat *f, const char *name, void **data, size_t *size);
const char *AMediaFormat_toString(AMediaFormat *f);

AMediaCodec *AMediaCodec_createCodecByName(const char *name);
AMediaCodec *AMediaCodec_createDecoderByType(const char *mime);
media_status_t AMediaCodec_delete(AMediaCodec *c);
media_status_t AMediaCodec_configure(AMediaCodec *c, const AMediaFormat *f, ANativeWindow *w, void *crypto, uint32_t flags);
media_status_t AMediaCodec_start(AMediaCodec *c);
media_status_t AMediaCodec_stop(AMediaCodec *c);
media_status_t AMediaCodec_flush(AMediaCodec *c);
ssize_t AMediaCodec_dequeueInputBuffer(AMediaCodec *c, int64_t timeout_us);
uint8_t *AMediaCodec_getInputBuffer(AMediaCodec *c, size_t index, size_t *out_size);
media_status_t AMediaCodec_queueInputBuffer(AMediaCodec *c, size_t index, off_t offset, size_t size, uint64_t time_us, uint32_t flags);
ssize_t AMediaCodec_dequeueOutputBuffer(AMediaCodec *c, AMediaCodecBufferInfo *info, int64_t timeout_us);
AMediaFormat *AMediaCodec_getOutputFormat(AMediaCodec *c);
media_status_t AMediaCodec_releaseOutputBuffer(AMediaCodec *c, size_t index, bool render);
media_status_t AMediaCodec_releaseOutputBufferAtTime(AMediaCodec *c, size_t index, int64_t time_ns);

// "video/avc" and "video/hevc" are supported; the name to hand to createCodecByName, else NULL.
const char *media_decoder_for_mime(const char *mime);

// The newest frame released for display. Fills `dst` and returns true if it is newer than *serial.
bool media_surface_latest(AVFrame *dst, uint64_t *serial);

// Provided by the host app.
void media_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
