// What we draw ourselves: the settings panel and button hint over Steam Link, and full-screen messages
// for when it cannot be shown.
#pragma once
#include <SDL3/SDL.h>
#include <switch.h>

#include "input/pad_logic.h"
#include "settings.h"

void overlay_hint(PadKind kind);             // show the button hint for a few seconds (if hints are on)
bool overlay_settings_open(void);
void overlay_open_settings(unsigned held);   // MENU_* keys
void overlay_settings_input(unsigned keys);  // MENU_* keys, every pump while open
void overlay_draw(SDL_Renderer *renderer);   // just before SDL_RenderPresent
// Before SDL has a window: show a message until A (only with `start_label`; returns true) or B / + closes it.
bool overlay_screen(PadState *pad, const char *title, const char *body, const char *start_label);
