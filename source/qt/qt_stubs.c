#include "qt_stubs.h"

static void *egl_handle(void) { return (void *)1; }
static int egl_ok(void) { return 1; }
static int egl_initialize(void *d, int *major, int *minor) {
    (void)d;
    if (major) *major = 1;
    if (minor) *minor = 4;
    return 1;
}
static int egl_choose(void *d, const int *attribs, void **configs, int size, int *count) {
    (void)d; (void)attribs;
    if (configs && size > 0) configs[0] = (void *)2;
    if (count) *count = 1;
    return 1;
}
static int egl_attrib(void *d, void *c, int attribute, int *value) {
    (void)d; (void)c;
    // colour sizes 8; ES2 renderable; window and pbuffer surfaces
    *value = (attribute >= 0x3020 && attribute <= 0x3024) ? 8 : attribute == 0x3040 ? 4 : attribute == 0x3033 ? 5 : 0;
    return 1;
}
static int egl_error(void) { return 0x3000; } // EGL_SUCCESS
static const char *egl_string(void *d, int what) { (void)d; (void)what; return ""; }
static void *nothing(void) { return NULL; }
static int zero(void) { return 0; }
static int minus1(void) { return -1; }

const ShimSym g_shim_qt[] = {
    SHIM_AS("eglGetDisplay", egl_handle), SHIM_AS("eglInitialize", egl_initialize), SHIM_AS("eglChooseConfig", egl_choose),
    SHIM_AS("eglGetConfigAttrib", egl_attrib), SHIM_AS("eglGetError", egl_error), SHIM_AS("eglQueryString", egl_string),
    SHIM_AS("eglBindAPI", egl_ok), SHIM_AS("eglCreateContext", egl_handle), SHIM_AS("eglCreateWindowSurface", egl_handle),
    SHIM_AS("eglCreatePbufferSurface", egl_handle), SHIM_AS("eglMakeCurrent", egl_ok), SHIM_AS("eglSwapBuffers", egl_ok),
    SHIM_AS("eglSwapInterval", egl_ok), SHIM_AS("eglDestroySurface", egl_ok), SHIM_AS("eglDestroyContext", egl_ok),
    SHIM_AS("eglTerminate", egl_ok), SHIM_AS("eglGetCurrentContext", nothing), SHIM_AS("eglGetCurrentDisplay", nothing),
    SHIM_AS("eglGetCurrentSurface", nothing), SHIM_AS("eglGetProcAddress", nothing), SHIM_AS("eglQueryContext", zero),
    SHIM_AS("AAssetManager_fromJava", nothing), SHIM_AS("AAssetManager_open", nothing), SHIM_AS("AAsset_close", zero),
    SHIM_AS("AAsset_getLength", zero), SHIM_AS("AAsset_read", zero), SHIM_AS("AAsset_seek", minus1),
    SHIM_AS("AndroidBitmap_getInfo", minus1), SHIM_AS("AndroidBitmap_lockPixels", minus1), SHIM_AS("AndroidBitmap_unlockPixels", zero),
};
const size_t g_shim_qt_count = sizeof g_shim_qt / sizeof g_shim_qt[0];

void *qt_stub_gl(const char *name) {
    return name[0] == 'g' && name[1] == 'l' && name[2] >= 'A' && name[2] <= 'Z' ? (void *)zero : NULL;
}
