// source/app/lifecycle.c driven through scripted focus changes; checks what is called and in what order.
#include <stdio.h>
#include <string.h>
#include <SDL3/SDL.h>
#include <switch.h>
#include "app/lifecycle.h"

static char g_trace[1024];
static void note(const char *s) { strcat(g_trace, s); strcat(g_trace, " "); }

static AppletFocusState g_focus = AppletFocusState_InFocus;
static int g_loops_left;          // appletMainLoop calls until `g_next` takes effect
static AppletFocusState g_next;
static bool g_exit_request;

AppletFocusState appletGetFocusState(void) { return g_focus; }
bool appletMainLoop(void) {
    if (--g_loops_left > 0) return true;
    if (g_exit_request) return false;
    g_focus = g_next;
    return true;
}
Result appletSetFocusHandlingMode(AppletFocusHandlingMode m) { note(m == AppletFocusHandlingMode_NoSuspend ? "no-suspend" : "suspend"); return 0; }
void appletLockExit(void) { note("lock-exit"); }
void appletUnlockExit(void) { note("unlock-exit"); }
Result appletSetMediaPlaybackState(bool on) { note(on ? "media-on" : "media-off"); return 0; }
void svcSleepThread(int64_t ns) { (void)ns; }
void shim_log(const char *fmt, ...) { (void)fmt; }
void pads_pump(void) {} // controllers have their own test
static int g_rumble_stops;
void pads_stop_rumble(void) { g_rumble_stops++; }
void SWITCHAUDIO_SetPaused(bool p) { note(p ? "audio-pause" : "audio-resume"); }
void SDL_OnApplicationWillEnterBackground(void) { note("will-bg"); }
void SDL_OnApplicationDidEnterBackground(void) { note("did-bg"); }
void SDL_OnApplicationWillEnterForeground(void) { note("will-fg"); }
void SDL_OnApplicationDidEnterForeground(void) { note("did-fg"); }
void SDL_OnApplicationWillTerminate(void) { note("terminate"); }
static void freeze(void *e, void *a) { (void)e; (void)a; note("freeze"); }
static void thaw(void *e, void *a) { (void)e; (void)a; note("thaw"); }

static int g_fail;
static void expect(const char *label, bool ok, const char *want) {
    if (ok && !strcmp(g_trace, want)) printf("ok   %s\n", label);
    else { printf("FAIL %s\n  want: %s\n  got:  %s\n", label, want, g_trace); g_fail++; }
    g_trace[0] = 0;
}
static void go_background(int loops, AppletFocusState then) {
    g_focus = AppletFocusState_Background; g_loops_left = loops; g_next = then;
}

int main(void) {
    lifecycle_set_render_hooks(freeze, thaw);
    slink_lifecycle_start();
    expect("starting asks not to be suspended and guards exit", true, "no-suspend lock-exit ");

    expect("in focus: nothing happens", slink_lifecycle_pump(), "");
    g_focus = AppletFocusState_OutOfFocus;
    expect("system applet on top is not a pause", slink_lifecycle_pump(), "");

    go_background(50, AppletFocusState_InFocus);
    bool r = slink_lifecycle_pump();
    expect("HOME and back, in Android's order", r && g_loops_left <= 0,
           "freeze will-bg did-bg audio-pause will-fg thaw audio-resume did-fg ");

    lifecycle_set_keep_awake(true);
    expect("keep-awake applies at once", true, "media-on ");
    go_background(3, AppletFocusState_InFocus);
    r = slink_lifecycle_pump();
    expect("keep-awake dropped in background, restored after", r,
           "freeze will-bg did-bg audio-pause media-off will-fg thaw audio-resume media-on did-fg ");
    lifecycle_set_keep_awake(false);
    g_trace[0] = 0;

    go_background(3, AppletFocusState_OutOfFocus);
    r = slink_lifecycle_pump();
    expect("returning to an open applet also resumes", r,
           "freeze will-bg did-bg audio-pause will-fg thaw audio-resume did-fg ");

    go_background(3, AppletFocusState_Background);
    g_exit_request = true;
    r = slink_lifecycle_pump();
    expect("closed from HOME: terminate, no resume", !r,
           "freeze will-bg did-bg audio-pause audio-resume terminate ");

    expect("rumble is stopped on every pause", g_rumble_stops == 4, "");

    slink_lifecycle_stop();
    expect("stopping restores default suspension", true, "unlock-exit suspend ");
    printf("lifecycle: %s (%d failures)\n", g_fail ? "FAILED" : "ALL PASSED", g_fail);
    return g_fail != 0;
}
