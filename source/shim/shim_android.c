// Android NDK pieces that have a trivial or purely local Horizon equivalent.
// (MediaCodec, ANativeWindow, OpenSL ES, EGL/GLES and sockets are separate work items.)
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#include "shim.h"

static const char k_prio[] = "?!VDIWEF";
static int b_log_print(int prio, const char *tag, const char *fmt, ...) {
    char msg[768];
    va_list a; va_start(a, fmt); vsnprintf(msg, sizeof msg, fmt, a); va_end(a);
    shim_log("[%c/%s] %s\n", k_prio[(prio >= 0 && prio < 8) ? prio : 0], tag ? tag : "?", msg);
    return 1;
}
static int b_log_write(int prio, const char *tag, const char *text) { return b_log_print(prio, tag, "%s", text); }
static void b_set_abort_message(const char *m) { shim_log("abort message: %s\n", m ? m : "(null)"); }

// Steam lists a device by its maker and model, which is how the Android app names a phone. Here the console's
// own name takes their place when it has one.
static char g_device_name[0x81];
void shim_set_device_name(const char *name) { snprintf(g_device_name, sizeof g_device_name, "%s", name); }

static int b_prop_get(const char *name, char *value) {
    const char *v = "";
    const bool named = g_device_name[0] != 0;
    if (!strcmp(name, "ro.product.model")) v = named ? g_device_name : "Switch";
    else if (!strcmp(name, "ro.product.manufacturer")) v = named ? "" : "Nintendo";
    else if (!strcmp(name, "ro.build.version.sdk")) v = "30";
    else if (!strcmp(name, "ro.product.cpu.abi")) v = "arm64-v8a";
    else shim_gap("system property %s asked for, answered with an empty value", name);
    strcpy(value, v); // callers pass a PROP_VALUE_MAX (92) buffer
    return (int)strlen(v);
}

// AMediaFormat key constants are `const char *` variables exported by libmediandk.
static const char *k_key_width = "width", *k_key_height = "height", *k_key_mime = "mime";

// OpenSL ES: only libsteamwebrtc's vestigial WebRTC voice engine uses it (the real stream audio goes
// through SDL3). Failing slCreateEngine makes WebRTC skip its audio device instead of crashing.
#define SL_RESULT_FEATURE_UNSUPPORTED 12u
static struct { uint32_t a, b, c, d; } k_iid_dummy[7];
static const void *k_sl_iid[7] = { &k_iid_dummy[0], &k_iid_dummy[1], &k_iid_dummy[2], &k_iid_dummy[3], &k_iid_dummy[4], &k_iid_dummy[5], &k_iid_dummy[6] };
static uint32_t b_slCreateEngine(void **engine, uint32_t n, const void *opts, uint32_t nif, const void *ifs, const void *req) {
    (void)n; (void)opts; (void)nif; (void)ifs; (void)req;
    if (engine) *engine = NULL;
    shim_log("[opensl] slCreateEngine -> unsupported (WebRTC will run without an audio device)\n");
    return SL_RESULT_FEATURE_UNSUPPORTED;
}

const ShimSym g_shim_android[] = {
    SHIM_AS("slCreateEngine", b_slCreateEngine),
    SHIM_DATA("SL_IID_ENGINE", k_sl_iid[0]), SHIM_DATA("SL_IID_PLAY", k_sl_iid[1]), SHIM_DATA("SL_IID_RECORD", k_sl_iid[2]),
    SHIM_DATA("SL_IID_VOLUME", k_sl_iid[3]), SHIM_DATA("SL_IID_BUFFERQUEUE", k_sl_iid[4]),
    SHIM_DATA("SL_IID_ANDROIDSIMPLEBUFFERQUEUE", k_sl_iid[5]), SHIM_DATA("SL_IID_ANDROIDCONFIGURATION", k_sl_iid[6]),
    SHIM_AS("__android_log_print", b_log_print), SHIM_AS("__android_log_write", b_log_write),
    SHIM_AS("android_set_abort_message", b_set_abort_message), SHIM_AS("__system_property_get", b_prop_get),
    SHIM_DATA("AMEDIAFORMAT_KEY_WIDTH", k_key_width), SHIM_DATA("AMEDIAFORMAT_KEY_HEIGHT", k_key_height),
    SHIM_DATA("AMEDIAFORMAT_KEY_MIME", k_key_mime),
    // zlib: identical ABI, passed straight through
    SHIM_FN(zlibVersion), SHIM_FN(adler32), SHIM_FN(crc32), SHIM_FN(compress), SHIM_FN(compress2),
    SHIM_FN(uncompress), SHIM_FN(deflate), SHIM_FN(deflateEnd), SHIM_FN(deflateInit_), SHIM_FN(deflateInit2_),
    SHIM_FN(deflateReset), SHIM_FN(inflate), SHIM_FN(inflateEnd), SHIM_FN(inflateInit_), SHIM_FN(inflateInit2_),
    SHIM_FN(inflateReset), SHIM_FN(inflateReset2), SHIM_FN(inflateSetDictionary),
};
const size_t g_shim_android_count = sizeof g_shim_android / sizeof g_shim_android[0];
