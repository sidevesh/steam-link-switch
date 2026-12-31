// Linux stand-ins for Android, enough to run Valve's menu libraries under qemu-aarch64.
// Where glibc and bionic agree, guests get glibc directly; the rest is translated here.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <netdb.h>
#include <pthread.h>
#include <pwd.h>
#include <semaphore.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/ioctl.h>
#include <sys/socket.h>

#include "app/menu_watch.h"
#include "live.h"
#include "shim/guest_abi.h"
#include "loader/elfload.h"
#include "media/window.h"
#include "qt/qt_stubs.h"
#include "shim/path_map.h"
#include "shim/shim.h"
#include "shim/shim_jni.h"

// Guest code reads its stack canary at TPIDR_EL0+0x28. glibc owns that register here, so reserve the
// start of the executable's TLS block, which keeps those bytes constant on every thread.
__thread __attribute__((tls_model("local-exec"), section(".tdata"))) char guest_tls_pad[512] = { 1 };

ElfLoader *g_shim_loader;
static pthread_mutex_t g_log_lock = PTHREAD_MUTEX_INITIALIZER;

void shim_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    pthread_mutex_lock(&g_log_lock);
    vfprintf(stderr, fmt, ap);
    fflush(stderr);
    pthread_mutex_unlock(&g_log_lock);
    va_end(ap);
}
void shim_fatal(const char *msg) {
    shim_log("FATAL: %s\n", msg);
    _exit(3);
}

int shim_is_system_lib(const char *n) {
    static const char *const sys[] = { "libc.so", "libm.so", "libdl.so", "liblog.so", "libandroid.so", "libz.so",
        "libmediandk.so", "libGLESv1_CM.so", "libGLESv2.so", "libEGL.so", "libOpenMAXAL.so", "libOpenSLES.so",
        "libstdc++.so", "libSDL3.so", "libjnigraphics.so", NULL }; // Valve's SDL add-on libraries are loaded, as on the Switch
    for (int i = 0; sys[i]; i++)
        if (!strcmp(n, sys[i])) return 1;
    return 0;
}

// ---- unresolved imports: name them when called
extern char unresolved_stub_table[];
static char g_unres[1024][64];
static int g_nunres;
void *shim_make_unresolved(const char *name) {
    for (int i = 0; i < g_nunres; i++)
        if (!strcmp(g_unres[i], name)) return unresolved_stub_table + i * 8;
    const int i = g_nunres < 1024 ? g_nunres++ : 1023;
    snprintf(g_unres[i], 64, "%s", name);
    return unresolved_stub_table + i * 8;
}
void shim_unresolved_hit(unsigned i) {
    shim_log("FATAL: guest called unresolved import '%s'\n", i < 1024 ? g_unres[i] : "?");
    _exit(4);
}

// ---- pthreads: bionic's objects are smaller than glibc's, so they hold a pointer to the real one
static pthread_mutex_t g_make = PTHREAD_MUTEX_INITIALIZER;

// bionic's objects are only 4-byte aligned; the pointer goes in the first aligned word inside them
static uintptr_t *slot(void *g) { return (uintptr_t *)(((uintptr_t)g + 7) & ~(uintptr_t)7); }

static pthread_mutex_t *mutex_of(void *g) {
    uintptr_t v = __atomic_load_n(slot(g), __ATOMIC_ACQUIRE);
    if (v > 0x10000) return (pthread_mutex_t *)v;
    pthread_mutex_lock(&g_make);
    v = __atomic_load_n(slot(g), __ATOMIC_ACQUIRE);
    if (v <= 0x10000) {
        pthread_mutexattr_t a;
        pthread_mutexattr_init(&a);
        if ((*(uint32_t *)g & 0xc000) == 0x4000) pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE); // static initialisers
        pthread_mutex_t *m = malloc(sizeof *m);
        pthread_mutex_init(m, &a);
        __atomic_store_n(slot(g), (uintptr_t)m, __ATOMIC_RELEASE);
        v = (uintptr_t)m;
    }
    pthread_mutex_unlock(&g_make);
    return (pthread_mutex_t *)v;
}
static int h_mutex_init(void *g, const long *attr) {
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    if (attr) pthread_mutexattr_settype(&a, (*attr & 3) == 1 ? PTHREAD_MUTEX_RECURSIVE : (*attr & 3) == 2 ? PTHREAD_MUTEX_ERRORCHECK : PTHREAD_MUTEX_NORMAL);
    pthread_mutex_t *m = malloc(sizeof *m);
    pthread_mutex_init(m, &a);
    *(uint32_t *)g = 0;
    *(pthread_mutex_t **)slot(g) = m;
    return 0;
}
static int h_mutex_destroy(void *g) { (void)g; return 0; }
static int h_mutex_lock(void *g) { return pthread_mutex_lock(mutex_of(g)); }
static int h_mutex_trylock(void *g) { return pthread_mutex_trylock(mutex_of(g)); }
static int h_mutex_unlock(void *g) { return pthread_mutex_unlock(mutex_of(g)); }
static int h_mutex_timedlock(void *g, const struct timespec *t) { return pthread_mutex_timedlock(mutex_of(g), t); }
static int h_mutexattr_init(long *a) { *a = 0; return 0; }
static int h_mutexattr_destroy(long *a) { (void)a; return 0; }
static int h_mutexattr_settype(long *a, int t) { *a = t; return 0; }

