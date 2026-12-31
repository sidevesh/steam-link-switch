#include "shim_jni.h"

#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "shim.h"

extern __attribute__((noreturn)) void shim_fatal(const char *msg);
extern const struct JNINativeInterface g_jni_table; // generated: shim_jni_gen.c

// ------------------------------------------------------------------ object model
enum { K_OBJ, K_CLASS, K_STRING, K_INTARR, K_OBJARR, K_BITMAP, K_LIST };
#define IMMORTAL 0x40000000

typedef struct FObj FObj;
typedef struct ClassDef ClassDef;
typedef struct MethodDef MethodDef;
typedef jvalue (*JFn)(FObj *self, const jvalue *a);

struct FObj {
    int rc, kind;
    const ClassDef *cls;
    char *str;       // K_STRING
    void *data;      // K_INTARR int32[], K_BITMAP uint32[]
    int len, w, h;   // lengths / bitmap size
    FObj **objs;     // K_OBJARR, K_LIST
    int cap;
};
struct MethodDef { const char *name, *sig; int is_static; JFn fn; int seen; const ClassDef *owner; FObj *placeholder; };
struct ClassDef { const char *name; MethodDef *methods; int n; FObj class_obj; };

static JniHostOps g_host;
static int g_shell_mode;
static int g_exc;
static JniDynamicHandler g_dynamic; // tolerant mode, see jni_set_permissive
static int g_permissive;

void jni_set_host_ops(const JniHostOps *ops) { g_host = *ops; }
void jni_set_shell_mode(int shell) { g_shell_mode = shell; }

static jvalue JV0(void) { jvalue v; memset(&v, 0, sizeof v); return v; }
static jvalue JVz(int b) { jvalue v = JV0(); v.z = b ? JNI_TRUE : JNI_FALSE; return v; }
static jvalue JVi(int i) { jvalue v = JV0(); v.i = i; return v; }
static jvalue JVl(const void *o) { jvalue v = JV0(); v.l = (jobject)o; return v; }

static FObj *new_obj(int kind, const ClassDef *cls) {
    FObj *o = calloc(1, sizeof *o);
    o->rc = 1; o->kind = kind; o->cls = cls;
    return o;
}

// ------------------------------------------------------------------ Java classes and methods
static ClassDef c_sdl, c_activity, c_shell, c_utils, c_vhere, c_string, c_list, c_surface, c_bitmap, c_array;
static FObj *g_activity, *g_shell_activity, *g_surface;

static FObj *make_string(const char *s) { FObj *o = new_obj(K_STRING, &c_string); o->str = strdup(s ? s : ""); return o; }

static jvalue m_getContext(FObj *s, const jvalue *a) { (void)s; (void)a; return JVl(g_shell_mode ? g_shell_activity : g_activity); }

// ---- SteamLink (streaming activity) ----
static jvalue m_createVideoTexture(FObj *s, const jvalue *a) { (void)s; if (g_host.create_video_texture) g_host.create_video_texture(a[0].i); return JVl(g_surface); }
static jvalue m_updateVideoTexture(FObj *s, const jvalue *a) { (void)s; (void)a; if (g_host.update_video_texture) g_host.update_video_texture(); return JV0(); }
static jvalue m_releaseVideoTexture(FObj *s, const jvalue *a) { (void)s; (void)a; if (g_host.release_video_texture) g_host.release_video_texture(); return JV0(); }
static jvalue m_setVideoDisplayRect(FObj *s, const jvalue *a) { (void)s; if (g_host.set_video_display_rect) g_host.set_video_display_rect(a[0].i, a[1].i, a[2].i, a[3].i); return JV0(); }
static jvalue m_showVideoSurface(FObj *s, const jvalue *a) { (void)s; (void)a; if (g_host.show_video_surface) g_host.show_video_surface(1); return JV0(); }
static jvalue m_hideVideoSurface(FObj *s, const jvalue *a) { (void)s; (void)a; if (g_host.show_video_surface) g_host.show_video_surface(0); return JV0(); }
static jvalue m_showOverlaySurface(FObj *s, const jvalue *a) { (void)s; (void)a; if (g_host.show_overlay_surface) g_host.show_overlay_surface(1); return JV0(); }
static jvalue m_hideOverlaySurface(FObj *s, const jvalue *a) { (void)s; (void)a; if (g_host.show_overlay_surface) g_host.show_overlay_surface(0); return JV0(); }
static jvalue m_createCursorBitmap(FObj *s, const jvalue *a) {
    (void)s;
    FObj *arr = (FObj *)a[0].l, *bm = new_obj(K_BITMAP, &c_bitmap);
    bm->w = a[1].i; bm->h = a[2].i;
    size_t bytes = (size_t)bm->w * bm->h * 4;
    bm->data = calloc(1, bytes ? bytes : 4);
    if (arr && arr->data) memcpy(bm->data, arr->data, bytes < (size_t)arr->len * 4 ? bytes : (size_t)arr->len * 4);
    return JVl(bm);
}
static jvalue m_setCursor(FObj *s, const jvalue *a) {
    (void)s;
    FObj *bm = (FObj *)a[0].l;
    if (g_host.set_cursor && bm) g_host.set_cursor(bm->data, bm->w, bm->h, a[1].i, a[2].i);
    return JV0();
}
static jvalue m_moveCursor(FObj *s, const jvalue *a) { (void)s; if (g_host.move_cursor) g_host.move_cursor(a[0].f, a[1].f, a[2].f); return JV0(); }
static jvalue m_showCursor(FObj *s, const jvalue *a) { (void)s; if (g_host.show_cursor) g_host.show_cursor(a[0].z); return JV0(); }
static jvalue m_shouldEnableLowLatencyOptions(FObj *s, const jvalue *a) { (void)s; (void)a; return JVz(g_host.low_latency_options); }
static jvalue m_streamingComplete(FObj *s, const jvalue *a) { (void)s; if (g_host.streaming_complete) g_host.streaming_complete(a[0].i); return JV0(); }
static jvalue m_noop(FObj *s, const jvalue *a) { (void)s; (void)a; return JV0(); }
static jvalue m_true(FObj *s, const jvalue *a) { (void)s; (void)a; return JVz(1); }
static jvalue m_false(FObj *s, const jvalue *a) { (void)s; (void)a; return JVz(0); }
static jvalue m_minus1(FObj *s, const jvalue *a) { (void)s; (void)a; return JVi(-1); }

