#include "stream.h"

#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "input/pads.h"
#include "lifecycle.h"
#include "menu_watch.h"
#include "media/presenter.h"
#include "shim/shim.h"
#include "shim/shim_jni.h"

static int g_result = -1;

static void streaming_complete(int result) {
    shim_log("[stream] the client reports result %d\n", result);
    g_result = result;
}

void stream_install_java_ops(void (*start_streaming)(int, const char *const *, int), void (*shell_complete)(void)) {
    static JniHostOps ops;
    presenter_fill_ops(&ops);
    ops.streaming_complete = streaming_complete;
    ops.start_streaming = start_streaming;
    ops.shell_complete = shell_complete;
    jni_set_host_ops(&ops);
}

int stream_run(ElfLoader *ld, const StreamRequest *req) {
    ElfLib *client = elf_load(ld, "libmain.so");
    int (*sdl_main)(int, char **) = client ? elf_lookup(ld, client, "SDL_main") : NULL;
    if (!sdl_main) { shim_log("[stream] libmain.so cannot be loaded\n"); return -1; }

    // Where the app keeps its files. No "sdmc:" prefix: Valve's code expects Unix-style paths.
    mkdir("/switch/steamlink/data", 0777);
    mkdir("/switch/steamlink/data/tmp", 0777);
    setenv("HOME", "/switch/steamlink/data", 1);
    setenv("TMPDIR", "/switch/steamlink/data/tmp", 1);

    // The two calls SteamLink.onPause / onResume make into libmain.
    lifecycle_set_render_hooks((LifecycleRenderHook)elf_lookup(ld, client, "Java_com_valvesoftware_steamlink_SteamLink_freezeRendering"),
                               (LifecycleRenderHook)elf_lookup(ld, client, "Java_com_valvesoftware_steamlink_SteamLink_thawRendering"));
    jni_set_shell_mode(0);
    shim_log("[stream] running constructors that have not run yet\n");
    elf_run_init(ld);

    shim_log("[stream] SDL_main with %d argument(s)\n", req->argc);
    for (int i = 1; i < req->argc; i++) // option names only: the values include the account id and a session key
        if (!strncmp(req->argv[i], "--", 2)) shim_log("[stream]   %s\n", req->argv[i]);
    g_result = -1;
    SDL_SetMainReady();
    menu_watch_set_streaming(true);
    const int rc = sdl_main(req->argc, (char **)req->argv);
    menu_watch_set_streaming(false);
    shim_log("[stream] SDL_main returned %d\n", rc);
    // SDL stays up, as on Android: the menus' controller and sound handles live in it. Only a window the
    // client failed to close goes, because the Switch allows one at a time.
    int nwindows = 0;
    SDL_Window **windows = SDL_GetWindows(&nwindows);
    for (int i = 0; windows && i < nwindows; i++) SDL_DestroyWindow(windows[i]);
    SDL_free(windows);
    pads_stop_rumble();             // the PC only sends changes, so a motor left running would stay on
    lifecycle_set_keep_awake(false); // in case the client did not get that far
    lifecycle_set_render_hooks(NULL, NULL);
    jni_set_shell_mode(1);
    return g_result >= 0 ? g_result : rc;
}