typedef struct { pthread_cond_t c; clockid_t clock; } Cond;
static Cond *cond_new(clockid_t clock) {
    Cond *c = malloc(sizeof *c);
    pthread_condattr_t a;
    pthread_condattr_init(&a);
    pthread_condattr_setclock(&a, clock);
    pthread_cond_init(&c->c, &a);
    c->clock = clock;
    return c;
}
static Cond *cond_of(void *g) {
    Cond *c = __atomic_load_n((Cond **)slot(g), __ATOMIC_ACQUIRE);
    if (c) return c;
    pthread_mutex_lock(&g_make);
    c = *(Cond **)slot(g);
    if (!c) { c = cond_new(CLOCK_REALTIME); __atomic_store_n((Cond **)slot(g), c, __ATOMIC_RELEASE); }
    pthread_mutex_unlock(&g_make);
    return c;
}
static int h_cond_init(void *g, const long *attr) { *(Cond **)slot(g) = cond_new(attr ? (clockid_t)*attr : CLOCK_REALTIME); return 0; }
static int h_cond_destroy(void *g) { (void)g; return 0; }
static int h_cond_signal(void *g) { return pthread_cond_signal(&cond_of(g)->c); }
static int h_cond_broadcast(void *g) { return pthread_cond_broadcast(&cond_of(g)->c); }
static int h_cond_wait(void *g, void *m) { return pthread_cond_wait(&cond_of(g)->c, mutex_of(m)); }
static int h_cond_timedwait(void *g, void *m, const struct timespec *t) { return pthread_cond_timedwait(&cond_of(g)->c, mutex_of(m), t); }
static int h_cond_timedwait_rel(void *g, void *m, const struct timespec *rel) {
    Cond *c = cond_of(g);
    struct timespec t;
    clock_gettime(c->clock, &t);
    t.tv_sec += rel->tv_sec;
    t.tv_nsec += rel->tv_nsec;
    if (t.tv_nsec >= 1000000000L) { t.tv_sec++; t.tv_nsec -= 1000000000L; }
    return pthread_cond_timedwait(&c->c, mutex_of(m), &t);
}
static int h_condattr_init(long *a) { *a = CLOCK_REALTIME; return 0; }
static int h_condattr_destroy(long *a) { (void)a; return 0; }
static int h_condattr_setclock(long *a, int clock) { *a = clock; return 0; }

static pthread_rwlock_t *rw_of(void *g) {
    pthread_rwlock_t *r = __atomic_load_n((pthread_rwlock_t **)slot(g), __ATOMIC_ACQUIRE);
    if (r) return r;
    pthread_mutex_lock(&g_make);
    r = *(pthread_rwlock_t **)slot(g);
    if (!r) { r = malloc(sizeof *r); pthread_rwlock_init(r, NULL); __atomic_store_n((pthread_rwlock_t **)slot(g), r, __ATOMIC_RELEASE); }
    pthread_mutex_unlock(&g_make);
    return r;
}
static int h_rw_init(void *g, const void *a) { (void)a; *slot(g) = 0; rw_of(g); return 0; }
static int h_rw_destroy(void *g) { (void)g; return 0; }
static int h_rw_rdlock(void *g) { return pthread_rwlock_rdlock(rw_of(g)); }
static int h_rw_wrlock(void *g) { return pthread_rwlock_wrlock(rw_of(g)); }
static int h_rw_unlock(void *g) { return pthread_rwlock_unlock(rw_of(g)); }
static int h_rw_tryrdlock(void *g) { return pthread_rwlock_tryrdlock(rw_of(g)); }
static int h_rw_trywrlock(void *g) { return pthread_rwlock_trywrlock(rw_of(g)); }