// ---- SteamShellActivity (Qt shell) ----
static jvalue m_startStreaming(FObj *s, const jvalue *a) {
    (void)s;
    FObj *arr = (FObj *)a[0].l;
    int n = arr ? arr->len : 0;
    const char **argv = calloc(n + 1, sizeof *argv);
    for (int i = 0; i < n; i++) argv[i] = (arr->objs[i] && arr->objs[i]->str) ? arr->objs[i]->str : "";
    if (g_host.start_streaming) g_host.start_streaming(n, argv, a[1].i);
    else { shim_log("[jni] startStreaming(%d args, flags=%d) -- no host handler\n", n, a[1].i); for (int i = 0; i < n; i++) shim_log("[jni]   arg[%d]=%s\n", i, argv[i]); }
    free(argv);
    return JV0();
}
static jvalue m_setShellRunning(FObj *s, const jvalue *a) { (void)s; if (g_host.shell_running) g_host.shell_running(a[0].z); return JV0(); }
static jvalue m_onShellComplete(FObj *s, const jvalue *a) { (void)s; (void)a; if (g_host.shell_complete) g_host.shell_complete(); return JV0(); }

// ---- SteamLinkUtils (static helpers) ----
static jvalue m_canDisplay4KVideo(FObj *s, const jvalue *a) { (void)s; (void)a; return JVz(g_host.can_display_4k); }
static jvalue m_canDisplayHDRVideo(FObj *s, const jvalue *a) { (void)s; (void)a; return JVz(g_host.can_display_hdr); }
static jvalue m_findBestDecoder(FObj *s, const jvalue *a) {
    (void)s;
    FObj *mime = (FObj *)a[0].l;
    const char *n = (g_host.find_best_decoder && mime && mime->str) ? g_host.find_best_decoder(mime->str) : NULL;
    return JVl(n ? make_string(n) : NULL);
}
static jvalue m_vhIsInstalled(FObj *s, const jvalue *a) { (void)s; (void)a; return JVz(g_host.virtualhere_installed); }

// ---- java.util.ArrayList ----
static jvalue m_listInit(FObj *s, const jvalue *a) { (void)a; s->kind = K_LIST; return JV0(); }
static jvalue m_listAdd(FObj *s, const jvalue *a) {
    (void)a;
    if (s->len == s->cap) { s->cap = s->cap ? s->cap * 2 : 8; s->objs = realloc(s->objs, s->cap * sizeof *s->objs); }
    s->objs[s->len++] = (FObj *)a[0].l;
    return JVz(1);
}
static jvalue m_listSize(FObj *s, const jvalue *a) { (void)a; return JVi(s->len); }
static jvalue m_listGet(FObj *s, const jvalue *a) { return JVl(a[0].i >= 0 && a[0].i < s->len ? s->objs[a[0].i] : NULL); }

