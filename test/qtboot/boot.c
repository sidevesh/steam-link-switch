// Boots Valve's menus and saves what they paint.
#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include "app/menu_watch.h"
#include "input/pads.h"
#include "live.h"
#include "loader/elfload.h"
#include "media/window.h"
#include "qt/qt_boot.h"
#include "shim/shim.h"

static uintptr_t h_reserve(size_t span) {
    void *p = mmap(NULL, span, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    return p == MAP_FAILED ? 0 : (uintptr_t)p;
}
static void *h_stage(size_t span) {
    void *p = mmap(NULL, span, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    return p == MAP_FAILED ? NULL : p;
}
static int h_commit(uintptr_t base, void *stage, size_t span, const ElfRun *runs, int n) {
    (void)span;
    for (int i = 0; i < n; i++) {
        void *dst = (void *)(base + runs[i].off);
        if (mprotect(dst, runs[i].len, PROT_READ | PROT_WRITE)) return -1;
        memcpy(dst, (uint8_t *)stage + runs[i].off, runs[i].len);
        const int prot = ((runs[i].prot & ELF_PROT_R) ? PROT_READ : 0) | ((runs[i].prot & ELF_PROT_W) ? PROT_WRITE : 0) |
                         ((runs[i].prot & ELF_PROT_X) ? PROT_EXEC : 0);
        if (mprotect(dst, runs[i].len, prot)) return -1;
        __builtin___clear_cache((char *)dst, (char *)dst + runs[i].len);
    }
    return 0;
}
static const ElfBackend backend = { h_reserve, h_stage, h_commit };

void qt_boot_thread_start(void) {}
void pad_host_script(double seconds);

// With MAPS in the environment, print each library's base so crash addresses can be resolved.
static void loader_log(const char *fmt, ...) {
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    shim_log("%s", line);
}

int main(int argc, char **argv) {
    if (argc < 3) return 2;
    static ElfLoader ld;
    ld = (ElfLoader){ .be = &backend, .libdir = argv[1], .is_system_lib = shim_is_system_lib, .shim_lookup = shim_lookup,
                      .make_unresolved_stub = shim_make_unresolved, .log = loader_log };
    g_shim_loader = &ld;
    mkdir("/tmp/data", 0700);
    mkdir("/tmp/data/tmp", 0700);
    setenv("HOME", "/tmp/data", 1);
    setenv("OPENSSL_armcap", "1", 1); // as main.c: no CPU probing
    if (chdir("/tmp/data")) return 2; // the app saves its settings in the current folder

    live_start(&ld);
    const char *data = getenv("DATA_DIR") ? getenv("DATA_DIR") : "/tmp/data";
    mkdir(data, 0700);
    if (chdir(data)) return 2;
    setenv("HOME", data, 1);
    // fonts somewhere other than Android's /system/fonts, as on the Switch
    const bool docked = getenv("DOCKED") != NULL; // 1920x1080, as menus.c does when docked
    const QtBootConfig cfg = { &ld, argv[1], data, "/fonts", docked ? 1920 : 1280, docked ? 1080 : 720, docked ? 1.5 : 1.0 };
    // Optional "seconds:width:height:density;..." to dock and undock while running.
    const char *resize = getenv("RESIZE");
    SDL_SetMainReady();
    if (!SDL_InitSubSystem(SDL_INIT_JOYSTICK)) { fprintf(stderr, "no SDL: %s\n", SDL_GetError()); return 1; }
    if (!qt_boot_start(&cfg)) { fprintf(stderr, "boot failed\n"); return 1; }

    for (ElfLib *l = ld.libs; l; l = l->next)
        for (int i = 0; i < l->n_unresolved_names; i++) fprintf(stderr, "unresolved in %s: %s\n", l->name, l->unresolved[i]);
    const int seconds = argc > 3 ? atoi(argv[3]) : 20;
    static uint8_t frame[1920 * 1080 * 4];
    uint64_t serial = 0;
    int frames = 0;
    // Optional taps, "x,y;x,y;...": one every 5 seconds from the 8th second.
    const char *taps = getenv("TAPS");
    for (int i = 0; i < seconds * 20 && !live_quit(); i++) {
        live_pump();
        live_run_stream();
        int at, rw, rh, rused = 0;
        double density;
        if (resize && sscanf(resize, "%d:%d:%d:%lf%n", &at, &rw, &rh, &density, &rused) == 4 && i >= at * 20) {
            fprintf(stderr, "resize to %dx%d\n", rw, rh);
            qt_boot_resize(rw, rh, density);
            resize += rused;
            if (*resize == ';') resize++;
        }
        qt_boot_pump();
        // What menus.c's event loop does: pumping SDL also runs the controller code.
        pad_host_script(i / 20.0);
        pads_pump();
        SDL_PumpEvents();
        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
        // STREAM="from:to" (seconds): the menus are treated as they are while a stream runs.
        int from, to;
        if (getenv("STREAM") && sscanf(getenv("STREAM"), "%d:%d", &from, &to) == 2)
            menu_watch_set_streaming(i >= from * 20 && i < to * 20);
        // What menus.c does with the Switch keyboard; TYPE is what the player enters.
        unsigned hints;
        if (qt_boot_take_keyboard_request(&hints)) {
            char text[256];
            qt_boot_get_text(text, sizeof text);
            fprintf(stderr, "keyboard: the field holds \"%s\", %s\n", text,
                    hints & (QT_BOOT_DIGITS_ONLY | QT_BOOT_NUMBERS_ONLY) ? "number pad" : "full keyboard");
            if (getenv("TYPE")) qt_boot_set_text(getenv("TYPE"));
        }
        const char *url = qt_boot_take_url();
        if (url) fprintf(stderr, "browser: %s\n", url);
        if (taps && *taps && i >= 160 && (i - 160) % 100 == 0) {
            int x, y, used = 0;
            if (sscanf(taps, "%d,%d%n", &x, &y, &used) == 2) {
                fprintf(stderr, "tap %d,%d\n", x, y);
                qt_boot_mouse(0, x, y);
                usleep(100000);
                qt_boot_mouse(2, x, y);
                taps += used;
                if (*taps == ';') taps++;
            } else {
                taps = NULL;
            }
        }
        int w = 0, h = 0;
        void *surface = qt_boot_surface(&w, &h);
        static void *shown;
        if (surface != shown) { shown = surface; serial = 0; }
        if (surface && w <= 1920 && h <= 1080 && window_read(surface, frame, &serial)) {
            frames++;
            FILE *f = fopen(argv[2], "wb");
            fprintf(f, "P6\n%d %d\n255\n", w, h);
            for (int p = 0; p < w * h; p++) fwrite(frame + p * 4, 1, 3, f);
            fclose(f);
        }
        usleep(50000);
    }
    fprintf(stderr, "frames painted: %d\n", frames);
    fflush(NULL);
    _exit(frames ? 0 : 1);
}