typedef struct { uint32_t flags; void *stack; size_t stack_size, guard; int32_t policy, priority; char reserved[16]; } BAttr;
static int h_attr_init(BAttr *a) { memset(a, 0, sizeof *a); a->stack_size = 1 << 20; a->guard = 4096; return 0; }
static int h_attr_destroy(BAttr *a) { (void)a; return 0; }
static int h_attr_setstacksize(BAttr *a, size_t n) { a->stack_size = n; return 0; }
static int h_attr_getstacksize(const BAttr *a, size_t *n) { *n = a->stack_size; return 0; }
static int h_attr_getstack(const BAttr *a, void **s, size_t *n) { *s = a->stack; *n = a->stack_size; return 0; }
static int h_attr_setdetachstate(BAttr *a, int d) { if (d) a->flags |= 1; else a->flags &= ~1u; return 0; }
static int h_attr_setint(BAttr *a, int v) { (void)a; (void)v; return 0; }
static int h_attr_setschedparam(BAttr *a, const void *p) { (void)a; (void)p; return 0; }
static int h_attr_getschedparam(const BAttr *a, int *p) { (void)a; *p = 0; return 0; }
static int h_attr_getschedpolicy(const BAttr *a, int *p) { (void)a; *p = 0; return 0; }
static int h_getattr_np(pthread_t t, BAttr *out) {
    pthread_attr_t a;
    h_attr_init(out);
    const int rc = pthread_getattr_np(t, &a);
    if (!rc) { pthread_attr_getstack(&a, &out->stack, &out->stack_size); pthread_attr_destroy(&a); }
    return rc;
}
static int h_create(pthread_t *t, const BAttr *b, void *(*fn)(void *), void *arg) {
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, b && b->stack_size > (4u << 20) ? b->stack_size : (4u << 20));
    if (b && (b->flags & 1)) pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    const int rc = pthread_create(t, &a, fn, arg);
    pthread_attr_destroy(&a);
    return rc;
}
static int h_setschedparam(pthread_t t, int p, const void *s) { (void)t; (void)p; (void)s; return 0; }
static int h_getschedparam(pthread_t t, int *p, int *s) { (void)t; *p = 0; *s = 0; return 0; }

static sem_t *sem_of(void *g) { return *(sem_t **)slot(g); }
static int h_sem_init(void *g, int shared, unsigned v) { sem_t *s = malloc(sizeof *s); sem_init(s, shared, v); *(sem_t **)slot(g) = s; return 0; }
static int h_sem_destroy(void *g) { (void)g; return 0; }
static int h_sem_post(void *g) { return sem_post(sem_of(g)); }
static int h_sem_wait(void *g) { return sem_wait(sem_of(g)); }
static int h_sem_trywait(void *g) { return sem_trywait(sem_of(g)); }
static int h_sem_timedwait(void *g, const struct timespec *t) { return sem_timedwait(sem_of(g), t); }
static int h_sem_getvalue(void *g, int *v) { return sem_getvalue(sem_of(g), v); }

typedef struct Cleanup { struct Cleanup *prev; void (*fn)(void *); void *arg; } Cleanup;
static void h_cleanup_push(Cleanup *c, void (*fn)(void *), void *arg) { c->prev = NULL; c->fn = fn; c->arg = arg; }
static void h_cleanup_pop(Cleanup *c, int run) { if (run && c->fn) c->fn(c->arg); }