#define M(n, sg, st, fn) { n, sg, st, fn, 0 }
static MethodDef k_sdl_methods[] = {
    M("getContext", "()Landroid/app/Activity;", 1, m_getContext), // as libmain asks (SDL 3.5)
    M("getContext", "()Landroid/content/Context;", 1, m_getContext),
};
static MethodDef k_activity_methods[] = {
    M("createVideoTexture", "(I)Landroid/view/Surface;", 0, m_createVideoTexture),
    M("updateVideoTexture", "()V", 0, m_updateVideoTexture), M("releaseVideoTexture", "()V", 0, m_releaseVideoTexture),
    M("setVideoDisplayRect", "(IIII)V", 0, m_setVideoDisplayRect), M("showVideoSurface", "()V", 0, m_showVideoSurface),
    M("hideVideoSurface", "()V", 0, m_hideVideoSurface), M("showOverlaySurface", "()V", 0, m_showOverlaySurface),
    M("hideOverlaySurface", "()V", 0, m_hideOverlaySurface), M("createVideoSurface", "()V", 0, m_noop),
    M("createCursorBitmap", "([III)Landroid/graphics/Bitmap;", 0, m_createCursorBitmap),
    M("setCursor", "(Landroid/graphics/Bitmap;II)V", 0, m_setCursor), M("moveCursor", "(FFF)V", 0, m_moveCursor),
    M("showCursor", "(Z)V", 0, m_showCursor), M("shouldEnableLowLatencyOptions", "()Z", 0, m_shouldEnableLowLatencyOptions),
    M("streamingComplete", "(I)V", 0, m_streamingComplete), M("startVRLink", "(Ljava/lang/String;Ljava/lang/String;)V", 0, m_noop),
    M("findBestDecoder", "(Ljava/lang/String;)Ljava/lang/String;", 0, m_findBestDecoder),
    M("isStreamingActivityAlive", "()Z", 1, m_true),
    // SteamShellActivity
    M("startStreaming", "([Ljava/lang/String;I)V", 0, m_startStreaming), M("setShellRunning", "(Z)V", 1, m_setShellRunning),
    M("onShellComplete", "()V", 1, m_onShellComplete), M("onStreamingResult", "(I)V", 1, m_noop),
    M("setBackButtonTrapEnabled", "(Z)V", 0, m_noop),
    M("messageboxShowMessageBox", "(ILjava/lang/String;Ljava/lang/String;[I[I[Ljava/lang/String;[I)I", 0, m_minus1),
};
static MethodDef k_utils_methods[] = {
    M("canDisplay4KVideo", "()Z", 1, m_canDisplay4KVideo), M("canDisplayHDRVideo", "(ZZZ)Z", 1, m_canDisplayHDRVideo),
    M("findBestDecoder", "(Ljava/lang/String;)Ljava/lang/String;", 1, m_findBestDecoder),
};
static MethodDef k_vhere_methods[] = { M("isInstalled", "()Z", 1, m_vhIsInstalled) };
static MethodDef k_list_methods[] = {
    M("<init>", "()V", 0, m_listInit), M("add", "(Ljava/lang/Object;)Z", 0, m_listAdd), M("size", "()I", 0, m_listSize),
    M("get", "(I)Ljava/lang/Object;", 0, m_listGet),
};
static MethodDef k_surface_methods[] = { M("release", "()V", 0, m_noop), M("isValid", "()Z", 0, m_true) };
#define NMETH(a) ((int)(sizeof(a) / sizeof((a)[0])))

static ClassDef *const k_classes[] = { &c_sdl, &c_activity, &c_shell, &c_utils, &c_vhere, &c_string, &c_list, &c_surface, &c_bitmap, &c_array };
static int g_inited;
static void init_classes(void) {
    if (g_inited) return;
    g_inited = 1;
    c_sdl = (ClassDef){ "org/libsdl/app/SDL", k_sdl_methods, NMETH(k_sdl_methods) };
    c_activity = (ClassDef){ "com/valvesoftware/steamlink/SteamLink", k_activity_methods, NMETH(k_activity_methods) };
    c_shell = (ClassDef){ "com/valvesoftware/steamlink/SteamShellActivity", k_activity_methods, NMETH(k_activity_methods) };
    c_utils = (ClassDef){ "com/valvesoftware/steamlink/SteamLinkUtils", k_utils_methods, NMETH(k_utils_methods) };
    c_vhere = (ClassDef){ "com/valvesoftware/steamlink/VirtualHere", k_vhere_methods, NMETH(k_vhere_methods) };
    c_string = (ClassDef){ "java/lang/String", NULL, 0 };
    c_list = (ClassDef){ "java/util/ArrayList", k_list_methods, NMETH(k_list_methods) };
    c_surface = (ClassDef){ "android/view/Surface", k_surface_methods, NMETH(k_surface_methods) };
    c_bitmap = (ClassDef){ "android/graphics/Bitmap", NULL, 0 };
    c_array = (ClassDef){ "[array", NULL, 0 };
    for (size_t i = 0; i < sizeof k_classes / sizeof k_classes[0]; i++) {
        k_classes[i]->class_obj.rc = IMMORTAL; k_classes[i]->class_obj.kind = K_CLASS; k_classes[i]->class_obj.cls = k_classes[i];
    }
    g_activity = new_obj(K_OBJ, &c_activity); g_activity->rc = IMMORTAL;
    g_shell_activity = new_obj(K_OBJ, &c_shell); g_shell_activity->rc = IMMORTAL;
    g_surface = new_obj(K_OBJ, &c_surface); g_surface->rc = IMMORTAL;
}

// ------------------------------------------------------------------ diagnostics
void jni_unimpl(const char *name) {
    static const char *seen[128];
    static int n;
    for (int i = 0; i < n; i++) if (seen[i] == name) return;
    if (n < 128) seen[n++] = name;
    shim_log("[jni] UNIMPLEMENTED JNI function called: %s\n", name);
}

// ------------------------------------------------------------------ core JNI
jint jn_GetVersion(JNIEnv *e) { (void)e; return JNI_VERSION_1_6; }

// ---- tolerated classes and their members, created on first lookup
static pthread_mutex_t g_dyn_lock = PTHREAD_MUTEX_INITIALIZER;
static ClassDef *g_dyn_classes[256];
static int g_ndyn_classes;
static MethodDef *g_dyn_members[2048];
static int g_ndyn_members;

