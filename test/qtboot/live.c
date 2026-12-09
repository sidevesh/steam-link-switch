// LIVE=1: commands are read from /out/cmd as lines are added to it, one after another:
//   tap X Y | fingers N X Y [SECONDS] | press NAME [SECONDS] | wait SECONDS | quit
//   (fingers: N fingers touch the screen, X and Y from 0 to 1, as a touch screen would report them)
// During a stream the picture libmain draws is saved to /out/stream.ppm about once a second.
#define _GNU_SOURCE
#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "app/handoff.h"
#include "app/lifecycle.h"
#include "app/stream.h"
#include "input/pads.h"
#include "live.h"
#include "media/presenter.h"
#include "qt/qt_boot.h"
#include "shim/shim.h"
#include "ui/system_ui.h"

void pad_host_press(const char *name, double length);
void pad_host_script(double seconds);

static ElfLoader *g_loader;
static int g_quit, g_streaming;

static double now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

static void start_streaming(int argc, const char *const *argv, int flags) { // on a Qt thread; blocks
    fprintf(stderr, "live: the menus ask to stream\n");
    handoff_request(argc, argv, flags);
}
static void shell_complete(void) { g_quit = 1; }

void live_start(ElfLoader *loader) {
    g_loader = loader;
    stream_install_java_ops(start_streaming, shell_complete);
}

int live_quit(void) { return g_quit; }

void live_pump(void) {
    static long offset;
    static double busy_until;
    if (!getenv("LIVE") || now() < busy_until) return;
    FILE *f = fopen("/out/cmd", "r");
    if (!f) return;
    char line[128];
    if (!fseek(f, offset, SEEK_SET) && fgets(line, sizeof line, f) && strchr(line, '\n')) {
        offset = ftell(f);
        int x, y, n;
        float fx, fy;
        char name[16];
        double seconds = 0.15;
        if (sscanf(line, "tap %d %d", &x, &y) == 2) {
            fprintf(stderr, "tap %d,%d\n", x, y);
            qt_boot_mouse(0, x, y);
            usleep(100000);
            qt_boot_mouse(2, x, y);
            busy_until = now() + 1.0;
        } else if (sscanf(line, "fingers %d %f %f %lf", &n, &fx, &fy, &seconds) >= 3) {
            fprintf(stderr, "fingers %d at %.2f,%.2f\n", n, fx, fy);
            int nwin = 0; // the Switch's driver tags finger events with its window
            SDL_Window **wins = SDL_GetWindows(&nwin);
            const SDL_WindowID win = nwin ? SDL_GetWindowID(wins[0]) : 0;
            int ww = 1280, wh = 720;
            if (nwin) SDL_GetWindowSize(wins[0], &ww, &wh);
            SDL_free(wins);
            for (int up = 0; up < 3; up++) { // down, a little movement, up
                if (up == 1) usleep((useconds_t)(seconds * 5e5));
                if (n == 1) { // SDL also turns a touch into mouse events (SDL_TOUCH_MOUSEID)
                    SDL_Event m = { 0 };
                    m.type = up ? SDL_EVENT_MOUSE_BUTTON_UP : SDL_EVENT_MOUSE_BUTTON_DOWN;
                    if (up == 1) m.type = SDL_EVENT_MOUSE_MOTION;
                    m.motion.timestamp = SDL_GetTicksNS();
                    m.motion.windowID = win;
                    m.motion.which = SDL_TOUCH_MOUSEID;
                    m.motion.x = fx * ww;
                    m.motion.y = fy * wh;
                    if (up != 1) { m.button.button = SDL_BUTTON_LEFT; m.button.down = !up; m.button.clicks = 1; }
                    else m.motion.state = SDL_BUTTON_LMASK;
                    if (!up) { SDL_Event mm = m; mm.type = SDL_EVENT_MOUSE_MOTION; mm.motion.state = 0; SDL_PushEvent(&mm); }
                    SDL_PushEvent(&m);
                }
                for (int i = 0; i < n && i < 10; i++) {
                    SDL_Event e = { 0 };
                    e.type = up == 2 ? SDL_EVENT_FINGER_UP : up ? SDL_EVENT_FINGER_MOTION : SDL_EVENT_FINGER_DOWN;
                    e.tfinger.windowID = win;
                    e.tfinger.timestamp = SDL_GetTicksNS();
                    e.tfinger.touchID = 1;
                    e.tfinger.fingerID = i + 1;
                    e.tfinger.x = fx + 0.03f * i + (up ? 0.002f : 0);
                    e.tfinger.y = fy;
                    e.tfinger.pressure = up == 2 ? 0.0f : 1.0f;
                    SDL_PushEvent(&e);
                }
                if (up == 1) usleep((useconds_t)(seconds * 5e5));
            }
            busy_until = now() + 1.0;
        } else if (sscanf(line, "press %15s %lf", name, &seconds) >= 1) {
            pad_host_press(name, seconds);
            busy_until = now() + seconds + 0.5;
        } else if (sscanf(line, "wait %lf", &seconds) == 1) {
            busy_until = now() + seconds;
        } else if (!strncmp(line, "quit", 4)) {
            g_quit = 1;
        }
    }
    fclose(f);
}