// ---- stdio: bionic's stdin/stdout/stderr are &__sF[0..2]
static char g_sF[3 * 152];
static FILE *F(void *f) {
    if (f >= (void *)g_sF && f < (void *)(g_sF + sizeof g_sF)) {
        const int i = (int)(((char *)f - g_sF) / 152);
        return i == 0 ? stdin : i == 1 ? stdout : stderr;
    }
    return f;
}
static int h_vfprintf(void *f, const char *fmt, va_list ap) { return vfprintf(F(f), fmt, ap); }
static int h_fprintf(void *f, const char *fmt, ...) { va_list ap; va_start(ap, fmt); int r = vfprintf(F(f), fmt, ap); va_end(ap); return r; }
static int h_fputs(const char *s, void *f) { return fputs(s, F(f)); }
static int h_fputc(int c, void *f) { return fputc(c, F(f)); }
static size_t h_fwrite(const void *p, size_t a, size_t b, void *f) { return fwrite(p, a, b, F(f)); }
static int h_fflush(void *f) { return fflush(f ? F(f) : NULL); }
static int h_fileno(void *f) { return fileno(F(f)); }
static int h_ferror(void *f) { return ferror(F(f)); }
static int h_setvbuf(void *f, char *b, int m, size_t n) { return setvbuf(F(f), b, m, n); }

// ---- things with different layouts or meanings
static int *host_errno(void) { return &errno; }
static long h_sysconf(int name) {
    switch (name) {
    case 0x27: case 0x28: return 4096;
    case 0x60: case 0x61: return 4;
    case 0x62: return 0x80000;
    case 2: return 100;
    case 0x47: case 0x46: return 4096; // getpw/getgr buffer sizes
    default: return 1024;
    }
}
static int h_sigaction(int s, const void *a, void *old) { (void)s; (void)a; if (old) memset(old, 0, 32); return 0; }
static int h_sigsetop(uint64_t *s) { if (s) *s = 0; return 0; }
static int h_sigaddset(uint64_t *s, int n) { if (s && n > 0 && n <= 64) *s |= 1ull << (n - 1); return 0; }
static int h_zero(void) { return 0; }
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
// The same redirection the Switch shim applies.
#define MAPPED(p) ({ static __thread char _m[PATH_MAP_MAX]; path_map((p), _m); })
static int h_stat(const char *p, struct stat *s) { return stat(MAPPED(p), s); }
static int h_lstat(const char *p, struct stat *s) { return lstat(MAPPED(p), s); }
static int h_access(const char *p, int m) { return access(MAPPED(p), m); }
static FILE *h_fopen(const char *p, const char *m) { return fopen(MAPPED(p), m); }
static DIR *h_opendir(const char *p) { return opendir(MAPPED(p)); }
static int h_open(const char *p, int fl, ...) {
    va_list ap;
    va_start(ap, fl);
    const int mode = va_arg(ap, int);
    va_end(ap);
    return open(MAPPED(p), fl, mode);
}
// Network calls are logged: they show what PC discovery needs from the Switch shim.
static int h_ioctl(int fd, unsigned long req, void *arg) {
    const int r = ioctl(fd, req, arg);
    shim_log("[net] ioctl 0x%lx -> %d\n", req, r);
    return r;
}
static ssize_t h_sendto(int fd, const void *p, size_t n, int fl, const struct sockaddr *a, socklen_t al) {
    const ssize_t r = sendto(fd, p, n, fl, a, al);
    if (a && a->sa_family == AF_INET) {
        const struct sockaddr_in *in = (const struct sockaddr_in *)a;
        shim_log("[net] sendto %s:%d, %zu bytes -> %zd\n", inet_ntoa(in->sin_addr), ntohs(in->sin_port), n, r);
    }
    return r;
}
static void h_fd_set_chk(int fd, uint64_t *set, size_t size) { (void)size; if (fd >= 0 && fd < 1024) set[fd / 64] |= 1ull << (fd % 64); }
bool live_poll_event(void *event);
bool live_render_present(void *renderer);
void live_pump_events(void);
void *live_create_window(uint32_t properties);
const char *live_renderer_name(void *renderer);
static void *h_null(void) { return NULL; }
static int h_minus1(void) { return -1; }