static ClassDef *dynamic_class(const char *name) {
    pthread_mutex_lock(&g_dyn_lock);
    ClassDef *c = NULL;
    for (int i = 0; !c && i < g_ndyn_classes; i++)
        if (!strcmp(g_dyn_classes[i]->name, name)) c = g_dyn_classes[i];
    if (!c && g_ndyn_classes < 256) {
        c = calloc(1, sizeof *c);
        c->name = strdup(name);
        c->class_obj = (FObj){ .rc = IMMORTAL, .kind = K_CLASS, .cls = c };
        g_dyn_classes[g_ndyn_classes++] = c;
    }
    pthread_mutex_unlock(&g_dyn_lock);
    if (!c) shim_fatal("too many Java classes");
    return c;
}

static MethodDef *dynamic_member(const ClassDef *c, const char *name, const char *sig, int is_static) {
    pthread_mutex_lock(&g_dyn_lock);
    MethodDef *m = NULL;
    for (int i = 0; !m && i < g_ndyn_members; i++) {
        MethodDef *k = g_dyn_members[i];
        if (k->owner == c && k->is_static == is_static && !strcmp(k->name, name) && !strcmp(k->sig, sig)) m = k;
    }
    if (!m && g_ndyn_members < 2048) {
        m = calloc(1, sizeof *m);
        m->name = strdup(name);
        m->sig = strdup(sig);
        m->is_static = is_static;
        m->owner = c;
        g_dyn_members[g_ndyn_members++] = m;
    }
    pthread_mutex_unlock(&g_dyn_lock);
    if (!m) shim_fatal("too many Java members");
    return m;
}

void jni_set_permissive(JniDynamicHandler handler) {
    g_permissive = 1;
    g_dynamic = handler;
}

jobject jni_new_object(const char *class_name) {
    init_classes();
    FObj *o = new_obj(K_OBJ, dynamic_class(class_name));
    o->rc = IMMORTAL;
    return (jobject)o;
}

jobject jni_shell_activity(void) {
    init_classes();
    return (jobject)g_shell_activity;
}

const char *jni_string(jobject s) { return s && ((FObj *)s)->kind == K_STRING ? ((FObj *)s)->str : NULL; }

jclass jn_FindClass(JNIEnv *e, const char *name) {
    (void)e; init_classes();
    for (size_t i = 0; i < sizeof k_classes / sizeof k_classes[0]; i++)
        if (!strcmp(k_classes[i]->name, name)) return (jclass)&k_classes[i]->class_obj;
    if (g_permissive) return (jclass)&dynamic_class(name)->class_obj;
    shim_log("[jni] FindClass(\"%s\") -> not found (add it to shim_jni.c if a guest needs it)\n", name);
    g_exc = 1;
    return NULL;
}
jclass jn_GetObjectClass(JNIEnv *e, jobject o) {
    (void)e; init_classes();
    FObj *f = (FObj *)o;
    if (!f) return NULL;
    return (jclass)&(f->cls ? f->cls : &c_array)->class_obj;
}
jboolean jn_IsSameObject(JNIEnv *e, jobject a, jobject b) { (void)e; return a == b; }
jboolean jn_IsInstanceOf(JNIEnv *e, jobject o, jclass c) { (void)e; return o && c && ((FObj *)o)->cls == ((FObj *)c)->cls; }

static jmethodID find_method(jclass clazz, const char *name, const char *sig, int is_static) {
    init_classes();
    if (!clazz) { shim_log("[jni] method %s looked up on a null class\n", name); g_exc = 1; return NULL; }
    const ClassDef *c = ((FObj *)clazz)->cls;
    for (int i = 0; c && i < c->n; i++) {
        MethodDef *m = &c->methods[i];
        if (m->is_static == is_static && !strcmp(m->name, name) && !strcmp(m->sig, sig)) return (jmethodID)m;
    }
    if (g_permissive && c) {
        // On a class of Steam Link's own, a tolerated method is a missing piece: whatever it was for will not happen.
        // (The Android getters the menus' Qt calls on its activity are expected.)
        if ((!strncmp(c->name, "com/valvesoftware/", 18) || !strncmp(c->name, "org/libsdl/", 11)) && strncmp(name, "get", 3))
            shim_log("[jni] NOT IMPLEMENTED: %s.%s%s\n", c->name, name, sig);
        return (jmethodID)dynamic_member(c, name, sig, is_static);
    }
    shim_log("[jni] %s%sID(%s, \"%s\", \"%s\") -> NOT IMPLEMENTED\n", "Get", is_static ? "StaticMethod" : "Method",
             c ? c->name : "?", name, sig);
    g_exc = 1;
    return NULL;
}
jmethodID jn_GetMethodID(JNIEnv *e, jclass c, const char *n, const char *s) { (void)e; return find_method(c, n, s, 0); }
jmethodID jn_GetStaticMethodID(JNIEnv *e, jclass c, const char *n, const char *s) { (void)e; return find_method(c, n, s, 1); }

