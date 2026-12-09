// Minimal stand-in so SDL's SDL_switchtouch.c compiles on the host.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#define SDL_VIDEO_DRIVER_SWITCH 1
typedef uint64_t Uint64, SDL_TouchID, SDL_FingerID;
typedef uint32_t Uint32;
typedef struct SDL_Window SDL_Window;
typedef enum { SDL_EVENT_FINGER_DOWN = 0x700, SDL_EVENT_FINGER_UP, SDL_EVENT_FINGER_MOTION } SDL_EventType;
#define SDL_TOUCH_DEVICE_DIRECT 0
#define SDL_HINT_TOUCH_MOUSE_EVENTS "SDL_TOUCH_MOUSE_EVENTS"
#define SDL_HINT_DEFAULT 0
#define SDL_memcpy memcpy
#define SDL_memset memset
SDL_Window *SDL_GetKeyboardFocus(void);
int SDL_AddTouch(SDL_TouchID id, int type, const char *name);
void SDL_DelTouch(SDL_TouchID id);
bool SDL_SetHintWithPriority(const char *name, const char *value, int priority);
