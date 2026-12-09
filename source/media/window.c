#include "window.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#define MAX_WINDOWS 8
struct ANativeWindow {
    void *surface;
    int refs, width, height;
    uint8_t *back, *front; // raster surfaces only
    uint64_t serial;
};

static ANativeWindow g_video; // every surface that is not registered
static ANativeWindow g_raster[MAX_WINDOWS];
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;

static ANativeWindow *find(void *surface) {
    for (int i = 0; i < MAX_WINDOWS; i++)
        if (g_raster[i].surface == surface && surface) return &g_raster[i];
    return NULL;
}

bool window_add_raster(void *surface, int width, int height) {
    if (!surface || width <= 0 || height <= 0 || width > 4096 || height > 4096) return false;
    pthread_mutex_lock(&g_lock);
    ANativeWindow *w = find(surface);
    for (int i = 0; !w && i < MAX_WINDOWS; i++)
        if (!g_raster[i].surface && !g_raster[i].refs) w = &g_raster[i];
    // all taken by surfaces removed long ago that were never released: take one of those again
    static int next;
    for (int i = 0; !w && i < MAX_WINDOWS; i++, next = (next + 1) % MAX_WINDOWS)
        if (!g_raster[next].surface) { w = &g_raster[next]; w->refs = 0; }
    bool ok = false;
    if (w) {
        free(w->back);
        free(w->front);
        w->back = calloc((size_t)width * height, 4);
        w->front = calloc((size_t)width * height, 4);
        w->surface = surface;
        w->width = width;
        w->height = height;
        w->serial = 0;
        ok = w->back && w->front;
    }
    pthread_mutex_unlock(&g_lock);
    return ok;
}

void window_remove(void *surface) {
    pthread_mutex_lock(&g_lock);
    ANativeWindow *w = find(surface);
    if (w) w->surface = NULL; // buffers stay until the slot is reused, in case a painter still holds them
    pthread_mutex_unlock(&g_lock);
}

bool window_read(void *surface, uint8_t *dst, uint64_t *serial) {
    bool fresh = false;
    pthread_mutex_lock(&g_lock);
    ANativeWindow *w = find(surface);
    if (w && w->front && w->serial != *serial) {
        memcpy(dst, w->front, (size_t)w->width * w->height * 4);
        *serial = w->serial;
        fresh = true;
    }
    pthread_mutex_unlock(&g_lock);
    return fresh;
}

ANativeWindow *ANativeWindow_fromSurface(void *env, void *surface) {
    (void)env;
    if (!surface) return NULL;
    pthread_mutex_lock(&g_lock);
    ANativeWindow *w = find(surface);
    if (!w) w = &g_video;
    w->refs++;
    pthread_mutex_unlock(&g_lock);
    return w;
}

void ANativeWindow_acquire(ANativeWindow *w) {
    if (!w) return;
    pthread_mutex_lock(&g_lock);
    w->refs++;
    pthread_mutex_unlock(&g_lock);
}

void ANativeWindow_release(ANativeWindow *w) {
    if (!w) return;
    pthread_mutex_lock(&g_lock);
    if (w->refs > 0) w->refs--;
    pthread_mutex_unlock(&g_lock);
}

int32_t ANativeWindow_getWidth(ANativeWindow *w) { return w ? w->width : -1; }
int32_t ANativeWindow_getHeight(ANativeWindow *w) { return w ? w->height : -1; }

int32_t ANativeWindow_lock(ANativeWindow *w, ANativeWindow_Buffer *out, void *dirty) {
    (void)dirty; // the whole buffer persists between frames, so partial repaints are fine
    if (!w || !out || !w->back) return -1;
    *out = (ANativeWindow_Buffer){ w->width, w->height, w->width, WINDOW_FORMAT_RGBA_8888, w->back, { 0 } };
    return 0;
}

int32_t ANativeWindow_unlockAndPost(ANativeWindow *w) {
    if (!w || !w->back) return -1;
    pthread_mutex_lock(&g_lock);
    memcpy(w->front, w->back, (size_t)w->width * w->height * 4);
    w->serial++;
    pthread_mutex_unlock(&g_lock);
    return 0;
}
