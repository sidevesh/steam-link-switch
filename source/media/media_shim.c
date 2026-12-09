// The NDK media symbols as the guest libraries import them.
#include "shim/shim.h"
#include "media_codec.h"

const ShimSym g_shim_media[] = {
    SHIM_FN(AMediaFormat_new), SHIM_FN(AMediaFormat_delete), SHIM_FN(AMediaFormat_setInt32),
    SHIM_FN(AMediaFormat_setString), SHIM_FN(AMediaFormat_setBuffer), SHIM_FN(AMediaFormat_getInt32),
    SHIM_FN(AMediaFormat_getBuffer), SHIM_FN(AMediaFormat_toString),
    SHIM_FN(AMediaCodec_createCodecByName), SHIM_FN(AMediaCodec_createDecoderByType), SHIM_FN(AMediaCodec_delete),
    SHIM_FN(AMediaCodec_configure), SHIM_FN(AMediaCodec_start), SHIM_FN(AMediaCodec_stop), SHIM_FN(AMediaCodec_flush),
    SHIM_FN(AMediaCodec_dequeueInputBuffer), SHIM_FN(AMediaCodec_getInputBuffer), SHIM_FN(AMediaCodec_queueInputBuffer),
    SHIM_FN(AMediaCodec_dequeueOutputBuffer), SHIM_FN(AMediaCodec_getOutputFormat),
    SHIM_FN(AMediaCodec_releaseOutputBuffer), SHIM_FN(AMediaCodec_releaseOutputBufferAtTime),
    SHIM_FN(ANativeWindow_fromSurface), SHIM_FN(ANativeWindow_acquire), SHIM_FN(ANativeWindow_release),
    SHIM_FN(ANativeWindow_lock), SHIM_FN(ANativeWindow_unlockAndPost),
    SHIM_FN(ANativeWindow_getWidth), SHIM_FN(ANativeWindow_getHeight),
};
const size_t g_shim_media_count = sizeof g_shim_media / sizeof g_shim_media[0];