// ---- argument marshalling for the "..." and "V" call forms
static int sig_params(const char *sig, char *types, int max) {
    int n = 0;
    const char *p = sig + 1; // skip '('
    while (*p && *p != ')' && n < max) {
        char c = *p;
        if (c == '[') { while (*p == '[') p++; if (*p == 'L') while (*p != ';') p++; types[n++] = 'L'; p++; continue; }
        if (c == 'L') { while (*p != ';') p++; types[n++] = 'L'; p++; continue; }
        types[n++] = c; p++;
    }
    return n;
}
static void gather(jmethodID mid, va_list ap, jvalue *out) {
    memset(out, 0, 16 * sizeof(jvalue));
    const MethodDef *m = (const MethodDef *)mid;
    if (!m) return;
    char t[16];
    int n = sig_params(m->sig, t, 16);
    for (int i = 0; i < n; i++) {
        switch (t[i]) {
        case 'Z': out[i].z = (jboolean)va_arg(ap, int); break;
        case 'B': out[i].b = (jbyte)va_arg(ap, int); break;
        case 'C': out[i].c = (jchar)va_arg(ap, int); break;
        case 'S': out[i].s = (jshort)va_arg(ap, int); break;
        case 'I': out[i].i = va_arg(ap, jint); break;
        case 'J': out[i].j = va_arg(ap, jlong); break;
        case 'F': out[i].f = (jfloat)va_arg(ap, double); break; // floats are promoted in varargs
        case 'D': out[i].d = va_arg(ap, double); break;
        default: out[i].l = va_arg(ap, jobject); break;
        }
    }
}
static jvalue dynamic_value(MethodDef *m, jobject self, const jvalue *args);

static jvalue invoke(jobject self, jmethodID mid, const jvalue *args) {
    MethodDef *m = (MethodDef *)mid;
    if (!m) { shim_log("[jni] call through NULL jmethodID\n"); return JV0(); }
    if (!m->fn) { // a method of a tolerated class: the host may answer, otherwise zero / null
        if (!m->seen) { m->seen = 1; shim_log("[jni] first call (answered by the app, or 0/null if it has no answer): %s.%s%s\n", m->owner->name, m->name, m->sig); }
        return dynamic_value(m, self, args);
    }
    if (!m->seen) { m->seen = 1; shim_log("[jni] first call: %s%s\n", m->name, m->sig); }
    return m->fn((FObj *)self, args);
}

#define CALL_FAMILY(NAME, CT, FIELD) \
    CT jn_Call##NAME##MethodA(JNIEnv *e, jobject o, jmethodID m, const jvalue *a) { (void)e; return invoke(o, m, a).FIELD; } \
    CT jn_Call##NAME##MethodV(JNIEnv *e, jobject o, jmethodID m, va_list ap) { (void)e; jvalue a[16]; gather(m, ap, a); return invoke(o, m, a).FIELD; } \
    CT jn_Call##NAME##Method(JNIEnv *e, jobject o, jmethodID m, ...) { (void)e; va_list ap; va_start(ap, m); jvalue a[16]; gather(m, ap, a); va_end(ap); return invoke(o, m, a).FIELD; } \
    CT jn_CallStatic##NAME##MethodA(JNIEnv *e, jclass c, jmethodID m, const jvalue *a) { (void)e; return invoke(c, m, a).FIELD; } \
    CT jn_CallStatic##NAME##MethodV(JNIEnv *e, jclass c, jmethodID m, va_list ap) { (void)e; jvalue a[16]; gather(m, ap, a); return invoke(c, m, a).FIELD; } \
    CT jn_CallStatic##NAME##Method(JNIEnv *e, jclass c, jmethodID m, ...) { (void)e; va_list ap; va_start(ap, m); jvalue a[16]; gather(m, ap, a); va_end(ap); return invoke(c, m, a).FIELD; }
CALL_FAMILY(Object, jobject, l)
CALL_FAMILY(Boolean, jboolean, z)
CALL_FAMILY(Byte, jbyte, b)
CALL_FAMILY(Char, jchar, c)
CALL_FAMILY(Short, jshort, s)
CALL_FAMILY(Int, jint, i)
CALL_FAMILY(Long, jlong, j)
CALL_FAMILY(Float, jfloat, f)
CALL_FAMILY(Double, jdouble, d)

void jn_CallVoidMethodA(JNIEnv *e, jobject o, jmethodID m, const jvalue *a) { (void)e; invoke(o, m, a); }
void jn_CallVoidMethodV(JNIEnv *e, jobject o, jmethodID m, va_list ap) { (void)e; jvalue a[16]; gather(m, ap, a); invoke(o, m, a); }
void jn_CallVoidMethod(JNIEnv *e, jobject o, jmethodID m, ...) { (void)e; va_list ap; va_start(ap, m); jvalue a[16]; gather(m, ap, a); va_end(ap); invoke(o, m, a); }
void jn_CallStaticVoidMethodA(JNIEnv *e, jclass c, jmethodID m, const jvalue *a) { (void)e; invoke(c, m, a); }
void jn_CallStaticVoidMethodV(JNIEnv *e, jclass c, jmethodID m, va_list ap) { (void)e; jvalue a[16]; gather(m, ap, a); invoke(c, m, a); }
void jn_CallStaticVoidMethod(JNIEnv *e, jclass c, jmethodID m, ...) { (void)e; va_list ap; va_start(ap, m); jvalue a[16]; gather(m, ap, a); va_end(ap); invoke(c, m, a); }

