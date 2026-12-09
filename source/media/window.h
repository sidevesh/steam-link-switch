// ANativeWindow: the surfaces native code draws into.
//  - the video surface: only passed to the decoder, never locked;
//  - "raster" surfaces (Qt's menus): locked, painted into and posted; the host then displays them.
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct ANativeWindow ANativeWindow;

#define WINDOW_FORMAT_RGBA_8888 1
typedef struct {
    int32_t width, height, stride, format;
    void *bits;
    uint32_t reserved[6];
} ANativeWindow_Buffer;

ANativeWindow *ANativeWindow_fromSurface(void *jni_env, void *surface);
void ANativeWindow_acquire(ANativeWindow *w);
void ANativeWindow_release(ANativeWindow *w);
int32_t ANativeWindow_lock(ANativeWindow *w, ANativeWindow_Buffer *out, void *dirty_rect);
int32_t ANativeWindow_unlockAndPost(ANativeWindow *w);
int32_t ANativeWindow_getWidth(ANativeWindow *w);
int32_t ANativeWindow_getHeight(ANativeWindow *w);

// Register `surface` (a Java object) as a raster surface of the given size. Returns false if full.
bool window_add_raster(void *surface, int width, int height);
void window_remove(void *surface);
// Copies the newest posted picture (RGBA) of a raster surface into `dst` (width*height*4 bytes) if it is
// newer than *serial.
bool window_read(void *surface, uint8_t *dst, uint64_t *serial);