// Only numeric addresses resolve, so nothing can reach the internet. The result is handed over in bionic's
// layout, as shim_net.c does.
static int h_getaddrinfo(const char *node, const char *service, const LAddrinfo *hints, LAddrinfo **out) {
    struct addrinfo h = { .ai_flags = AI_NUMERICHOST, .ai_family = AF_INET }, *found = NULL, *p;
    if (hints) {
        h.ai_socktype = hints->ai_socktype;
        h.ai_protocol = hints->ai_protocol;
        if (hints->ai_flags & B_AI_PASSIVE) h.ai_flags |= AI_PASSIVE;
    }
    if (getaddrinfo(node, service, &h, &found)) return B_EAI_NONAME;
    LAddrinfo *head = NULL, **tail = &head;
    for (p = found; p; p = p->ai_next) {
        LAddrinfo *n = calloc(1, sizeof *n + p->ai_addrlen);
        n->ai_family = p->ai_family; n->ai_socktype = p->ai_socktype; n->ai_protocol = p->ai_protocol;
        n->ai_addrlen = p->ai_addrlen;
        n->ai_addr = n + 1;
        memcpy(n->ai_addr, p->ai_addr, p->ai_addrlen);
        *tail = n;
        tail = &n->ai_next;
    }
    freeaddrinfo(found);
    *out = head;
    return head ? 0 : B_EAI_NONAME;
}
static void h_freeaddrinfo(LAddrinfo *a) { while (a) { LAddrinfo *n = a->ai_next; free(a); a = n; } }
static int h_getnameinfo(const struct sockaddr *a, socklen_t al, char *host, socklen_t hl, char *serv, socklen_t sl, int flags) {
    (void)flags;
    return getnameinfo(a, al, host, hl, serv, sl, NI_NUMERICHOST | NI_NUMERICSERV) ? B_EAI_NONAME : 0;
}
// The Switch has only IPv4 (and our local pairs): no netlink, which Valve uses to list interfaces.
static int h_socket(int domain, int type, int protocol) {
    if (domain != AF_INET && domain != AF_UNIX) { errno = EAFNOSUPPORT; return -1; }
    return socket(domain, type, protocol);
}
static int h_gethostname(char *name, size_t len) { snprintf(name, len, "nintendo-switch"); return 0; }
typedef struct { char *name, *passwd; unsigned uid, gid; char *dir, *shell; } BPasswd;
static int h_getpwuid_r(unsigned uid, BPasswd *p, char *buf, size_t n, BPasswd **out) {
    (void)uid; (void)buf; (void)n;
    *p = (BPasswd){ "user", "", 1000, 1000, getenv("HOME") ? getenv("HOME") : "/tmp", "/bin/sh" };
    *out = p;
    return 0;
}
// Model and maker come from the app's own answer; NICKNAME=<name> stands in for the console nickname.
extern const ShimSym g_shim_android[];
extern const size_t g_shim_android_count;
extern void shim_set_device_name(const char *name);
static int h_prop_get(const char *name, char *v) {
    static int (*real)(const char *, char *);
    if (!real) {
        for (size_t i = 0; i < g_shim_android_count; i++) if (!strcmp(g_shim_android[i].name, "__system_property_get")) real = g_shim_android[i].addr;
        if (getenv("NICKNAME")) shim_set_device_name(getenv("NICKNAME"));
    }
    if (!strcmp(name, "ro.build.version.sdk")) { strcpy(v, "28"); return 2; }
    return real(name, v);
}
static int h_log_print(int prio, const char *tag, const char *fmt, ...) {
    char msg[2048];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    shim_log("[android %d/%s] %s\n", prio, tag ? tag : "?", msg);
    return 1;
}
static int h_log_write(int prio, const char *tag, const char *text) { return h_log_print(prio, tag, "%s", text); }
static void h_assert2(const char *file, int line, const char *fn, const char *expr) {
    shim_log("FATAL: assertion %s:%d %s: %s\n", file, line, fn, expr);
    _exit(5);
}
static void h_abort_message(const char *m) { shim_log("abort message: %s\n", m ? m : ""); }
static size_t h_strlen_chk(const char *s, size_t n) { (void)n; return strlen(s); }
static char *h_strchr_chk(const char *s, int c, size_t n) { (void)n; return strchr(s, c); }
static char *h_strncpy_chk2(char *d, const char *s, size_t n, size_t a, size_t b) { (void)a; (void)b; return strncpy(d, s, n); }

// ---- SDL: the PC's own SDL3 serves the menus; only what is particular to Android is answered here
static const char *sdl_platform(void) { return "Android"; }
static const char *sdl_storage(void) { return getenv("HOME"); }
static char *sdl_pref_path(const char *org, const char *app) {
    (void)org; (void)app;
    char *p = NULL;
    if (asprintf(&p, "%s/", getenv("HOME")) < 0) return NULL;
    return p;
}
static void *sdl_env(void) { return jni_get_env(); }
static int sdl_sdk(void) { return 28; }

