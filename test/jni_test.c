// Drives the fake JVM (source/shim/shim_jni.c) the way Valve's libmain/libshell do, under qemu-aarch64.
// Verifies method dispatch, varargs marshalling (incl. float promotion), arrays, strings, and that
// anything outside the contract is reported instead of crashing.
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "shim/shim_jni.h"

void shim_log(const char *fmt, ...) { va_list a; va_start(a, fmt); vfprintf(stderr, fmt, a); va_end(a); }
void shim_fatal(const char *m) { fprintf(stderr, "FATAL: %s\n", m); _exit(2); }

static int fails;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c); fails++; } else fprintf(stderr, "ok   %s\n", #c); } while (0)

static struct { int rect[4], vis_video, vis_overlay, tex, cur_w, cur_h, cur_hx, cur_hy, cur_show, done, argc, flags, shell_running;
                float cx, cy, cs; uint32_t px0, px3; char argv[8][64]; } seen = { .done = -99 };
static void h_tex(int id) { seen.tex = id; }
static void h_rect(int x, int y, int w, int h) { seen.rect[0] = x; seen.rect[1] = y; seen.rect[2] = w; seen.rect[3] = h; }
static void h_video(int v) { seen.vis_video = v; }
static void h_overlay(int v) { seen.vis_overlay = v; }
static void h_cursor(const uint32_t *p, int w, int h, int hx, int hy) { seen.px0 = p[0]; seen.px3 = p[3]; seen.cur_w = w; seen.cur_h = h; seen.cur_hx = hx; seen.cur_hy = hy; }
static void h_move(float x, float y, float s) { seen.cx = x; seen.cy = y; seen.cs = s; }
static void h_show(int v) { seen.cur_show = v; }
static void h_done(int r) { seen.done = r; }
static void h_start(int argc, const char *const *argv, int flags) { seen.argc = argc; seen.flags = flags; for (int i = 0; i < argc && i < 8; i++) snprintf(seen.argv[i], 64, "%s", argv[i]); }
static void h_shell(int r) { seen.shell_running = r; }
static const char *h_decoder(const char *mime) { return !strcmp(mime, "video/hevc") ? "nx.hevc" : !strcmp(mime, "video/avc") ? "nx.h264" : NULL; }

int main(void) {
    JniHostOps ops = { .create_video_texture = h_tex, .set_video_display_rect = h_rect, .show_video_surface = h_video,
        .show_overlay_surface = h_overlay, .set_cursor = h_cursor, .move_cursor = h_move, .show_cursor = h_show,
        .streaming_complete = h_done, .start_streaming = h_start, .shell_running = h_shell, .find_best_decoder = h_decoder };
    jni_set_host_ops(&ops);

    JNIEnv *env = jni_get_env();
    CHECK((*env)->GetVersion(env) >= JNI_VERSION_1_6);

    // libmain: Context ctx = SDL.getContext()
    jclass sdl = (*env)->FindClass(env, "org/libsdl/app/SDL");
    CHECK(sdl != NULL);
    jmethodID getctx = (*env)->GetStaticMethodID(env, sdl, "getContext", "()Landroid/content/Context;");
    CHECK(getctx != NULL);
    jobject ctx = (*env)->CallStaticObjectMethod(env, sdl, getctx);
    CHECK(ctx != NULL);
    jclass act = (*env)->GetObjectClass(env, ctx);
    CHECK(act != NULL);

    jmethodID m = (*env)->GetMethodID(env, act, "createVideoTexture", "(I)Landroid/view/Surface;");
    jobject surf = (*env)->CallObjectMethod(env, ctx, m, 7);
    CHECK(m && surf && seen.tex == 7);
    m = (*env)->GetMethodID(env, act, "setVideoDisplayRect", "(IIII)V");
    (*env)->CallVoidMethod(env, ctx, m, 10, 20, 1280, 720);
    CHECK(seen.rect[0] == 10 && seen.rect[1] == 20 && seen.rect[2] == 1280 && seen.rect[3] == 720);
    m = (*env)->GetMethodID(env, act, "showVideoSurface", "()V");
    (*env)->CallVoidMethod(env, ctx, m);
    CHECK(seen.vis_video == 1);
    m = (*env)->GetMethodID(env, act, "hideOverlaySurface", "()V");
    (*env)->CallVoidMethod(env, ctx, m);
    CHECK(seen.vis_overlay == 0);

    // floats go through varargs as doubles
    m = (*env)->GetMethodID(env, act, "moveCursor", "(FFF)V");
    (*env)->CallVoidMethod(env, ctx, m, 1.5, -2.25, 0.75);
    CHECK(seen.cx == 1.5f && seen.cy == -2.25f && seen.cs == 0.75f);
    jvalue fa[3] = { { .f = 9.f }, { .f = 8.f }, { .f = 7.f } };
    (*env)->CallVoidMethodA(env, ctx, m, fa);
    CHECK(seen.cx == 9.f && seen.cy == 8.f && seen.cs == 7.f);
    m = (*env)->GetMethodID(env, act, "showCursor", "(Z)V");
    (*env)->CallVoidMethod(env, ctx, m, 1);
    CHECK(seen.cur_show == 1);

    // cursor bitmap: int[] -> Bitmap -> setCursor
    jintArray px = (*env)->NewIntArray(env, 4);
    jint src[4] = { (jint)0xff112233, 2, 3, (jint)0xff445566 };
    (*env)->SetIntArrayRegion(env, px, 0, 4, src);
    CHECK((*env)->GetArrayLength(env, px) == 4);
    jmethodID mk = (*env)->GetMethodID(env, act, "createCursorBitmap", "([III)Landroid/graphics/Bitmap;");
    jobject bm = (*env)->CallObjectMethod(env, ctx, mk, px, 2, 2);
    CHECK(bm != NULL);
    jmethodID setc = (*env)->GetMethodID(env, act, "setCursor", "(Landroid/graphics/Bitmap;II)V");
    (*env)->CallVoidMethod(env, ctx, setc, bm, 5, 6);
    CHECK(seen.cur_w == 2 && seen.cur_h == 2 && seen.cur_hx == 5 && seen.cur_hy == 6 && seen.px0 == 0xff112233u && seen.px3 == 0xff445566u);

    // SteamLinkUtils statics + String round trip
    jclass utils = (*env)->FindClass(env, "com/valvesoftware/steamlink/SteamLinkUtils");
    jmethodID fbd = (*env)->GetStaticMethodID(env, utils, "findBestDecoder", "(Ljava/lang/String;)Ljava/lang/String;");
    jstring mime = (*env)->NewStringUTF(env, "video/hevc");
    jstring name = (*env)->CallStaticObjectMethod(env, utils, fbd, mime);
    const char *c = name ? (*env)->GetStringUTFChars(env, name, NULL) : NULL;
    CHECK(c && !strcmp(c, "nx.hevc"));
    jstring av1 = (*env)->NewStringUTF(env, "video/av01");
    CHECK((*env)->CallStaticObjectMethod(env, utils, fbd, av1) == NULL);
    jmethodID c4k = (*env)->GetStaticMethodID(env, utils, "canDisplay4KVideo", "()Z");
    CHECK((*env)->CallStaticBooleanMethod(env, utils, c4k) == JNI_FALSE);
    jclass vh = (*env)->FindClass(env, "com/valvesoftware/steamlink/VirtualHere");
    jmethodID vhi = (*env)->GetStaticMethodID(env, vh, "isInstalled", "()Z");
    CHECK((*env)->CallStaticBooleanMethod(env, vh, vhi) == JNI_FALSE);

    // libshell: SteamShellActivity.startStreaming(String[] args, int flags)
    jclass strc = (*env)->FindClass(env, "java/lang/String");
    jobjectArray args = (*env)->NewObjectArray(env, 3, strc, NULL);
    (*env)->SetObjectArrayElement(env, args, 0, (*env)->NewStringUTF(env, "--server"));
    (*env)->SetObjectArrayElement(env, args, 1, (*env)->NewStringUTF(env, "192.168.1.5"));
    (*env)->SetObjectArrayElement(env, args, 2, (*env)->NewStringUTF(env, "--hwaccel"));
    jni_set_shell_mode(1);
    jobject sctx = (*env)->CallStaticObjectMethod(env, sdl, getctx);
    jmethodID ss = (*env)->GetMethodID(env, (*env)->GetObjectClass(env, sctx), "startStreaming", "([Ljava/lang/String;I)V");
    (*env)->CallVoidMethod(env, sctx, ss, args, 3);
    CHECK(seen.argc == 3 && seen.flags == 3 && !strcmp(seen.argv[0], "--server") && !strcmp(seen.argv[1], "192.168.1.5"));
    jmethodID ssr = (*env)->GetStaticMethodID(env, (*env)->GetObjectClass(env, sctx), "setShellRunning", "(Z)V");
    (*env)->CallStaticVoidMethod(env, (*env)->GetObjectClass(env, sctx), ssr, 1);
    CHECK(seen.shell_running == 1);
    jmethodID done = (*env)->GetMethodID(env, act, "streamingComplete", "(I)V");
    (*env)->CallVoidMethod(env, ctx, done, 42);
    CHECK(seen.done == 42);

    // java.util.ArrayList via NewObject
    jclass al = (*env)->FindClass(env, "java/util/ArrayList");
    jmethodID ainit = (*env)->GetMethodID(env, al, "<init>", "()V");
    jobject list = (*env)->NewObject(env, al, ainit);
    jmethodID aadd = (*env)->GetMethodID(env, al, "add", "(Ljava/lang/Object;)Z");
    jmethodID asz = (*env)->GetMethodID(env, al, "size", "()I");
    CHECK((*env)->CallBooleanMethod(env, list, aadd, mime) == JNI_TRUE);
    CHECK((*env)->CallIntMethod(env, list, asz) == 1);

    // outside the contract: reported, NULL result, pending exception that can be cleared
    CHECK((*env)->GetMethodID(env, act, "noSuchMethod", "()V") == NULL);
    CHECK((*env)->ExceptionCheck(env) == JNI_TRUE);
    (*env)->ExceptionClear(env);
    CHECK((*env)->ExceptionCheck(env) == JNI_FALSE);
    CHECK((*env)->FindClass(env, "android/nonexistent/Thing") == NULL);
    (*env)->ExceptionClear(env);
    (*env)->MonitorEnter(env, ctx);   // implemented
    (*env)->GetFieldID(env, act, "x", "I"); // not implemented: logs by name, must not crash
    (*env)->ExceptionClear(env);

    // JavaVM
    JavaVM *vm = NULL; JNIEnv *e2 = NULL;
    CHECK((*env)->GetJavaVM(env, &vm) == JNI_OK && vm != NULL);
    CHECK((*vm)->GetEnv(vm, (void **)&e2, JNI_VERSION_1_6) == JNI_OK && e2 == env);
    CHECK((*vm)->AttachCurrentThread(vm, &e2, NULL) == JNI_OK && e2 == env);

    // The menus' Qt reaches that method through its own activity object, with unknown classes tolerated.
    // That mode cannot be switched off again, so this comes last.
    jni_set_permissive(NULL);
    seen.argc = 0;
    jobject qt = jni_shell_activity();
    (*env)->CallVoidMethod(env, qt, (*env)->GetMethodID(env, (*env)->GetObjectClass(env, qt), "startStreaming", "([Ljava/lang/String;I)V"), args, 5);
    CHECK(seen.argc == 3 && seen.flags == 5);

    // libmain (SDL 3.5) asks for the context as an Activity; it must get the real one in this mode too.
    jni_set_shell_mode(0);
    jobject actx = (*env)->CallStaticObjectMethod(env, sdl, (*env)->GetStaticMethodID(env, sdl, "getContext", "()Landroid/app/Activity;"));
    CHECK(actx == ctx);

    fprintf(stderr, "\n%s (%d failures)\n", fails ? "FAILED" : "ALL PASSED", fails);
    fflush(NULL);
    _exit(fails ? 1 : 0);
}