static jobject new_object(jclass c, jmethodID m, const jvalue *a) {
    FObj *o = new_obj(K_OBJ, ((FObj *)c)->cls);
    if (m) invoke(o, m, a);
    return o;
}
jobject jn_NewObjectA(JNIEnv *e, jclass c, jmethodID m, const jvalue *a) { (void)e; return new_object(c, m, a); }
jobject jn_NewObjectV(JNIEnv *e, jclass c, jmethodID m, va_list ap) { (void)e; jvalue a[16]; gather(m, ap, a); return new_object(c, m, a); }
jobject jn_NewObject(JNIEnv *e, jclass c, jmethodID m, ...) { (void)e; va_list ap; va_start(ap, m); jvalue a[16]; gather(m, ap, a); va_end(ap); return new_object(c, m, a); }

// ---- references
jobject jn_NewGlobalRef(JNIEnv *e, jobject o) { (void)e; if (o && ((FObj *)o)->rc < IMMORTAL) ((FObj *)o)->rc++; return o; }
jobject jn_NewLocalRef(JNIEnv *e, jobject o) { return jn_NewGlobalRef(e, o); }
static void release(jobject o) {
    FObj *f = (FObj *)o;
    if (!f || f->rc >= IMMORTAL || f->kind == K_CLASS || f->kind == K_OBJ) return;
    if (--f->rc > 0) return;
    free(f->str); free(f->data); free(f->objs); free(f);
}
void jn_DeleteGlobalRef(JNIEnv *e, jobject o) { (void)e; release(o); }
void jn_DeleteLocalRef(JNIEnv *e, jobject o) { (void)e; release(o); }
jint jn_EnsureLocalCapacity(JNIEnv *e, jint n) { (void)e; (void)n; return 0; }
jint jn_PushLocalFrame(JNIEnv *e, jint n) { (void)e; (void)n; return 0; }
jobject jn_PopLocalFrame(JNIEnv *e, jobject r) { (void)e; return r; }
jint jn_MonitorEnter(JNIEnv *e, jobject o) { (void)e; (void)o; return 0; }
jint jn_MonitorExit(JNIEnv *e, jobject o) { (void)e; (void)o; return 0; }

// ---- exceptions
jboolean jn_ExceptionCheck(JNIEnv *e) { (void)e; return g_exc ? JNI_TRUE : JNI_FALSE; }
jthrowable jn_ExceptionOccurred(JNIEnv *e) { (void)e; return g_exc ? (jthrowable)g_surface : NULL; }
void jn_ExceptionClear(JNIEnv *e) { (void)e; g_exc = 0; }
void jn_ExceptionDescribe(JNIEnv *e) { (void)e; if (g_exc) shim_log("[jni] pending exception\n"); }
jint jn_ThrowNew(JNIEnv *e, jclass c, const char *msg) { (void)e; (void)c; shim_log("[jni] ThrowNew: %s\n", msg ? msg : ""); g_exc = 1; return 0; }
void jn_FatalError(JNIEnv *e, const char *msg) { (void)e; shim_fatal(msg ? msg : "JNI FatalError"); }

// ---- strings
jstring jn_NewStringUTF(JNIEnv *e, const char *s) { (void)e; init_classes(); return (jstring)make_string(s); }
const char *jn_GetStringUTFChars(JNIEnv *e, jstring s, jboolean *copy) { (void)e; if (copy) *copy = JNI_FALSE; return s ? ((FObj *)s)->str : NULL; }
void jn_ReleaseStringUTFChars(JNIEnv *e, jstring s, const char *c) { (void)e; (void)s; (void)c; }
jsize jn_GetStringUTFLength(JNIEnv *e, jstring s) { (void)e; return s ? (jsize)strlen(((FObj *)s)->str) : 0; }
jsize jn_GetStringLength(JNIEnv *e, jstring s) {
    (void)e;
    jsize n = 0;
    for (const unsigned char *p = s ? (const unsigned char *)((FObj *)s)->str : (const unsigned char *)""; *p; p++) if ((*p & 0xC0) != 0x80) n++;
    return n;
}

