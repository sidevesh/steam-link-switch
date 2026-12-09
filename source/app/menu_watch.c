#include "menu_watch.h"

static SDL_EventFilter g_menus;
static void *g_userdata;
static volatile bool g_streaming;
static uint32_t g_down; // buttons the menus have been told are held

static bool SDLCALL forward(void *userdata, SDL_Event *e) {
    const bool press = e->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN, release = e->type == SDL_EVENT_GAMEPAD_BUTTON_UP;
    const uint32_t bit = press || release ? 1u << (e->gbutton.button & 31) : 0;
    const bool input = press || release || e->type == SDL_EVENT_GAMEPAD_AXIS_MOTION ||
                       (e->type >= SDL_EVENT_JOYSTICK_AXIS_MOTION && e->type <= SDL_EVENT_JOYSTICK_BUTTON_UP);
    // During a stream they still hear controllers come and go, and the release of what they saw pressed.
    if (g_streaming && input && !(release && (g_down & bit))) return true;
    if (press) g_down |= bit;
    if (release) g_down &= ~bit;
    return g_menus(userdata, e);
}

void menu_watch_set_streaming(bool streaming) { g_streaming = streaming; }

bool menu_watch_add(SDL_EventFilter filter, void *userdata) {
    if (g_streaming) return SDL_AddEventWatch(filter, userdata);
    if (g_menus) SDL_RemoveEventWatch(forward, g_userdata); // the menus started over
    g_menus = filter;
    g_userdata = userdata;
    g_down = 0;
    return SDL_AddEventWatch(forward, userdata);
}

void menu_watch_remove(SDL_EventFilter filter, void *userdata) {
    if (filter == g_menus) {
        SDL_RemoveEventWatch(forward, userdata);
        g_menus = NULL;
    } else {
        SDL_RemoveEventWatch(filter, userdata);
    }
}
