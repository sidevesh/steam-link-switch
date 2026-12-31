#include "menus.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <switch.h>
#include <unistd.h>

#include "handoff.h"
#include "lifecycle.h"
#include "media/window.h"
#include "qt/qt_boot.h"
#include "shim/shim.h"
#include "ui/overlay.h"
#include "ui/system_ui.h"
#include "stream.h"

#define DATA_DIR "/switch/steamlink/data"
#define MENU_MAX_W 1920
#define MENU_MAX_H 1080

static volatile bool g_menus_closed;

void qt_boot_thread_start(void) { guest_thread_init(); }

static void start_streaming(int argc, const char *const *argv, int flags) { // on a Qt thread; blocks
    handoff_request(argc, argv, flags);
}
static void shell_complete(void) { g_menus_closed = true; }

// The menus use the Switch's own system fonts, written out once for Qt to read.
static void export_fonts(void) {
    static const struct { PlSharedFontType type; const char *file; } k_fonts[] = {
        { PlSharedFontType_Standard, DATA_DIR "/fonts/NintendoStandard.ttf" },
        { PlSharedFontType_NintendoExt, DATA_DIR "/fonts/NintendoExt.ttf" },
        { PlSharedFontType_ChineseSimplified, DATA_DIR "/fonts/ChineseSimplified.ttf" },
        { PlSharedFontType_ChineseTraditional, DATA_DIR "/fonts/ChineseTraditional.ttf" },
        { PlSharedFontType_KO, DATA_DIR "/fonts/Korean.ttf" },
    };
    mkdir(DATA_DIR "/fonts", 0777);
    Result rc = plInitialize(PlServiceType_User);
    if (R_FAILED(rc)) { shim_log("[menus] system fonts unavailable (0x%x)\n", rc); return; }
    for (size_t i = 0; i < sizeof k_fonts / sizeof k_fonts[0]; i++) {
        PlFontData font;
        struct stat st;
        if (R_FAILED(plGetSharedFontByType(&font, k_fonts[i].type))) continue;
        if (!stat(k_fonts[i].file, &st) && st.st_size == (off_t)font.size) continue;
        FILE *f = fopen(k_fonts[i].file, "wb");
        if (!f) continue;
        fwrite(font.address, 1, font.size, f);
        fclose(f);
    }
    plExit();
}

typedef struct { SDL_Window *window; SDL_Renderer *renderer; SDL_Texture *texture; int w, h; } Screen; // w, h of the texture

// The menus are drawn at the display's own size, with everything 1.5 times larger on the 1080p one.
static void display_size(int *w, int *h) {
    const bool docked = appletGetOperationMode() == AppletOperationMode_Console;
    *w = docked ? MENU_MAX_W : 1280;
    *h = docked ? MENU_MAX_H : 720;
}

static void screen_close(Screen *s);

static bool screen_open(Screen *s) {
    *s = (Screen){ 0 };
    int w, h;
    display_size(&w, &h);
    // Not SDL's gamepad layer: the menus start it themselves, as on Android, and only then does SDL tell
    // them about the controllers that are already there.
    // The window is made for OpenGL from the start: on the Switch, SDL only loads EGL for such a window, and a
    // plain one fails with "EGL not initialized".
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO | SDL_INIT_JOYSTICK) ||
        !(s->window = SDL_CreateWindow("Steam Link", w, h, SDL_WINDOW_FULLSCREEN | SDL_WINDOW_OPENGL)) ||
        !(s->renderer = SDL_CreateRenderer(s->window, NULL))) {
        shim_log("[menus] no window: %s\n", SDL_GetError());
        screen_close(s);
        return false;
    }
    return true;
}

// A texture matching the size Qt paints at.
static bool screen_texture(Screen *s, int w, int h) {
    if (s->texture && s->w == w && s->h == h) return true;
    if (s->texture) SDL_DestroyTexture(s->texture);
    s->texture = SDL_CreateTexture(s->renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, w, h);
    if (s->texture) SDL_SetTextureBlendMode(s->texture, SDL_BLENDMODE_NONE);
    s->w = w;
    s->h = h;
    return s->texture != NULL;
}

static void screen_close(Screen *s) {
    if (s->texture) SDL_DestroyTexture(s->texture);
    if (s->renderer) SDL_DestroyRenderer(s->renderer);
    if (s->window) SDL_DestroyWindow(s->window);
    *s = (Screen){ 0 };
}