void live_run_stream(void) {
    StreamRequest request;
    if (!handoff_take(&request)) return;
    g_streaming = 1;
    const int result = stream_run(g_loader, &request);
    g_streaming = 0;
    handoff_release(&request);
    fprintf(stderr, "live: the stream ended with %d\n", result);
    handoff_finish(result);
}

// ---- what the Switch's video driver does during a stream: pumping events from the main thread also runs
// the controllers (the video driver ignores pumps from other threads). Which calls pump, and where, is logged.
static void pump_during_stream(const char *how) {
    if (!g_streaming) return;
    static const char *said[8];
    static int nsaid;
    static __thread const char *mine;
    const int main_thread = gettid() == getpid();
    if (mine != how && nsaid < 8) {
        mine = how;
        said[nsaid++] = how;
        fprintf(stderr, "live: %s from %s\n", how, main_thread ? "the main thread" : "another thread");
    }
    if (!main_thread) return;
    live_pump();
    pad_host_script(0);
    pads_pump();
}
bool live_poll_event(SDL_Event *e) {
    pump_during_stream("SDL_PollEvent");
    return SDL_PollEvent(e);
}
void live_pump_events(void) {
    pump_during_stream("SDL_PumpEvents");
    SDL_PumpEvents();
}

// The PC test has no OpenGL: the stream's window is made without it and drawn by SDL's software renderer.
SDL_Window *live_create_window(SDL_PropertiesID properties) {
    SDL_SetBooleanProperty(properties, SDL_PROP_WINDOW_CREATE_OPENGL_BOOLEAN, false);
    const Sint64 flags = SDL_GetNumberProperty(properties, SDL_PROP_WINDOW_CREATE_FLAGS_NUMBER, 0);
    SDL_SetNumberProperty(properties, SDL_PROP_WINDOW_CREATE_FLAGS_NUMBER, flags & ~(Sint64)SDL_WINDOW_OPENGL);
    return SDL_CreateWindowWithProperties(properties);
}

// libmain chooses its video path by the renderer's name: say what the Switch's is.
const char *live_renderer_name(SDL_Renderer *r) { (void)r; return "opengles2"; }

static void save(SDL_Renderer *r) {
    SDL_Surface *s = SDL_RenderReadPixels(r, NULL);
    SDL_Surface *rgb = s ? SDL_ConvertSurface(s, SDL_PIXELFORMAT_RGB24) : NULL;
    if (rgb) {
        FILE *f = fopen("/out/stream.tmp", "wb");
        if (f) {
            fprintf(f, "P6\n%d %d\n255\n", rgb->w, rgb->h);
            for (int y = 0; y < rgb->h; y++) fwrite((char *)rgb->pixels + y * rgb->pitch, 3, rgb->w, f);
            fclose(f);
            rename("/out/stream.tmp", "/out/stream.ppm");
        }
    }
    SDL_DestroySurface(rgb);
    SDL_DestroySurface(s);
}
bool live_render_present(SDL_Renderer *r) {
    static double saved;
    static long frames;
    frames++;
    if (now() - saved >= 1.0) {
        save(r);
        saved = now();
        fprintf(stderr, "live: %ld frames presented\n", frames);
    }
    return presenter_render_present(r);
}

// ---- the parts of the app that only exist on the Switch
// (our addition to SDL; the PC's software renderer keeps the range the texture was made with)
void slink_set_texture_colorspace(SDL_Texture *texture, SDL_Colorspace colorspace) {
    (void)texture;
    fprintf(stderr, "live: video is %s range\n", SDL_COLORSPACERANGE(colorspace) == SDL_COLOR_RANGE_FULL ? "full" : "limited");
}
void lifecycle_set_render_hooks(LifecycleRenderHook freeze, LifecycleRenderHook thaw) { (void)freeze; (void)thaw; }
void lifecycle_set_keep_awake(bool on) { fprintf(stderr, "live: keep awake %d\n", on); }
bool system_ui_message_box(SDL_MessageBoxFlags flags, const char *title, const char *message, SDL_Window *window) {
    (void)flags; (void)window;
    fprintf(stderr, "live: message box: %s: %s\n", title ? title : "", message ? message : "");
    return true;
}
bool system_ui_open_url(const char *url) { fprintf(stderr, "live: open %s\n", url); return true; }
