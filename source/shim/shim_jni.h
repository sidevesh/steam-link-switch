// A tiny fake Java VM: just enough JNI for Valve's native libraries.
//
// libmain/libshell reach Java only through SDL.getContext() and a short list of methods on the
// SteamLink / SteamShellActivity / SteamLinkUtils / VirtualHere classes (found by parsing the app's dex,
// see tools/dexinfo.py and docs/STATUS.md). Those methods are implemented here and forward to JniHostOps.
// Anything outside that contract is logged by name so a missing piece is obvious in log.txt.
#pragma once
#include <stdint.h>

#include "../third_party/jni.h"

#ifdef __cplusplus
extern "C" {
#endif

// Callbacks the host app provides. Any member may be NULL (the call is just logged).
typedef struct JniHostOps {
    // video surface (SteamLink activity)
    void (*create_video_texture)(int texture_id);
    void (*update_video_texture)(void);
    void (*release_video_texture)(void);
    void (*set_video_display_rect)(int x, int y, int w, int h);
    void (*show_video_surface)(int visible);
    void (*show_overlay_surface)(int visible);
    // mouse cursor drawn by the Java side on Android
    void (*set_cursor)(const uint32_t *argb, int w, int h, int hot_x, int hot_y);
    void (*move_cursor)(float x, float y, float scale);
    void (*show_cursor)(int visible);
    // stream lifecycle
    void (*streaming_complete)(int result);
    void (*start_streaming)(int argc, const char *const *argv, int flags); // shell asks to start libmain
    void (*shell_running)(int running);
    void (*shell_complete)(void);
    // capability answers
    const char *(*find_best_decoder)(const char *mime); // decoder name for AMediaCodec_createCodecByName, or NULL
    int can_display_4k, can_display_hdr, low_latency_options, virtualhere_installed;
} JniHostOps;

void jni_set_host_ops(const JniHostOps *ops);
void jni_set_shell_mode(int shell); // SDL.getContext() returns the shell or the streaming activity
JNIEnv *jni_get_env(void);
JavaVM *jni_get_vm(void);

// Tolerant mode, for Qt's many Android classes: unknown classes and members exist. Calls and field reads
// go to `handler` (sig starts with '(' for a method; args is NULL for a field).
#define JNI_REALLY_NULL ((jobject)1) // a handler answer meaning "null", not "no opinion"
typedef jvalue (*JniDynamicHandler)(const char *class_name, const char *name, const char *sig, jobject self, const jvalue *args);
void jni_set_permissive(JniDynamicHandler handler);
jobject jni_new_object(const char *class_name); // never freed
jobject jni_shell_activity(void);               // the SteamShellActivity: what the menus' Qt calls its activity
const char *jni_string(jobject string);         // NULL if not a string
void *jni_find_native(const char *class_name, const char *method); // registered by RegisterNatives

#ifdef __cplusplus
}
#endif