// ---- arrays
jsize jn_GetArrayLength(JNIEnv *e, jarray a) { (void)e; return a ? ((FObj *)a)->len : 0; }
jintArray jn_NewIntArray(JNIEnv *e, jsize n) {
    (void)e; init_classes();
    FObj *o = new_obj(K_INTARR, &c_array);
    o->len = n; o->data = calloc(n > 0 ? n : 1, sizeof(jint));
    return (jintArray)o;
}
void jn_SetIntArrayRegion(JNIEnv *e, jintArray a, jsize start, jsize len, const jint *buf) { (void)e; FObj *o = (FObj *)a; if (o && start >= 0 && start + len <= o->len) memcpy((jint *)o->data + start, buf, len * sizeof(jint)); }
void jn_GetIntArrayRegion(JNIEnv *e, jintArray a, jsize start, jsize len, jint *buf) { (void)e; FObj *o = (FObj *)a; if (o && start >= 0 && start + len <= o->len) memcpy(buf, (jint *)o->data + start, len * sizeof(jint)); }
jint *jn_GetIntArrayElements(JNIEnv *e, jintArray a, jboolean *copy) { (void)e; if (copy) *copy = JNI_FALSE; return a ? (jint *)((FObj *)a)->data : NULL; }
void jn_ReleaseIntArrayElements(JNIEnv *e, jintArray a, jint *p, jint mode) { (void)e; (void)a; (void)p; (void)mode; }
void *jn_GetPrimitiveArrayCritical(JNIEnv *e, jarray a, jboolean *copy) { (void)e; if (copy) *copy = JNI_FALSE; return a ? ((FObj *)a)->data : NULL; }
void jn_ReleasePrimitiveArrayCritical(JNIEnv *e, jarray a, void *p, jint mode) { (void)e; (void)a; (void)p; (void)mode; }
jobjectArray jn_NewObjectArray(JNIEnv *e, jsize n, jclass c, jobject init) {
    (void)e; (void)c; init_classes();
    FObj *o = new_obj(K_OBJARR, &c_array);
    o->len = n; o->objs = calloc(n > 0 ? n : 1, sizeof *o->objs);
    for (jsize i = 0; i < n; i++) o->objs[i] = (FObj *)init;
    return (jobjectArray)o;
}
jobject jn_GetObjectArrayElement(JNIEnv *e, jobjectArray a, jsize i) { (void)e; FObj *o = (FObj *)a; return (o && i >= 0 && i < o->len) ? o->objs[i] : NULL; }
void jn_SetObjectArrayElement(JNIEnv *e, jobjectArray a, jsize i, jobject v) { (void)e; FObj *o = (FObj *)a; if (o && i >= 0 && i < o->len) o->objs[i] = (FObj *)v; }

// What a tolerated method returns (or field holds). Android code assumes objects are there, so unless the
// host answers otherwise an object type yields an empty placeholder of that type, not null.
static ClassDef *dynamic_class(const char *name);
static jvalue dynamic_value(MethodDef *m, jobject self, const jvalue *args) {
    jvalue v = g_dynamic ? g_dynamic(m->owner->name, m->name, m->sig, self, args) : JV0();
    const char *type = m->sig[0] == '(' ? strchr(m->sig, ')') + 1 : m->sig;
    if (*type != 'L' && *type != '[') return v;
    if (v.l == JNI_REALLY_NULL) return JV0();
    if (v.l) return v;
    if (!m->placeholder) {
        FObj *o;
        if (!strcmp(type, "Ljava/lang/String;")) {
            o = make_string("");
        } else if (*type == '[') {
            o = new_obj(K_OBJARR, &c_array);
        } else {
            char name[200];
            snprintf(name, sizeof name, "%.*s", (int)strlen(type) - 2, type + 1);
            o = new_obj(K_OBJ, dynamic_class(name));
        }
        o->rc = IMMORTAL;
        m->placeholder = o;
    }
    v.l = (jobject)m->placeholder;
    return v;
}

// ---- fields (tolerant mode only): read through the host, writes are ignored
jfieldID jn_GetFieldID(JNIEnv *e, jclass c, const char *n, const char *sig) {
    (void)e;
    if (!g_permissive || !c) { g_exc = 1; return NULL; }
    return (jfieldID)dynamic_member(((FObj *)c)->cls, n, sig, 0);
}
jfieldID jn_GetStaticFieldID(JNIEnv *e, jclass c, const char *n, const char *sig) {
    (void)e;
    if (!g_permissive || !c) { g_exc = 1; return NULL; }
    return (jfieldID)dynamic_member(((FObj *)c)->cls, n, sig, 1);
}
static jvalue field_value(jobject self, jfieldID f) {
    const MethodDef *m = (const MethodDef *)f;
    return m ? dynamic_value((MethodDef *)f, self, NULL) : JV0();
}
#define FIELDS(NAME, CT, MEMBER) \
    CT jn_Get##NAME##Field(JNIEnv *e, jobject o, jfieldID f) { (void)e; return field_value(o, f).MEMBER; } \
    CT jn_GetStatic##NAME##Field(JNIEnv *e, jclass c, jfieldID f) { (void)e; return field_value((jobject)c, f).MEMBER; } \
    void jn_Set##NAME##Field(JNIEnv *e, jobject o, jfieldID f, CT v) { (void)e; (void)o; (void)f; (void)v; } \
    void jn_SetStatic##NAME##Field(JNIEnv *e, jclass c, jfieldID f, CT v) { (void)e; (void)c; (void)f; (void)v; }
FIELDS(Object, jobject, l)
FIELDS(Boolean, jboolean, z)
FIELDS(Int, jint, i)
FIELDS(Long, jlong, j)
FIELDS(Float, jfloat, f)
FIELDS(Double, jdouble, d)