// The Switch keyboard, for Qt's text fields: a number pad where the box takes only numbers, as on Android.
// It covers the screen until the player submits or cancels.
static void ask_for_text(unsigned hints) {
    SwkbdConfig kbd;
    char old[512], text[512] = "";
    qt_boot_get_text(old, sizeof old);
    const bool numbers = hints & (QT_BOOT_DIGITS_ONLY | QT_BOOT_NUMBERS_ONLY);
    // The pad cannot type what some boxes start with ("-1" for automatic), so those open empty.
    if (numbers && old[strspn(old, hints & QT_BOOT_NUMBERS_ONLY ? "0123456789.-" : "0123456789")]) old[0] = 0;
    if (R_FAILED(swkbdCreate(&kbd, 0))) return;
    swkbdConfigMakePresetDefault(&kbd);
    if (numbers) swkbdConfigSetType(&kbd, SwkbdType_NumPad);
    if (hints & QT_BOOT_NUMBERS_ONLY) {
        swkbdConfigSetLeftOptionalSymbolKey(&kbd, ".");
        swkbdConfigSetRightOptionalSymbolKey(&kbd, "-");
    }
    swkbdConfigSetInitialText(&kbd, old);
    swkbdConfigSetInitialCursorPos(&kbd, 1); // at the end
    // nothing in and nothing out leaves the box as it was
    if (R_SUCCEEDED(swkbdShow(&kbd, text, sizeof text)) && (text[0] || old[0])) qt_boot_set_text(text);
    swkbdClose(&kbd);
}

bool menus_run(ElfLoader *loader) {
    mkdir(DATA_DIR, 0777);
    mkdir(DATA_DIR "/tmp", 0777);
    if (chdir(DATA_DIR)) shim_log("[menus] cannot enter %s\n", DATA_DIR); // the app writes settings to the current folder
    setenv("HOME", DATA_DIR, 1);
    setenv("TMPDIR", DATA_DIR "/tmp", 1);
    export_fonts();

    stream_install_java_ops(start_streaming, shell_complete);

    Screen screen;
    if (!screen_open(&screen)) return false;

    static uint8_t pixels[MENU_MAX_W * MENU_MAX_H * 4];
    int width, height;
    display_size(&width, &height);
    const QtBootConfig cfg = { loader, "/switch/steamlink/lib", DATA_DIR, DATA_DIR "/fonts", width, height, width / 1280.0 };
    if (!qt_boot_start(&cfg)) { screen_close(&screen); return false; }

    uint64_t serial = 0;
    void *shown = NULL; // the surface `serial` counts pictures of
    bool quit = false, have_picture = false;
    SDL_FingerID touching = 0;
    while (!quit && !g_menus_closed) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_QUIT) quit = true;
            // one finger drives the menus, as a mouse pointer
            const bool down = e.type == SDL_EVENT_FINGER_DOWN, up = e.type == SDL_EVENT_FINGER_UP || e.type == SDL_EVENT_FINGER_CANCELED;
            if (!down && !up && e.type != SDL_EVENT_FINGER_MOTION) continue;
            if (down && !touching) touching = e.tfinger.fingerID;
            if (e.tfinger.fingerID != touching) continue;
            qt_boot_mouse(down ? 0 : up ? 2 : 1, (int)(e.tfinger.x * width), (int)(e.tfinger.y * height));
            if (up) touching = 0;
        }
        int w, h;
        display_size(&w, &h);
        if (w != width) { // docked or undocked
            width = w;
            height = h;
            qt_boot_resize(width, height, width / 1280.0);
        }
        qt_boot_pump();
        unsigned hints;
        if (qt_boot_take_keyboard_request(&hints)) ask_for_text(hints);
        const char *url = qt_boot_take_url();
        if (url && !system_ui_open_url(url)) shim_log("[menus] %s\n", SDL_GetError());

        StreamRequest req;
        if (handoff_take(&req)) { // the menus asked to stream and are waiting
            screen_close(&screen);
            const int result = stream_run(loader, &req);
            handoff_release(&req);
            SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST); // leftovers of the stream; closing is asked for again
            if (!screen_open(&screen)) quit = true;
            serial = 0; // redraw the last menu picture
            handoff_finish(result);
            continue;
        }

        void *surface = qt_boot_surface(&w, &h);
        if (surface != shown) { shown = surface; serial = 0; } // each surface counts its own pictures
        if (surface && screen.renderer && w <= MENU_MAX_W && h <= MENU_MAX_H && window_read(surface, pixels, &serial) &&
            screen_texture(&screen, w, h)) {
            SDL_UpdateTexture(screen.texture, NULL, pixels, w * 4);
            if (!have_picture) { have_picture = true; remove(DATA_DIR "/starting"); shim_log("[menus] first picture\n"); }
        }
        if (have_picture && screen.texture) {
            SDL_RenderTexture(screen.renderer, screen.texture, NULL, NULL);
            overlay_draw(screen.renderer);
            SDL_RenderPresent(screen.renderer);
        }
        SDL_Delay(8);
    }
    screen_close(&screen);
    slink_lifecycle_stop(); // let the application close
    return true;
}
