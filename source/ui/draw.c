#include "draw.h"

#include <ft2build.h>
#include FT_FREETYPE_H
#include <stdio.h>
#include <string.h>

#include "settings.h"

#define BACKGROUND 0xfb171d25u // Steam's dark blue-grey
#define HIGHLIGHT 0xff1a9fffu  // and its blue
#define WHITE 0xffffffffu
#define GREY 0xff8f98a0u

static FT_Library g_library;
static FT_Face g_face;
static uint32_t *g_px;
static int g_w, g_h;

bool draw_init(const void *font, size_t size) {
    if (g_face) return true;
    return !FT_Init_FreeType(&g_library) && !FT_New_Memory_Face(g_library, font, (FT_Long)size, 0, &g_face);
}

static void fill(int x, int y, int w, int h, int radius, uint32_t colour) {
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++) {
            const int dx = i < radius ? radius - i : i >= w - radius ? i - (w - radius - 1) : 0;
            const int dy = j < radius ? radius - j : j >= h - radius ? j - (h - radius - 1) : 0;
            if (dx * dx + dy * dy <= radius * radius) g_px[(y + j) * g_w + x + i] = colour;
        }
}

static void blend(int x, int y, uint32_t colour, unsigned a) {
    if (x < 0 || y < 0 || x >= g_w || y >= g_h || !a) return;
    uint32_t *p = &g_px[y * g_w + x], out = *p & 0xff000000u;
    for (int s = 0; s <= 16; s += 8)
        out |= ((((colour >> s) & 0xff) * a + ((*p >> s) & 0xff) * (255 - a)) / 255) << s;
    *p = out;
}

// ASCII text only. Returns the width; draws nothing if `colour` is 0.
static int text(int x, int baseline, int size, uint32_t colour, const char *s) {
    const int start = x;
    if (!g_face || FT_Set_Pixel_Sizes(g_face, 0, size)) return 0;
    for (; *s; s++) {
        if (FT_Load_Char(g_face, (unsigned char)*s, colour ? FT_LOAD_RENDER : FT_LOAD_DEFAULT)) continue;
        const FT_GlyphSlot g = g_face->glyph;
        for (unsigned j = 0; colour && j < g->bitmap.rows; j++)
            for (unsigned i = 0; i < g->bitmap.width; i++)
                blend(x + g->bitmap_left + i, baseline - g->bitmap_top + j, colour, g->bitmap.buffer[j * g->bitmap.pitch + i]);
        x += g->advance.x >> 6;
    }
    return x - start;
}

static void canvas(uint32_t *pixels, int w, int h) {
    g_px = pixels;
    g_w = w;
    g_h = h;
    for (int i = 0; i < w * h; i++) pixels[i] = 0;
    fill(0, 0, w, h, 16, BACKGROUND);
}

void draw_panel(uint32_t *pixels, int selected) {
    canvas(pixels, PANEL_W, PANEL_H);
    text(40, 62, 32, WHITE, "Settings");
    for (int i = 0; i < SETTINGS_ROWS; i++) {
        const int y = 96 + i * 62;
        if (i == selected) fill(20, y, PANEL_W - 40, 56, 8, HIGHLIGHT);
        text(40, y + 37, 26, WHITE, settings_name(i));
        const char *value = settings_value(i);
        text(PANEL_W - 40 - text(0, 0, 24, 0, value), y + 37, 24, i == selected ? WHITE : GREY, value);
    }
    text(40, PANEL_H - 28, 20, GREY, "Up / Down  Choose        A  Change        B  Close and save");
}

// Only what the controller in hand can do: a sideways Joy-Con has just its own Minus or Plus.
void draw_hint(uint32_t *pixels, PadKind kind, bool steam_combo) {
    canvas(pixels, HINT_W, HINT_H);
    const char *steam = "Minus + Plus", *settings = "L + R + Minus + Plus";
    if (pad_is_single(kind)) {
        steam = kind == PAD_JOY_LEFT ? "Minus + stick click" : "Plus + stick click";
        settings = kind == PAD_JOY_LEFT ? "SL + SR + Minus + stick click" : "SL + SR + Plus + stick click";
    }
    int y = steam_combo ? 42 : 60;
    if (steam_combo) {
        text(32, y, 24, WHITE, "Steam button");
        text(240, y, 24, HIGHLIGHT, steam);
        y += 38;
    }
    text(32, y, 24, WHITE, "Settings");
    text(240, y, 24, HIGHLIGHT, settings);
}

static void centred(int cx, int baseline, int size, const char *s) { text(cx - text(0, 0, size, 0, s) / 2, baseline, size, WHITE, s); }

static void button(int x, uint32_t colour, const char *label) {
    fill(x, 520, 340, 96, 0, colour);
    centred(x + 170, 579, 30, label);
}

void draw_screen(uint32_t *pixels, const char *title, const char *body, const char *start_label) {
    g_px = pixels;
    g_w = SCREEN_W;
    g_h = SCREEN_H;
    for (int y = 0; y < SCREEN_H; y++) // the blue of Steam Link's menus, darkest at the top left
        for (int x = 0; x < SCREEN_W; x++) {
            const int t = (y * 3 + x) * 255 / (SCREEN_H * 3 + SCREEN_W);
            const uint32_t r = 3 + t * 17 / 255, g = 28 + t * 90 / 255, b = 58 + t * 134 / 255;
            pixels[y * SCREEN_W + x] = 0xff000000u | r << 16 | g << 8 | b;
        }
    centred(SCREEN_W / 2, 200, 56, title);
    int y = 300;
    for (const char *line = body; line; y += 46) {
        const char *end = strchr(line, '\n');
        char one[128];
        snprintf(one, sizeof one, "%.*s", (int)(end ? end - line : (long)strlen(line)), line);
        centred(SCREEN_W / 2, y, 30, one);
        line = end ? end + 1 : NULL;
    }
    if (start_label) {
        char label[64];
        snprintf(label, sizeof label, "A   %s", start_label);
        button(270, HIGHLIGHT, label);
        button(670, 0xff10639eu, "B   Close");
    } else {
        button(470, HIGHLIGHT, "B   Close");
    }
}
