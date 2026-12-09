// SDL3: the host links devkitPro's SDL3 Switch port and exports it to the guests in place of the
// bundled Android libSDL3.so. Only the Android-specific entry points need hand-written stand-ins.
#include <stdbool.h>
#include <stddef.h>

#include "app/lifecycle.h"
#include "app/menu_watch.h"
#include "media/presenter.h"
#include "ui/system_ui.h"
#include "shim.h"
#include "shim_jni.h"

static void *sdl_get_android_jni_env(void) { return jni_get_env(); } // fake JVM, see shim_jni.c
static int sdl_get_android_sdk_version(void) { return 30; }
// libmain refuses to start a stream unless SDL says it is at least 3.5.0, the version in the Android app.
// The Switch port is 3.4; it has everything libmain imports.
static int sdl_get_version(void) { return 3005000; }
// The guests are Android builds and are given Android-like surroundings; this is also what the PC harness says.
static const char *sdl_get_platform(void) { return "Android"; }
static const char *sdl_get_android_internal_storage_path(void) { return "/switch/steamlink/data"; }
static bool sdl_request_android_permission(const char *perm, void (*cb)(void *, const char *, bool), void *ud) {
    if (cb) cb(ud, perm, true);
    return true;
}
static bool sdl_send_android_back_button(void) { return true; }

// Newer than the 3.4.0 port we link; HDR is irrelevant on the Switch panel.
static bool sdl_set_render_hdr_headroom(void *renderer, float headroom) { (void)renderer; (void)headroom; return true; }

// Keep-awake. Steam Link calls DisableScreenSaver when a stream starts and EnableScreenSaver when it
// ends; devkitPro's SDL has no Switch hook for either. The media playback state is what Moonlight-Switch
// sets around a stream.
extern bool SDL_DisableScreenSaver(void);
extern bool SDL_EnableScreenSaver(void);
static bool sdl_disable_screen_saver(void) { lifecycle_set_keep_awake(true); return SDL_DisableScreenSaver(); }
static bool sdl_enable_screen_saver(void) { lifecycle_set_keep_awake(false); return SDL_EnableScreenSaver(); }

const ShimSym g_shim_sdl[] = {
    SHIM_AS("SDL_AddEventWatch", menu_watch_add),
    SHIM_AS("SDL_RemoveEventWatch", menu_watch_remove),
    SHIM_AS("SDL_DisableScreenSaver", sdl_disable_screen_saver),
    SHIM_AS("SDL_CreateTexture", presenter_create_texture),
    SHIM_AS("SDL_DestroyTexture", presenter_destroy_texture),
    SHIM_AS("SDL_RenderPresent", presenter_render_present),
    SHIM_AS("SDL_ShowSimpleMessageBox", system_ui_message_box),
    SHIM_AS("SDL_OpenURL", system_ui_open_url),
    SHIM_AS("SDL_EnableScreenSaver", sdl_enable_screen_saver),
    SHIM_AS("SDL_SetRenderHDRHeadroom", sdl_set_render_hdr_headroom),
    SHIM_AS("SDL_GetAndroidJNIEnv", sdl_get_android_jni_env),
    SHIM_AS("SDL_GetAndroidSDKVersion", sdl_get_android_sdk_version),
    SHIM_AS("SDL_GetVersion", sdl_get_version),
    SHIM_AS("SDL_GetPlatform", sdl_get_platform),
    SHIM_AS("SDL_GetAndroidInternalStoragePath", sdl_get_android_internal_storage_path),
    SHIM_AS("SDL_RequestAndroidPermission", sdl_request_android_permission),
    SHIM_AS("SDL_SendAndroidBackButton", sdl_send_android_back_button),
};
const size_t g_shim_sdl_count = sizeof g_shim_sdl / sizeof g_shim_sdl[0];
