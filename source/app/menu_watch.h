// The menus listen for controller events on SDL and queue what they hear for their own thread, which is
// held for as long as a stream runs: without this, presses made in a game would replay in the menus.
#pragma once
#include <SDL3/SDL.h>
#include <stdbool.h>

void menu_watch_set_streaming(bool streaming);
// In place of SDL_AddEventWatch / SDL_RemoveEventWatch. A watch added outside a stream is the menus'.
bool menu_watch_add(SDL_EventFilter filter, void *userdata);
void menu_watch_remove(SDL_EventFilter filter, void *userdata);
