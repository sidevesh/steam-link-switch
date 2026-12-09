// HOME / sleep handling that matches the Android app.
//
// Android never freezes the process when Steam Link goes to the background. The app is told, it asks
// the PC to pause the stream, stops drawing and playing, and waits; its network threads stay alive so
// the session can be resumed. We do the same: Horizon is asked not to suspend us, and the thread
// that pumps SDL events stays inside slink_lifecycle_pump() until we are visible again.
#pragma once
#include <stdbool.h>

// libmain's Java_com_valvesoftware_steamlink_SteamLink_{freeze,thaw}Rendering (either may be NULL).
typedef void (*LifecycleRenderHook)(void *jni_env, void *activity);
void lifecycle_set_render_hooks(LifecycleRenderHook freeze, LifecycleRenderHook thaw);

// Whether the app wants the screen kept on. Dropped while in the background, restored afterwards.
void lifecycle_set_keep_awake(bool on);

// Called by the patched SDL Switch video driver (tools/sdl-patches).
void slink_lifecycle_start(void);
void slink_lifecycle_stop(void);
bool slink_lifecycle_pump(void); // false: the app was asked to close while in the background