extern char shim_setjmp[], shim_longjmp[]; // shim_asm.s: bionic's jmp_buf is smaller than glibc's

static const struct { const char *name; void *fn; } k_over[] = {
#define O(n, f) { n, (void *)(f) }
    O("pthread_mutex_init", h_mutex_init), O("pthread_mutex_destroy", h_mutex_destroy), O("pthread_mutex_lock", h_mutex_lock),
    O("pthread_mutex_trylock", h_mutex_trylock), O("pthread_mutex_unlock", h_mutex_unlock), O("pthread_mutex_timedlock", h_mutex_timedlock),
    O("pthread_mutexattr_init", h_mutexattr_init), O("pthread_mutexattr_destroy", h_mutexattr_destroy), O("pthread_mutexattr_settype", h_mutexattr_settype),
    O("pthread_cond_init", h_cond_init), O("pthread_cond_destroy", h_cond_destroy), O("pthread_cond_signal", h_cond_signal),
    O("pthread_cond_broadcast", h_cond_broadcast), O("pthread_cond_wait", h_cond_wait), O("pthread_cond_timedwait", h_cond_timedwait),
    O("__pthread_cond_timedwait_relative", h_cond_timedwait_rel), O("pthread_cond_timedwait_relative_np", h_cond_timedwait_rel),
    O("pthread_condattr_init", h_condattr_init), O("pthread_condattr_destroy", h_condattr_destroy), O("pthread_condattr_setclock", h_condattr_setclock),
    O("pthread_rwlock_init", h_rw_init), O("pthread_rwlock_destroy", h_rw_destroy), O("pthread_rwlock_rdlock", h_rw_rdlock),
    O("pthread_rwlock_wrlock", h_rw_wrlock), O("pthread_rwlock_unlock", h_rw_unlock), O("pthread_rwlock_tryrdlock", h_rw_tryrdlock),
    O("pthread_rwlock_trywrlock", h_rw_trywrlock),
    O("pthread_attr_init", h_attr_init), O("pthread_attr_destroy", h_attr_destroy), O("pthread_attr_setstacksize", h_attr_setstacksize),
    O("pthread_attr_getstacksize", h_attr_getstacksize), O("pthread_attr_getstack", h_attr_getstack), O("pthread_attr_setdetachstate", h_attr_setdetachstate),
    O("pthread_attr_setschedpolicy", h_attr_setint), O("pthread_attr_setinheritsched", h_attr_setint), O("pthread_attr_setschedparam", h_attr_setschedparam),
    O("pthread_attr_getschedparam", h_attr_getschedparam), O("pthread_attr_getschedpolicy", h_attr_getschedpolicy),
    O("pthread_getattr_np", h_getattr_np), O("pthread_create", h_create), O("pthread_setschedparam", h_setschedparam), O("pthread_getschedparam", h_getschedparam),
    O("sem_init", h_sem_init), O("sem_destroy", h_sem_destroy), O("sem_post", h_sem_post), O("sem_wait", h_sem_wait),
    O("sem_trywait", h_sem_trywait), O("sem_timedwait", h_sem_timedwait), O("sem_getvalue", h_sem_getvalue),
    O("__pthread_cleanup_push", h_cleanup_push), O("__pthread_cleanup_pop", h_cleanup_pop), O("pthread_atfork", h_zero),
    O("stat", h_stat), O("stat64", h_stat), O("lstat", h_lstat), O("access", h_access), O("fopen", h_fopen), O("opendir", h_opendir),
    O("open", h_open),
    O("pthread_sigmask", h_zero), O("__FD_SET_chk", h_fd_set_chk), O("ioctl", h_ioctl), O("sendto", h_sendto),
    O("setjmp", shim_setjmp), O("_setjmp", shim_setjmp), O("sigsetjmp", shim_setjmp), O("longjmp", shim_longjmp), O("_longjmp", shim_longjmp),
    O("siglongjmp", shim_longjmp),
    O("__sF", g_sF), O("vfprintf", h_vfprintf), O("fprintf", h_fprintf), O("fputs", h_fputs), O("fputc", h_fputc), O("fwrite", h_fwrite),
    O("fflush", h_fflush), O("fileno", h_fileno), O("ferror", h_ferror), O("setvbuf", h_setvbuf),
    O("__errno", host_errno), O("sysconf", h_sysconf), O("sigaction", h_sigaction), O("signal", h_null), O("sigprocmask", h_zero),
    O("sigemptyset", h_sigsetop), O("sigfillset", h_sigsetop), O("sigaddset", h_sigaddset), O("sigdelset", h_zero),
    O("getaddrinfo", h_getaddrinfo), O("freeaddrinfo", h_freeaddrinfo), O("getpwuid_r", h_getpwuid_r), O("getpwuid", h_null),
    O("fork", h_minus1), O("execv", h_minus1), O("execve", h_minus1), O("waitpid", h_minus1), O("kill", h_minus1),
    O("__system_property_get", h_prop_get), O("__android_log_print", h_log_print), O("__android_log_write", h_log_write),
    O("__assert2", h_assert2), O("android_set_abort_message", h_abort_message),
    O("__strlen_chk", h_strlen_chk), O("__strchr_chk", h_strchr_chk), O("__strncpy_chk2", h_strncpy_chk2),
    O("ANativeWindow_fromSurface", ANativeWindow_fromSurface), O("ANativeWindow_acquire", ANativeWindow_acquire),
    O("ANativeWindow_release", ANativeWindow_release), O("ANativeWindow_lock", ANativeWindow_lock),
    O("ANativeWindow_unlockAndPost", ANativeWindow_unlockAndPost),
    O("SDL_GetPlatform", sdl_platform), O("SDL_GetAndroidInternalStoragePath", sdl_storage), O("SDL_GetPrefPath", sdl_pref_path),
    O("SDL_GetAndroidJNIEnv", sdl_env), O("SDL_GetAndroidSDKVersion", sdl_sdk),
    O("SDL_AddEventWatch", menu_watch_add), O("SDL_RemoveEventWatch", menu_watch_remove),
    O("SDL_PollEvent", live_poll_event), O("SDL_PumpEvents", live_pump_events), O("SDL_RenderPresent", live_render_present),
    O("SDL_CreateWindowWithProperties", live_create_window), O("SDL_GetRendererName", live_renderer_name),
    O("gethostname", h_gethostname), O("socket", h_socket), O("getnameinfo", h_getnameinfo),
};

