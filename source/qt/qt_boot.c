#include "qt_boot.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>

#include "media/window.h"
#include "shim/path_map.h"
#include "shim/shim.h"
#include "shim/shim_jni.h"

#define QT_NATIVE "org/qtproject/qt5/android/QtNative"

typedef jboolean (*StartPlugin)(JNIEnv *, jclass, jstring params, jstring env);
typedef void (*SetMetrics)(JNIEnv *, jclass, jint, jint, jint, jint, jdouble, jdouble, jdouble, jdouble);
typedef void (*Plain)(JNIEnv *, jclass);
typedef void (*SetSurface)(JNIEnv *, jclass, jint id, jobject surface, jint w, jint h);
typedef void (*Mouse)(JNIEnv *, jclass, jint window, jint x, jint y);
typedef void (*Key)(JNIEnv *, jclass, jint key, jint unicode, jint modifiers, jboolean repeat);
typedef void (*IntArg)(JNIEnv *, jclass, jint);

static QtBootConfig g_cfg;
static jclass g_class;
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static volatile bool g_keyboard_wanted;
static bool g_wake = true;
static volatile unsigned g_keyboard_hints;
static char g_url[1024], g_url_taken[1024];

// surfaces Qt asked for; each is attached from qt_boot_pump, as Java does on its UI thread
#define MAX_SURFACES 4
static struct { bool used, pending; int id, w, h; jobject object; } g_surfaces[MAX_SURFACES];

static jvalue answer(const char *cls, const char *name, const char *sig, jobject self, const jvalue *a) {
    (void)self;
    jvalue v;
    memset(&v, 0, sizeof v);
    if (!strcmp(cls, "android/os/Build$VERSION") && !strcmp(name, "SDK_INT")) v.i = 28;
    if (!strcmp(cls, "java/lang/ClassLoader") && !strcmp(name, "loadClass") && a) { // QJNIEnvironment::findClass
        const char *wanted = jni_string(a[0].l);
        if (wanted) {
            char path[256];
            snprintf(path, sizeof path, "%s", wanted);
            for (char *p = path; *p; p++)
                if (*p == '.') *p = '/';
            JNIEnv *env = jni_get_env();
            v.l = (*env)->FindClass(env, path);
        }
        return v;
    }
    // Where Qt and the app keep their files (Context.getFilesDir().getAbsolutePath() and friends)
    if (!strcmp(cls, "java/io/File") && (!strcmp(name, "getAbsolutePath") || !strcmp(name, "getPath"))) {
        JNIEnv *env = jni_get_env();
        v.l = (*env)->NewStringUTF(env, g_cfg.datadir);
        return v;
    }
    if (strcmp(cls, QT_NATIVE)) return v;

    if (!strcmp(name, "service")) {
        v.l = JNI_REALLY_NULL; // we are an activity, not a service
    } else if (!strcmp(name, "activity")) {
        // Steam Link's own activity: the menus start a stream by calling startStreaming on it.
        v.l = jni_shell_activity();
    } else if (!strcmp(name, "classLoader")) {
        static jobject loader;
        if (!loader) loader = jni_new_object("java/lang/ClassLoader");
        v.l = loader;
    } else if (!strcmp(name, "createSurface") && a && !strncmp(sig, "(IZIIIII)", 9)) {
        // (id, onTop, x, y, width, height, imageDepth)
        pthread_mutex_lock(&g_lock);
        // The menus paint everything into one surface. After a stream they start over and ask for a new one
        // without giving the old one back, which would otherwise stay on the screen.
        for (int i = 0; i < MAX_SURFACES; i++)
            if (g_surfaces[i].used) {
                window_remove(g_surfaces[i].object);
                g_surfaces[i].used = false;
                g_surfaces[i].object = NULL;
            }
        for (int i = 0; i < MAX_SURFACES; i++) {
            if (g_surfaces[i].used) continue;
            const int w = a[4].i > 0 ? a[4].i : g_cfg.width, h = a[5].i > 0 ? a[5].i : g_cfg.height;
            if (!g_surfaces[i].object) g_surfaces[i].object = jni_new_object("android/view/Surface");
            g_surfaces[i].used = g_surfaces[i].pending = true;
            g_surfaces[i].id = a[0].i;
            g_surfaces[i].w = w;
            g_surfaces[i].h = h;
            shim_log("[qt] surface %d requested, %dx%d at %d,%d\n", a[0].i, w, h, a[2].i, a[3].i);
            break;
        }
        pthread_mutex_unlock(&g_lock);
    } else if (!strcmp(name, "setSurfaceGeometry") && a) { // (id, x, y, width, height)
        pthread_mutex_lock(&g_lock);
        for (int i = 0; i < MAX_SURFACES; i++)
            if (g_surfaces[i].used && g_surfaces[i].id == a[0].i && a[3].i > 0 && a[4].i > 0 &&
                (g_surfaces[i].w != a[3].i || g_surfaces[i].h != a[4].i)) {
                // a new surface, as on Android: the old buffers stay until Qt lets go of them
                window_remove(g_surfaces[i].object);
                g_surfaces[i].object = jni_new_object("android/view/Surface");
                g_surfaces[i].w = a[3].i;
                g_surfaces[i].h = a[4].i;
                g_surfaces[i].pending = true;
                shim_log("[qt] surface %d is now %dx%d\n", a[0].i, a[3].i, a[4].i);
            }
        pthread_mutex_unlock(&g_lock);
    } else if (!strcmp(name, "openURL") && a) { // (url, mime type); opened by the host's thread
        const char *url = jni_string(a[0].l);
        if (url && !strncmp(url, "http", 4)) {
            pthread_mutex_lock(&g_lock);
            snprintf(g_url, sizeof g_url, "%s", url);
            pthread_mutex_unlock(&g_lock);
            v.z = JNI_TRUE;
        }
    } else if (!strcmp(name, "showSoftwareKeyboard") && a) { // (x, y, width, height, hints, enter key)
        g_keyboard_hints = (unsigned)a[4].i;
        g_keyboard_wanted = true;
    } else if (!strcmp(name, "hideSoftwareKeyboard")) {
        g_keyboard_wanted = false;
    } else if (!strcmp(name, "destroySurface") && a) {
        pthread_mutex_lock(&g_lock);
        for (int i = 0; i < MAX_SURFACES; i++)
            if (g_surfaces[i].used && g_surfaces[i].id == a[0].i) {
                window_remove(g_surfaces[i].object);
                g_surfaces[i].used = false;
            }
        pthread_mutex_unlock(&g_lock);
    }
    return v;
}

