#include "overlay.h"

#include <string.h>

#include "draw.h"
#include "shim/shim.h"

#define HINT_MS 3000

static SettingsMenu g_menu;
static bool g_hint_wanted;
static PadKind g_hint_kind;
static Uint64 g_hint_until;

void overlay_hint(PadKind kind) {
    g_hint_wanted = g_settings.hints;
    g_hint_kind = kind;
    g_hint_until = 0; // the time starts when it is first drawn
}
bool overlay_settings_open(void) { return g_menu.open; }
bool slink_touch_blocked(void) { return g_menu.open; } // asked by SDL's touch driver (tools/sdl-patches)
void overlay_open_settings(unsigned held) { settings_menu_open(&g_menu, held); g_hint_wanted = false; }
void overlay_settings_input(unsigned keys) { settings_menu_input(&g_menu, keys); }

// The Switch's own system font, left mapped for as long as we run.
static bool load_font(void) {
    static int state;
    if (!state) {
        PlFontData font;
        const bool ok = R_SUCCEEDED(plInitialize(PlServiceType_User)) &&
                        R_SUCCEEDED(plGetSharedFontByType(&font, PlSharedFontType_Standard)) && draw_init(font.address, font.size);
        if (!ok) shim_log("[overlay] no system font\n");
        state = ok ? 1 : -1;
    }
    return state > 0;
}

// Draw `pixels` centred, `bottom` units above the lower edge (or centred if 0), on a 720-line layout.
// The texture lives in the renderer's properties, so it goes when the renderer does.
static void put(SDL_Renderer *r, const char *key, const uint32_t *pixels, int w, int h, int bottom) {
    const SDL_PropertiesID props = SDL_GetRendererProperties(r);
    SDL_Texture *t = SDL_GetPointerProperty(props, key, NULL);
    if (!t) {
        t = SDL_CreateTexture(r, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, w, h);
        if (!t) return;
        SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
        SDL_SetPointerProperty(props, key, t);
    }
    SDL_UpdateTexture(t, NULL, pixels, w * 4);

    int ow = 0, oh = 0, lw = 0, lh = 0;
    SDL_RendererLogicalPresentation mode;
    SDL_Rect viewport;
    float sx, sy;
    SDL_GetRenderLogicalPresentation(r, &lw, &lh, &mode); // draw in screen pixels, then put things back
    SDL_SetRenderLogicalPresentation(r, 0, 0, SDL_LOGICAL_PRESENTATION_DISABLED);
    const bool clipped = SDL_RenderViewportSet(r);
    SDL_GetRenderViewport(r, &viewport);
    SDL_GetRenderScale(r, &sx, &sy);
    SDL_SetRenderViewport(r, NULL);
    SDL_SetRenderScale(r, 1, 1);

    SDL_GetRenderOutputSize(r, &ow, &oh);
    const float k = oh / 720.0f;
    const SDL_FRect dst = { (ow - w * k) / 2, bottom ? oh - (h + bottom) * k : (oh - h * k) / 2, w * k, h * k };
    SDL_RenderTexture(r, t, NULL, &dst);

    SDL_SetRenderScale(r, sx, sy);
    SDL_SetRenderViewport(r, clipped ? &viewport : NULL);
    SDL_SetRenderLogicalPresentation(r, lw, lh, mode);
}

void overlay_draw(SDL_Renderer *r) {
    static uint32_t panel[PANEL_W * PANEL_H], hint[HINT_W * HINT_H];
    if (g_menu.open) {
        if (!load_font()) return;
        draw_panel(panel, g_menu.row);
        put(r, "slink.panel", panel, PANEL_W, PANEL_H, 0);
    } else if (g_hint_wanted && load_font()) {
        if (!g_hint_until) {
            g_hint_until = SDL_GetTicks() + HINT_MS;
            draw_hint(hint, g_hint_kind, g_settings.steam_combo);
        }
        if (SDL_GetTicks() >= g_hint_until) g_hint_wanted = false;
        else put(r, "slink.hint", hint, HINT_W, HINT_H, 40);
    }
}

bool overlay_screen(PadState *pad, const char *title, const char *body, const char *start_label) {
    static uint32_t screen[SCREEN_W * SCREEN_H];
    Framebuffer fb;
    shim_log("[screen] %s\n", title);
    if (!load_font() || R_FAILED(framebufferCreate(&fb, nwindowGetDefault(), SCREEN_W, SCREEN_H, PIXEL_FORMAT_BGRA_8888, 2)))
        return start_label != NULL; // cannot ask, so carry on
    framebufferMakeLinear(&fb);
    draw_screen(screen, title, body, start_label);
    bool start = false;
    while (appletMainLoop()) {
        padUpdate(pad);
        const u64 down = padGetButtonsDown(pad);
        if (down & (HidNpadButton_B | HidNpadButton_Plus)) break;
        if (start_label && (down & HidNpadButton_A)) { start = true; break; }
        u32 stride;
        u8 *out = framebufferBegin(&fb, &stride);
        for (int y = 0; y < SCREEN_H; y++) memcpy(out + y * stride, screen + y * SCREEN_W, SCREEN_W * 4);
        framebufferEnd(&fb);
    }
    framebufferClose(&fb);
    return start;
}
