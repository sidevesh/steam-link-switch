#include "lifecycle.h"

#include <SDL3/SDL.h>
#include <switch.h>

#include "input/pads.h"
#include "shim/shim.h"

extern void SWITCHAUDIO_SetPaused(bool paused); // added to SDL by tools/sdl-patches

static LifecycleRenderHook g_freeze, g_thaw;
static bool g_keep_awake, g_in_background;

void lifecycle_set_render_hooks(LifecycleRenderHook freeze, LifecycleRenderHook thaw) {
    g_freeze = freeze;
    g_thaw = thaw;
}

static void media_playback(bool on) {
    Result rc = appletSetMediaPlaybackState(on);
    shim_log("[power] media playback state %s -> 0x%x\n", on ? "on" : "off", rc);
}

void lifecycle_set_keep_awake(bool on) {
    g_keep_awake = on;
    media_playback(on && !g_in_background);
}

void slink_lifecycle_start(void) {
    // Only an application (title takeover) may change this; elsewhere it fails and we are suspended.
    Result rc = appletSetFocusHandlingMode(AppletFocusHandlingMode_NoSuspend);
    shim_log("[lifecycle] focus handling: no suspend -> 0x%x\n", rc);
    appletLockExit(); // "Close software" becomes a quit event, so the PC is told we are leaving (15 s limit)
}

void slink_lifecycle_stop(void) {
    appletUnlockExit();
    appletSetFocusHandlingMode(AppletFocusHandlingMode_SuspendHomeSleep);
}

// Order follows SDL's Android_OnPause / Android_OnResume and SteamLink.onPause / onResume.
bool slink_lifecycle_pump(void) {
    // OutOfFocus (a system applet such as the keyboard on top of us) is not a pause.
    if (g_in_background) return true;
    if (appletGetFocusState() != AppletFocusState_Background) {
        pads_pump();
        return true;
    }
    g_in_background = true;
    shim_log("[lifecycle] entering background\n");
    pads_stop_rumble();

    if (g_freeze) g_freeze(NULL, NULL);
    SDL_OnApplicationWillEnterBackground(); // libmain's event watch asks the PC to pause here
    SDL_OnApplicationDidEnterBackground();
    SWITCHAUDIO_SetPaused(true);
    if (g_keep_awake) media_playback(false);

    bool running = true;
    while (running && appletGetFocusState() == AppletFocusState_Background) {
        svcSleepThread(100000000ull);
        running = appletMainLoop();
    }
    g_in_background = false;

    if (!running) {
        shim_log("[lifecycle] close requested while in background\n");
        SWITCHAUDIO_SetPaused(false); // as Android_OnDestroy: never leave audio blocked while quitting
        SDL_OnApplicationWillTerminate();
        return false;
    }

    shim_log("[lifecycle] back in foreground\n");
    SDL_OnApplicationWillEnterForeground();
    if (g_thaw) g_thaw(NULL, NULL);
    SWITCHAUDIO_SetPaused(false);
    if (g_keep_awake) media_playback(true);
    SDL_OnApplicationDidEnterForeground(); // libmain resumes the stream and asks for fresh video here
    return true;
}