// ---- UTF-16 strings (Qt's QString)
jstring jn_NewString(JNIEnv *e, const jchar *u, jsize n) {
    (void)e;
    init_classes();
    char *out = malloc((size_t)(n > 0 ? n : 0) * 3 + 1), *p = out;
    if (!out) return NULL;
    for (jsize i = 0; i < n; i++) {
        uint32_t c = u[i];
        if (c >= 0xd800 && c < 0xdc00 && i + 1 < n && u[i + 1] >= 0xdc00 && u[i + 1] < 0xe000)
            c = 0x10000 + ((c - 0xd800) << 10) + (u[++i] - 0xdc00);
        if (c < 0x80) *p++ = (char)c;
        else if (c < 0x800) { *p++ = (char)(0xc0 | c >> 6); *p++ = (char)(0x80 | (c & 63)); }
        else if (c < 0x10000) { *p++ = (char)(0xe0 | c >> 12); *p++ = (char)(0x80 | ((c >> 6) & 63)); *p++ = (char)(0x80 | (c & 63)); }
        else { *p++ = (char)(0xf0 | c >> 18); *p++ = (char)(0x80 | ((c >> 12) & 63)); *p++ = (char)(0x80 | ((c >> 6) & 63)); *p++ = (char)(0x80 | (c & 63)); }
    }
    *p = 0;
    FObj *o = make_string(out);
    free(out);
    return (jstring)o;
}
static jsize to_utf16(const char *s, jchar *out) { // out may be NULL to count
    const unsigned char *p = (const unsigned char *)(s ? s : "");
    jsize n = 0;
    while (*p) {
        uint32_t c = *p++;
        int more = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
        if (more) c &= 0x3f >> more;
        while (more-- && (*p & 0xc0) == 0x80) c = (c << 6) | (*p++ & 63);
        if (c >= 0x10000) {
            if (out) { out[n] = (jchar)(0xd800 + ((c - 0x10000) >> 10)); out[n + 1] = (jchar)(0xdc00 + (c & 0x3ff)); }
            n += 2;
        } else {
            if (out) out[n] = (jchar)c;
            n++;
        }
    }
    return n;
}
const jchar *jn_GetStringChars(JNIEnv *e, jstring s, jboolean *copy) {
    (void)e;
    if (!s) return NULL;
    const char *u = ((FObj *)s)->str;
    jchar *out = calloc((size_t)to_utf16(u, NULL) + 1, sizeof *out);
    if (out) to_utf16(u, out);
    if (copy) *copy = JNI_TRUE;
    return out;
}
void jn_ReleaseStringChars(JNIEnv *e, jstring s, const jchar *c) { (void)e; (void)s; free((void *)c); }
void jn_GetStringRegion(JNIEnv *e, jstring s, jsize start, jsize len, jchar *buf) {
    const jchar *all = jn_GetStringChars(e, s, NULL);
    if (all && start >= 0 && len >= 0 && start + len <= to_utf16(((FObj *)s)->str, NULL)) memcpy(buf, all + start, len * sizeof *buf);
    free((void *)all);
}
jweak jn_NewWeakGlobalRef(JNIEnv *e, jobject o) { return (jweak)jn_NewGlobalRef(e, o); }
void jn_DeleteWeakGlobalRef(JNIEnv *e, jweak o) { (void)e; release((jobject)o); }

// ---- natives registered by the guest, so the host can call them as Java would
static struct { const ClassDef *cls; char *name; void *fn; } g_natives[256];
static int g_nnatives;

jint jn_RegisterNatives(JNIEnv *e, jclass c, const JNINativeMethod *m, jint n) {
    (void)e;
    const ClassDef *cls = c ? ((FObj *)c)->cls : NULL;
    for (jint i = 0; i < n; i++) {
        shim_log("[jni] RegisterNatives: %s.%s%s\n", cls ? cls->name : "?", m[i].name, m[i].signature);
        if (cls && g_nnatives < 256) {
            g_natives[g_nnatives].cls = cls;
            g_natives[g_nnatives].name = strdup(m[i].name);
            g_natives[g_nnatives++].fn = m[i].fnPtr;
        }
    }
    return JNI_OK;
}

void *jni_find_native(const char *class_name, const char *method) {
    for (int i = g_nnatives - 1; i >= 0; i--)
        if (!strcmp(g_natives[i].cls->name, class_name) && !strcmp(g_natives[i].name, method)) return g_natives[i].fn;
    return NULL;
}

// ------------------------------------------------------------------ JavaVM / JNIEnv
static jint vm_destroy(JavaVM *vm) { (void)vm; return JNI_OK; }
static jint vm_attach(JavaVM *vm, JNIEnv **env, void *args) { (void)vm; (void)args; *env = jni_get_env(); return JNI_OK; }
static jint vm_detach(JavaVM *vm) { (void)vm; return JNI_OK; }
static jint vm_getenv(JavaVM *vm, void **env, jint ver) { (void)vm; (void)ver; *env = jni_get_env(); return JNI_OK; }
static const struct JNIInvokeInterface g_invoke = { NULL, NULL, NULL, vm_destroy, vm_attach, vm_detach, vm_getenv, vm_attach };
static const struct JNIInvokeInterface *g_vm = &g_invoke;
static const struct JNINativeInterface *g_env = &g_jni_table;

jint jn_GetJavaVM(JNIEnv *e, JavaVM **vm) { (void)e; *vm = (JavaVM *)&g_vm; return JNI_OK; }
JNIEnv *jni_get_env(void) { init_classes(); return (JNIEnv *)&g_env; }
JavaVM *jni_get_vm(void) { init_classes(); return (JavaVM *)&g_vm; }