static void *native(const char *name) {
    void *fn = jni_find_native(QT_NATIVE, name);
    if (!fn) shim_log("[qt] the plugin did not register %s\n", name);
    return fn;
}

static void *qt_thread(void *arg) {
    (void)arg;
    qt_boot_thread_start();
    watchdog_register("qt");
    Plain start = (Plain)native("startQtApplication");
    if (start) start(jni_get_env(), g_class);
    shim_log("[qt] startQtApplication returned\n");
    return NULL;
}

bool qt_boot_start(const QtBootConfig *cfg) {
    g_cfg = *cfg;
    ElfLoader *ld = cfg->loader;
    path_map_set_fonts(cfg->fontdir);
    jni_set_permissive(answer);
    jni_set_shell_mode(1);

    static const char *const libs[] = { "libshell_arm64-v8a.so", "libplugins_platforms_qtforandroid_arm64-v8a.so" };
    for (size_t i = 0; i < sizeof libs / sizeof libs[0]; i++)
        if (!elf_load(ld, libs[i])) { shim_log("[qt] cannot load %s\n", libs[i]); return false; }
    shim_log("[qt] running constructors\n");
    elf_run_init(ld);

    for (ElfLib *l = ld->libs; l; l = l->next) { // what System.loadLibrary does
        jint (*onload)(JavaVM *, void *) = elf_lookup(ld, l, "JNI_OnLoad");
        if (!onload) continue;
        shim_log("[qt] JNI_OnLoad: %s\n", l->name);
        const jint version = onload(jni_get_vm(), NULL);
        if (version < 0) { shim_log("[qt] JNI_OnLoad failed in %s\n", l->name); return false; }
    }

    JNIEnv *env = jni_get_env();
    g_class = (*env)->FindClass(env, QT_NATIVE);
    StartPlugin start_plugin = (StartPlugin)native("startQtAndroidPlugin");
    if (!start_plugin || !native("setDisplayMetrics")) return false;

    // As QtNative.startApplication: tab-separated parameters and environment.
    char params[512], vars[1024];
    // The platform goes in the environment, not as "-platform android": the menus hand leftover arguments on
    // to the stream client, which then fails to start a second stream.
    snprintf(params, sizeof params, "%s/libshell_arm64-v8a.so", cfg->libdir);
    snprintf(vars, sizeof vars,
             "HOME=%s\tTMPDIR=%s/tmp\tQT_QPA_PLATFORM=android\tQT_PLUGIN_PATH=%s\tQT_QPA_PLATFORM_PLUGIN_PATH=%s\t"
             "QT_ANDROID_FONT_LOCATION=%s",
             cfg->datadir, cfg->datadir, cfg->libdir, cfg->libdir, cfg->fontdir);
    shim_log("[qt] startQtAndroidPlugin\n");
    if (!start_plugin(env, g_class, (*env)->NewStringUTF(env, params), (*env)->NewStringUTF(env, vars))) {
        shim_log("[qt] startQtAndroidPlugin failed\n");
        return false;
    }
    qt_boot_resize(cfg->width, cfg->height, cfg->density);

    pthread_t thread;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 4 * 1024 * 1024);
    const int rc = pthread_create(&thread, &attr, qt_thread, NULL);
    pthread_attr_destroy(&attr);
    if (rc) return false;
    pthread_detach(thread);
    return true;
}

