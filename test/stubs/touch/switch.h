#pragma once
#include <stdint.h>
typedef int32_t s32;
typedef struct { uint32_t finger_id, x, y; } HidTouchState;
typedef struct { s32 count; HidTouchState touches[16]; } HidTouchScreenState;
void hidInitializeTouchScreen(void);
size_t hidGetTouchScreenStates(HidTouchScreenState *states, size_t count);
