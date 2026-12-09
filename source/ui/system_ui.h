// SDL features devkitPro's port lacks, shown with the Switch's own system screens.
#pragma once
#include <SDL3/SDL.h>

bool system_ui_message_box(SDL_MessageBoxFlags flags, const char *title, const char *message, SDL_Window *window);
bool system_ui_open_url(const char *url);
