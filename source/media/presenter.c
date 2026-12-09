#include "presenter.h"
#include "ui/overlay.h"

#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "shim/shim.h"
#include "media_codec.h"

void media_log(const char *fmt, ...) {
    char text[1200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    shim_log("%s", text);
}

static pthread_mutex_t g_cursor_lock = PTHREAD_MUTEX_INITIALIZER;
static struct {
    uint32_t *pixels;
    int w, h, hot_x, hot_y;
    float x, y, scale; // x,y: fraction of the video rectangle
    bool visible, changed;
} g_cursor = { .scale = 1.0f };

// ---- video (all on libmain's render thread)

static SDL_Texture *g_video;
static int g_video_w, g_video_h;
static AVFrame *g_frame;
static uint64_t g_serial;
static uint8_t *g_chroma;
static size_t g_chroma_size;
static bool g_reported;
static SDL_Colorspace g_colorspace;
extern void slink_set_texture_colorspace(SDL_Texture *texture, SDL_Colorspace colorspace); // tools/sdl-patches

SDL_Texture *presenter_create_texture(SDL_Renderer *r, SDL_PixelFormat format, SDL_TextureAccess access, int w, int h) {
    if (format != SDL_PIXELFORMAT_EXTERNAL_OES) return SDL_CreateTexture(r, format, access, w, h);

    SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_FORMAT_NUMBER, SDL_PIXELFORMAT_NV12);
    SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_ACCESS_NUMBER, SDL_TEXTUREACCESS_STREAMING);
    SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_WIDTH_NUMBER, w);
    SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_HEIGHT_NUMBER, h);
    SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_COLORSPACE_NUMBER, SDL_COLORSPACE_BT709_LIMITED);
    SDL_Texture *t = SDL_CreateTextureWithProperties(r, props);
    SDL_DestroyProperties(props);
    if (!t) { shim_log("[video] could not create the picture texture: %s\n", SDL_GetError()); return NULL; }

    // black until the first frame arrives
    const int cw = (w + 1) & ~1, ch = (h + 1) / 2;
    uint8_t *black = malloc((size_t)cw * h + (size_t)cw * ch);
    if (black) {
        memset(black, 16, (size_t)cw * h);
        memset(black + (size_t)cw * h, 128, (size_t)cw * ch);
        SDL_UpdateNVTexture(t, NULL, black, cw, black + (size_t)cw * h, cw);
        free(black);
    }
    g_video = t;
    g_video_w = w;
    g_video_h = h;
    g_serial = 0;
    g_reported = false;
    g_colorspace = SDL_COLORSPACE_BT709_LIMITED; // as created above
    pthread_mutex_lock(&g_cursor_lock);
    g_cursor.changed = true; // the renderer, and the cursor's texture with it, may be new
    pthread_mutex_unlock(&g_cursor_lock);
    shim_log("[video] picture texture %dx%d\n", w, h);
    return t;
}

void presenter_destroy_texture(SDL_Texture *t) {
    if (t && t == g_video) g_video = NULL;
    SDL_DestroyTexture(t);
}

static void upload(const AVFrame *f) {
    const SDL_Rect area = { 0, 0, f->width < g_video_w ? f->width : g_video_w, f->height < g_video_h ? f->height : g_video_h };
    if (!g_reported) {
        g_reported = true;
        shim_log("[video] first frame %dx%d format %d colorspace %d range %d\n", f->width, f->height, f->format,
                 f->colorspace, f->color_range);
    }
    // Steam usually sends full range; treated as limited, blacks are crushed and whites clipped.
    const bool full = f->color_range == AVCOL_RANGE_JPEG || f->format == AV_PIX_FMT_YUVJ420P;
    const bool bt601 = f->colorspace == AVCOL_SPC_BT470BG || f->colorspace == AVCOL_SPC_SMPTE170M;
    const SDL_Colorspace colorspace = bt601 ? (full ? SDL_COLORSPACE_BT601_FULL : SDL_COLORSPACE_BT601_LIMITED)
                                            : (full ? SDL_COLORSPACE_BT709_FULL : SDL_COLORSPACE_BT709_LIMITED);
    if (colorspace != g_colorspace) {
        slink_set_texture_colorspace(g_video, colorspace);
        g_colorspace = colorspace;
    }
    if (f->format == AV_PIX_FMT_NV12) {
        SDL_UpdateNVTexture(g_video, &area, f->data[0], f->linesize[0], f->data[1], f->linesize[1]);
    } else if (f->format == AV_PIX_FMT_YUV420P || f->format == AV_PIX_FMT_YUVJ420P) { // software fallback
        const int cw = (area.w + 1) / 2, ch = (area.h + 1) / 2;
        const size_t need = (size_t)cw * 2 * ch;
        if (need > g_chroma_size) {
            free(g_chroma);
            g_chroma = malloc(need);
            g_chroma_size = g_chroma ? need : 0;
        }
        if (!g_chroma) return;
        for (int y = 0; y < ch; y++) {
            const uint8_t *u = f->data[1] + (size_t)y * f->linesize[1], *v = f->data[2] + (size_t)y * f->linesize[2];
            uint8_t *d = g_chroma + (size_t)y * cw * 2;
            for (int x = 0; x < cw; x++) { d[2 * x] = u[x]; d[2 * x + 1] = v[x]; }
        }
        SDL_UpdateNVTexture(g_video, &area, f->data[0], f->linesize[0], g_chroma, cw * 2);
    }
}

