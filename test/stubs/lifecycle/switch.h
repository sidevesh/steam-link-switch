// Minimal stand-in for libnx, enough to compile source/app/lifecycle.c on the host.
#pragma once
#include <stdbool.h>
#include <stdint.h>
typedef uint32_t Result;
typedef enum { AppletFocusState_InFocus = 1, AppletFocusState_OutOfFocus = 2, AppletFocusState_Background = 3 } AppletFocusState;
typedef enum { AppletFocusHandlingMode_SuspendHomeSleep, AppletFocusHandlingMode_NoSuspend } AppletFocusHandlingMode;
AppletFocusState appletGetFocusState(void);
bool appletMainLoop(void);
Result appletSetFocusHandlingMode(AppletFocusHandlingMode mode);
Result appletSetMediaPlaybackState(bool on);
void appletLockExit(void);
void appletUnlockExit(void);
void svcSleepThread(int64_t ns);