void *shim_lookup(const char *name) {
    extern const ShimSym g_shim_dl[];
    extern const size_t g_shim_dl_count;
    for (size_t i = 0; i < g_shim_dl_count; i++)
        if (!strcmp(g_shim_dl[i].name, name)) return g_shim_dl[i].addr;
    for (size_t i = 0; i < sizeof k_over / sizeof k_over[0]; i++)
        if (!strcmp(k_over[i].name, name)) return k_over[i].fn;
    // no graphics driver here: the menus paint in software
    // the app's own tables for the stream: video decoder, video presentation and the small NDK pieces
    const struct { const ShimSym *t; size_t n; } tables[] = {
        { g_shim_sdl, g_shim_sdl_count }, { g_shim_media, g_shim_media_count }, { g_shim_android, g_shim_android_count },
        { g_shim_qt, g_shim_qt_count },
    };
    for (size_t t = 0; t < sizeof tables / sizeof tables[0]; t++)
        for (size_t i = 0; i < tables[t].n; i++)
            if (!strcmp(tables[t].t[i].name, name)) return tables[t].t[i].addr;
    if (qt_stub_gl(name)) return qt_stub_gl(name);
    if (!strncmp(name, "SDL_", 4) && dlsym(RTLD_DEFAULT, name)) return dlsym(RTLD_DEFAULT, name);
    if (!strncmp(name, "SDL_", 4) || !strncmp(name, "AMedia", 6))
        return (void *)h_zero;
    return dlsym(RTLD_DEFAULT, name);
}

// the hang watchdog exists only on the Switch
void watchdog_register(const char *name) { (void)name; }

// the no-op stand-ins (which report their first use) exist only in the Switch build
long shim_noop_hit(unsigned idx, unsigned long lr) { (void)idx; (void)lr; return 0; }

bool g_shim_trace;
// copies of descriptors are only needed on the Switch
int shim_unalias_fd(int fd) { return fd; }
int shim_alias_fd(int fd) { (void)fd; return -1; }
int shim_fd_closing(int fd) { return fd; }
unsigned long g_poll_calls, g_poll_ns; // network timing totals, kept by the Switch build