static void update_video_texture(void) {
    if (!g_frame) g_frame = av_frame_alloc();
    if (g_video && g_frame && media_surface_latest(g_frame, &g_serial)) {
        upload(g_frame);
        av_frame_unref(g_frame);
    }
}

// ---- cursor (set from stream threads, drawn on the render thread)

static SDL_Rect g_rect; // where the video is shown, window pixels
static SDL_Texture *g_cursor_tex;
static SDL_Renderer *g_cursor_renderer;

static void set_cursor(const uint32_t *argb, int w, int h, int hot_x, int hot_y) {
    if (!argb || w <= 0 || h <= 0 || w > 512 || h > 512) return;
    uint32_t *copy = malloc((size_t)w * h * 4);
    if (!copy) return;
    memcpy(copy, argb, (size_t)w * h * 4);
    pthread_mutex_lock(&g_cursor_lock);
    free(g_cursor.pixels);
    g_cursor.pixels = copy;
    g_cursor.w = w;
    g_cursor.h = h;
    g_cursor.hot_x = hot_x;
    g_cursor.hot_y = hot_y;
    g_cursor.changed = true;
    pthread_mutex_unlock(&g_cursor_lock);
}
static void move_cursor(float x, float y, float scale) {
    pthread_mutex_lock(&g_cursor_lock);
    g_cursor.x = x;
    g_cursor.y = y;
    g_cursor.scale = scale > 0 ? scale : 1.0f;
    pthread_mutex_unlock(&g_cursor_lock);
}
static void show_cursor(int visible) {
    pthread_mutex_lock(&g_cursor_lock);
    g_cursor.visible = visible != 0;
    pthread_mutex_unlock(&g_cursor_lock);
}
static void set_video_display_rect(int x, int y, int w, int h) {
    pthread_mutex_lock(&g_cursor_lock);
    g_rect = (SDL_Rect){ x, y, w, h };
    pthread_mutex_unlock(&g_cursor_lock);
}

// Placement follows SteamLink.updateCursorLayerLocked in the Android app.
static void draw_cursor(SDL_Renderer *r) {
    pthread_mutex_lock(&g_cursor_lock);
    if (g_cursor.visible && g_cursor.pixels) {
        if (g_cursor.changed || g_cursor_renderer != r) {
            if (g_cursor_tex && g_cursor_renderer == r) SDL_DestroyTexture(g_cursor_tex);
            g_cursor_tex = SDL_CreateTexture(r, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, g_cursor.w, g_cursor.h);
            if (g_cursor_tex) {
                SDL_UpdateTexture(g_cursor_tex, NULL, g_cursor.pixels, g_cursor.w * 4);
                SDL_SetTextureBlendMode(g_cursor_tex, SDL_BLENDMODE_BLEND);
            }
            g_cursor_renderer = r;
            g_cursor.changed = false;
        }
        SDL_Rect area = g_rect;
        if (area.w <= 0 || area.h <= 0) SDL_GetRenderOutputSize(r, &area.w, &area.h);
        const SDL_FRect dst = { area.x + g_cursor.x * area.w - SDL_roundf(g_cursor.hot_x * g_cursor.scale),
                                area.y + g_cursor.y * area.h - SDL_roundf(g_cursor.hot_y * g_cursor.scale),
                                SDL_roundf(g_cursor.w * g_cursor.scale), SDL_roundf(g_cursor.h * g_cursor.scale) };
        if (g_cursor_tex) SDL_RenderTexture(r, g_cursor_tex, NULL, &dst);
    }
    pthread_mutex_unlock(&g_cursor_lock);
}

bool presenter_render_present(SDL_Renderer *r) {
    if (g_video) draw_cursor(r); // only while a stream is up
    overlay_draw(r);
    return SDL_RenderPresent(r);
}

void presenter_fill_ops(JniHostOps *ops) {
    ops->update_video_texture = update_video_texture;
    ops->set_video_display_rect = set_video_display_rect;
    ops->set_cursor = set_cursor;
    ops->move_cursor = move_cursor;
    ops->show_cursor = show_cursor;
    ops->find_best_decoder = media_decoder_for_mime;
}