void qt_boot_resize(int width, int height, double density) {
    SetMetrics set = (SetMetrics)jni_find_native(QT_NATIVE, "setDisplayMetrics");
    g_cfg.width = width;
    g_cfg.height = height;
    g_cfg.density = density;
    const double dpi = 160.0 * density;
    if (set) set(jni_get_env(), g_class, width, height, width, height, dpi, dpi, density, density);
}

void qt_boot_pump(void) {
    SetSurface set = (SetSurface)jni_find_native(QT_NATIVE, "setSurface");
    for (int i = 0; i < MAX_SURFACES; i++) {
        pthread_mutex_lock(&g_lock);
        const bool todo = g_surfaces[i].used && g_surfaces[i].pending;
        g_surfaces[i].pending = false;
        pthread_mutex_unlock(&g_lock);
        if (!todo || !set) continue;
        if (!window_add_raster(g_surfaces[i].object, g_surfaces[i].w, g_surfaces[i].h)) continue;
        shim_log("[qt] setSurface %d\n", g_surfaces[i].id);
        set(jni_get_env(), g_class, g_surfaces[i].id, g_surfaces[i].object, g_surfaces[i].w, g_surfaces[i].h);
        g_wake = true;
    }
    // once at the start, and again for every new surface: the application is active, draw it
    Plain update = (Plain)jni_find_native(QT_NATIVE, "updateWindow");
    if (g_wake && update) {
        g_wake = false;
        IntArg state = (IntArg)jni_find_native(QT_NATIVE, "updateApplicationState");
        if (state) state(jni_get_env(), g_class, 4 /* Qt::ApplicationActive */);
        update(jni_get_env(), g_class);
    }
}

void *qt_boot_surface(int *width, int *height) {
    void *found = NULL;
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < MAX_SURFACES && !found; i++)
        if (g_surfaces[i].used && !g_surfaces[i].pending) {
            found = g_surfaces[i].object;
            if (width) *width = g_surfaces[i].w;
            if (height) *height = g_surfaces[i].h;
        }
    pthread_mutex_unlock(&g_lock);
    return found;
}

void qt_boot_mouse(int phase, int x, int y) {
    Mouse fn = (Mouse)jni_find_native(QT_NATIVE, phase == 0 ? "mouseDown" : phase == 1 ? "mouseMove" : "mouseUp");
    int id = -1;
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < MAX_SURFACES && id < 0; i++)
        if (g_surfaces[i].used) id = g_surfaces[i].id;
    pthread_mutex_unlock(&g_lock);
    if (fn && id >= 0) fn(jni_get_env(), g_class, id, x, y);
}

void qt_boot_key(int keycode, int unicode, bool down) {
    Key fn = (Key)jni_find_native(QT_NATIVE, down ? "keyDown" : "keyUp");
    if (fn) fn(jni_get_env(), g_class, keycode, unicode, 0, JNI_FALSE);
}

bool qt_boot_take_keyboard_request(unsigned *hints) {
    const bool wanted = g_keyboard_wanted;
    *hints = g_keyboard_hints;
    g_keyboard_wanted = false;
    return wanted;
}

// Text fields are reached the way Android's keyboards reach them, through QtNativeInputConnection.
#define INPUT "org/qtproject/qt5/android/QtNativeInputConnection"
static jobject input_connection(void) {
    static jobject connection;
    if (!connection) connection = jni_new_object(INPUT);
    return connection;
}

void qt_boot_get_text(char *utf8, size_t size) {
    typedef jstring (*Get)(JNIEnv *, jobject, jint length, jint flags);
    static const char *const parts[] = { "getTextBeforeCursor", "getTextAfterCursor" };
    size_t used = 0;
    utf8[0] = 0;
    for (int i = 0; i < 2; i++) {
        Get get = (Get)jni_find_native(INPUT, parts[i]);
        const char *text = get ? jni_string(get(jni_get_env(), input_connection(), (jint)size, 0)) : NULL;
        if (text && used < size) used += (size_t)snprintf(utf8 + used, size - used, "%s", text);
    }
}

void qt_boot_set_text(const char *utf8) {
    typedef jboolean (*SelectAll)(JNIEnv *, jobject);
    typedef jboolean (*Commit)(JNIEnv *, jobject, jstring, jint);
    SelectAll select_all = (SelectAll)jni_find_native(INPUT, "selectAll");
    Commit commit = (Commit)jni_find_native(INPUT, "commitText");
    if (!select_all || !commit) return;
    JNIEnv *env = jni_get_env();
    select_all(env, input_connection());
    commit(env, input_connection(), (*env)->NewStringUTF(env, utf8), 1); // replaces the selection
}

const char *qt_boot_take_url(void) {
    pthread_mutex_lock(&g_lock);
    memcpy(g_url_taken, g_url, sizeof g_url);
    g_url[0] = 0;
    pthread_mutex_unlock(&g_lock);
    return g_url_taken[0] ? g_url_taken : NULL;
}
