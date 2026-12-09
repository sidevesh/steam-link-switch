// Paints the settings panel, the button hint and our full screens into plain pixel buffers (ARGB8888), so the PC can
// produce the same pictures as the Switch.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "input/pad_logic.h"

#define PANEL_W 760
#define PANEL_H 468
#define HINT_W 760
#define HINT_H 100
#define SCREEN_W 1280
#define SCREEN_H 720

bool draw_init(const void *font, size_t size); // the font data must stay in memory
void draw_panel(uint32_t *pixels, int selected_row);                    // PANEL_W x PANEL_H
void draw_hint(uint32_t *pixels, PadKind kind, bool steam_combo);       // HINT_W x HINT_H
// A message in the style of Steam Link's own screens. Body lines are split by '\n'. With no
// `start_label` the only button is Close.
void draw_screen(uint32_t *pixels, const char *title, const char *body, const char *start_label); // SCREEN_W x SCREEN_H
