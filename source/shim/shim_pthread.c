// pthreads / semaphores for guest code, built on libnx primitives.
//
// bionic's pthread_* structs are a different size from newlib's and use all-zero static
// initialisers, so none of newlib's pthread can be used directly. Guest structs are
// reinterpreted as the small layouts below, which all fit inside bionic's sizes
// (mutex 40 B, cond 48 B, rwlock 56 B, sem 32 B, attr 56 B).
#define _GNU_SOURCE
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <switch.h>

#include "shim.h"
#include "guest_abi.h"

_Static_assert(sizeof(RwLock) <= BIONIC_SIZEOF_RWLOCK, "libnx RwLock must fit bionic pthread_rwlock_t");

#define E_BUSY 16
#define E_DEADLK 35
#define E_TIMEDOUT 110
#define E_INVAL 22
#define E_PERM 1
#define E_SRCH 3

// ------------------------------------------------------------------ time helpers
static uint64_t now_ns(int clk) {
    if (clk == 0) {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        return (uint64_t)ts.tv_sec * 1000000000ull + ts.tv_nsec;
    }
    return armTicksToNs(armGetSystemTick());
}

// ------------------------------------------------------------------ mutex
#define MTX_TYPE(m) (((m)->flags >> 14) & 3) // 0 normal, 1 recursive, 2 errorcheck

static int p_mutexattr_init(int *a) { *a = 0; return 0; }
static int p_mutexattr_destroy(int *a) { (void)a; return 0; }
static int p_mutexattr_settype(int *a, int t) { if (t < 0 || t > 2) return E_INVAL; *a = t; return 0; }
static int p_mutex_init(GMutex *m, const int *attr) {
    memset(m, 0, BIONIC_SIZEOF_MUTEX);
    m->flags = (uint32_t)(attr ? (*attr & 3) : 0) << 14;
    return 0;
}
static int p_mutex_destroy(GMutex *m) { (void)m; return 0; }
static int p_mutex_lock(GMutex *m) {
    uint32_t me = threadGetCurHandle();
    switch (MTX_TYPE(m)) {
    case 1:
        if (m->owner == me) { m->count++; return 0; }
        mutexLock(&m->lock); m->owner = me; m->count = 1; return 0;
    case 2:
        if (m->owner == me) return E_DEADLK;
        mutexLock(&m->lock); m->owner = me; return 0;
    default:
        mutexLock(&m->lock); m->owner = me; return 0;
    }
}
static int p_mutex_trylock(GMutex *m) {
    uint32_t me = threadGetCurHandle();
    if (MTX_TYPE(m) == 1 && m->owner == me) { m->count++; return 0; }
    if (!mutexTryLock(&m->lock)) return E_BUSY;
    m->owner = me; m->count = 1;
    return 0;
}
static int p_mutex_unlock(GMutex *m) {
    uint32_t me = threadGetCurHandle();
    if (MTX_TYPE(m) == 1) {
        if (m->owner != me) return E_PERM;
        if (--m->count) return 0;
    } else if (MTX_TYPE(m) == 2 && m->owner != me) return E_PERM;
    m->owner = 0;
    mutexUnlock(&m->lock);
    return 0;
}

// ------------------------------------------------------------------ condvar
static int p_condattr_init(int *a) { *a = 0; return 0; }
static int p_condattr_destroy(int *a) { (void)a; return 0; }
static int p_condattr_setclock(int *a, int clk) { *a = clk; return 0; }
static int p_cond_init(GCond *c, const int *attr) { memset(c, 0, BIONIC_SIZEOF_COND); c->clock = attr ? (uint32_t)*attr : 0; return 0; }
static int p_cond_destroy(GCond *c) { (void)c; return 0; }
static int p_cond_signal(GCond *c) { condvarWakeOne(&c->cv); return 0; }
static int p_cond_broadcast(GCond *c) { condvarWakeAll(&c->cv); return 0; }
// A wait that nobody ends is how a start-up hangs; say so in the log, with who is waiting.
#define STUCK_NS 10000000000ull
static void log_stuck(const char *what, void *caller) {
    static int reported;
    if (reported >= 12) return;
    reported++;
    char w[96];
    shim_where((uint64_t)caller, w, sizeof w);
    shim_log("[wait] still waiting after 10 s: %s, called from %s\n", what, w);
}
static int p_cond_wait(GCond *c, GMutex *m) {
    uint32_t me = m->owner, cnt = m->count;
    m->owner = 0;
    void *caller = __builtin_return_address(0);
    for (bool logged = false; R_FAILED(condvarWaitTimeout(&c->cv, &m->lock, STUCK_NS)); ) {
        if (!logged) { logged = true; log_stuck("pthread_cond_wait", caller); }
    }
    m->owner = me ? threadGetCurHandle() : 0;
    m->count = cnt;
    return 0;
}
static int wait_rel(GCond *c, GMutex *m, uint64_t rel_ns) {
    uint32_t cnt = m->count;
    m->owner = 0;
    Result rc = condvarWaitTimeout(&c->cv, &m->lock, rel_ns);
    m->owner = threadGetCurHandle();
    m->count = cnt;
    return R_FAILED(rc) ? E_TIMEDOUT : 0;
}
static int p_cond_timedwait(GCond *c, GMutex *m, const struct timespec *abs) {
    uint64_t t = (uint64_t)abs->tv_sec * 1000000000ull + abs->tv_nsec, n = now_ns(c->clock);
    return wait_rel(c, m, t > n ? t - n : 0);
}
static int p_cond_timedwait_relative(GCond *c, GMutex *m, const struct timespec *rel) {
    return wait_rel(c, m, (uint64_t)rel->tv_sec * 1000000000ull + rel->tv_nsec);
}

// ------------------------------------------------------------------ rwlock
static int p_rwlock_init(RwLock *r, const void *a) { (void)a; memset(r, 0, BIONIC_SIZEOF_RWLOCK); rwlockInit(r); return 0; }
static int p_rwlock_destroy(RwLock *r) { (void)r; return 0; }
static int p_rwlock_rdlock(RwLock *r) { rwlockReadLock(r); return 0; }
static int p_rwlock_wrlock(RwLock *r) { rwlockWriteLock(r); return 0; }
static int p_rwlock_tryrdlock(RwLock *r) { return rwlockTryReadLock(r) ? 0 : E_BUSY; }
static int p_rwlock_trywrlock(RwLock *r) { return rwlockTryWriteLock(r) ? 0 : E_BUSY; }
static int p_rwlock_unlock(RwLock *r) {
    if (rwlockIsWriteLockHeldByCurrentThread(r)) rwlockWriteUnlock(r); else rwlockReadUnlock(r);
    return 0;
}

// ------------------------------------------------------------------ keys / once
#define MAX_KEYS 128
static void (*g_key_dtor[MAX_KEYS])(void *);
static uint8_t g_key_used[MAX_KEYS];
static Mutex g_key_mtx;
static __thread void *t_vals[MAX_KEYS];

static int p_key_create(unsigned *key, void (*dtor)(void *)) {
    mutexLock(&g_key_mtx);
    for (unsigned i = 0; i < MAX_KEYS; i++)
        if (!g_key_used[i]) { g_key_used[i] = 1; g_key_dtor[i] = dtor; *key = i; mutexUnlock(&g_key_mtx); return 0; }
    mutexUnlock(&g_key_mtx);
    return 11; // EAGAIN
}
static int p_key_delete(unsigned key) { if (key >= MAX_KEYS) return E_INVAL; g_key_used[key] = 0; g_key_dtor[key] = NULL; return 0; }
static void *p_getspecific(unsigned key) { return key < MAX_KEYS ? t_vals[key] : NULL; }
static int p_setspecific(unsigned key, const void *v) { if (key >= MAX_KEYS) return E_INVAL; t_vals[key] = (void *)v; return 0; }

static Mutex g_once_mtx;
static int p_once(volatile int *once, void (*fn)(void)) {
    mutexLock(&g_once_mtx);
    if (*once == 0) {
        *once = 1;
        mutexUnlock(&g_once_mtx);
        fn();
        mutexLock(&g_once_mtx);
        *once = 2;
    } else {
        while (*once != 2) { mutexUnlock(&g_once_mtx); svcSleepThread(1000000); mutexLock(&g_once_mtx); }
    }
    mutexUnlock(&g_once_mtx);
    return 0;
}

// ------------------------------------------------------------------ threads
typedef struct ThreadAtExit { void (*fn)(void *); void *arg; struct ThreadAtExit *next; } ThreadAtExit;
typedef struct GThread {
    Thread t;
    void *(*fn)(void *);
    void *arg, *ret;
    int detached, started;
    uint32_t tid;
    ThreadAtExit *atexit_list;
    struct GThread *next; // in g_finished
} GThread;
static GThread *g_finished; // threads that have returned and still hold their stack and handle
static Mutex g_finished_mtx;
static __thread GThread *t_self;

static int p_attr_init(GAttr *a) { memset(a, 0, BIONIC_SIZEOF_ATTR); a->stack_size = 1 << 20; return 0; }
static int p_attr_destroy(GAttr *a) { (void)a; return 0; }
static int p_attr_setdetachstate(GAttr *a, int s) { if (s) a->flags |= 1; else a->flags &= ~1u; return 0; }
static int p_attr_setstacksize(GAttr *a, size_t s) { a->stack_size = s; return 0; }

static void run_thread_exit(GThread *g) {
    for (int pass = 0; pass < 4; pass++) {
        int ran = 0;
        for (unsigned i = 0; i < MAX_KEYS; i++) {
            void *v = t_vals[i];
            if (v && g_key_used[i] && g_key_dtor[i]) { t_vals[i] = NULL; g_key_dtor[i](v); ran = 1; }
        }
        while (g->atexit_list) { ThreadAtExit *a = g->atexit_list; g->atexit_list = a->next; a->fn(a->arg); free(a); ran = 1; }
        if (!ran) break;
    }
}
// Android shares the processor between threads by itself. Horizon only time-slices at priority 59,
// and keeps a thread on one core unless it is told that it may use the others.
#define PREEMPTIVE_PRIORITY 0x3B
static void use_all_cores(void) {
    static uint32_t next;
    u64 mask = 0;
    if (R_FAILED(svcGetInfo(&mask, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0)) || !(mask & 0xf)) return;
    int cores[4], n = 0;
    for (int c = 0; c < 4; c++)
        if (mask & (1u << c)) cores[n++] = c;
    svcSetThreadCoreMask(CUR_THREAD_HANDLE, cores[__atomic_fetch_add(&next, 1, __ATOMIC_RELAXED) % n], (u32)mask & 0xf);
}
static void thread_entry(void *p) {
    GThread *g = p;
    use_all_cores();
    guest_thread_init();
    t_self = g;
    g->tid = threadGetCurHandle();
    { char w[24]; snprintf(w, sizeof w, "guest %p", (void *)g->fn); watchdog_register(w); }
    g->ret = g->fn(g->arg);
    watchdog_unregister();
    run_thread_exit(g);
    mutexLock(&g_finished_mtx);
    g->next = g_finished;
    g_finished = g;
    mutexUnlock(&g_finished_mtx);
}
// Takes `want`, or with NULL every detached thread, off the finished list.
static GThread *take_finished(const GThread *want) {
    GThread *taken = NULL;
    mutexLock(&g_finished_mtx);
    for (GThread **pp = &g_finished; *pp;) {
        GThread *g = *pp;
        if (want ? g == want : g->detached) { *pp = g->next; g->next = taken; taken = g; }
        else pp = &g->next;
    }
    mutexUnlock(&g_finished_mtx);
    return taken;
}
static void release_thread(GThread *g) {
    threadWaitForExit(&g->t);
    threadClose(&g->t); // frees the stack as well
    free(g);
}
// Nobody joins a detached thread (Qt starts all of its threads that way), so those that have finished
// are released when the next thread starts.
static void release_detached(void) {
    for (GThread *g = take_finished(NULL), *next; g; g = next) { next = g->next; release_thread(g); }
}
static GThread *self_rec(void) {
    if (!t_self) { t_self = calloc(1, sizeof(GThread)); t_self->tid = threadGetCurHandle(); }
    return t_self;
}
static int p_create(GThread **out, const GAttr *attr, void *(*fn)(void *), void *arg) {
    size_t ss = attr && attr->stack_size ? attr->stack_size : (1 << 20);
    if (ss < 0x10000) ss = 0x10000;
    ss = (ss + 0xfff) & ~0xfffull;
    release_detached();
    GThread *g = calloc(1, sizeof *g);
    if (!g) return 11;
    g->fn = fn; g->arg = arg; g->detached = attr && (attr->flags & 1);
    char w[96];
    shim_where((uint64_t)fn, w, sizeof w);
    shim_log("[thread] start %s, stack %zu KiB\n", w, ss >> 10);
    Result rc = threadCreate(&g->t, thread_entry, g, NULL, ss, PREEMPTIVE_PRIORITY, -2); // libnx owns the stack
    if (R_FAILED(rc)) { shim_log("threadCreate failed 0x%x\n", rc); free(g); return 11; }
    // filled in first: once running, a detached thread may finish and be released at any moment
    g->started = 1;
    *out = g;
    rc = threadStart(&g->t);
    if (R_FAILED(rc)) { shim_log("threadStart failed 0x%x\n", rc); threadClose(&g->t); free(g); return 11; }
    return 0;
}
static int p_join(GThread *g, void **ret) {
    if (!g || !g->started) return E_SRCH;
    threadWaitForExit(&g->t);
    if (ret) *ret = g->ret;
    take_finished(g);
    release_thread(g);
    return 0;
}
static int p_detach(GThread *g) { g->detached = 1; return 0; }
static GThread *p_self(void) { return self_rec(); }
static int p_equal(GThread *a, GThread *b) { return a == b; }
static int p_kill(GThread *t, int sig) { (void)t; (void)sig; return 0; }
static int p_setname(GThread *t, const char *n) { (void)t; (void)n; return 0; }
static int p_getschedparam(GThread *t, int *policy, int *prio) { (void)t; *policy = 0; *prio = 0; return 0; }
static int p_setschedparam(GThread *t, int policy, const int *prio) { (void)t; (void)policy; (void)prio; return 0; }
static int p_atfork(void *a, void *b, void *c) { (void)a; (void)b; (void)c; return 0; }
static int sched_prio(int policy) { (void)policy; return 0; }
static int p_sched_yield(void) { svcSleepThread(0); return 0; }
static int p_cxa_thread_atexit(void (*fn)(void *), void *arg, void *dso) {
    (void)dso;
    GThread *g = self_rec();
    ThreadAtExit *a = malloc(sizeof *a);
    if (!a) return -1;
    a->fn = fn; a->arg = arg; a->next = g->atexit_list; g->atexit_list = a;
    return 0;
}
typedef struct BCleanup { struct BCleanup *prev; void (*routine)(void *); void *arg; } BCleanup;
static void p_cleanup_push(BCleanup *c, void (*routine)(void *), void *arg) { c->prev = NULL; c->routine = routine; c->arg = arg; }
static void p_cleanup_pop(BCleanup *c, int execute) { if (execute && c->routine) c->routine(c->arg); }

// ------------------------------------------------------------------ semaphores
static int s_init(GSem *s, int pshared, unsigned v) { (void)pshared; memset(s, 0, BIONIC_SIZEOF_SEM); s->count = v; return 0; }
static int s_destroy(GSem *s) { (void)s; return 0; }
static int s_wait(GSem *s) {
    void *caller = __builtin_return_address(0);
    bool logged = false;
    mutexLock(&s->m);
    while (s->count == 0)
        if (R_FAILED(condvarWaitTimeout(&s->cv, &s->m, STUCK_NS)) && !logged) { logged = true; log_stuck("sem_wait", caller); }
    s->count--;
    mutexUnlock(&s->m);
    return 0;
}
static int s_trywait(GSem *s) {
    int r = -1;
    mutexLock(&s->m);
    if (s->count) { s->count--; r = 0; }
    mutexUnlock(&s->m);
    if (r) errno = 11; // EAGAIN
    return r;
}
static int s_post(GSem *s) { mutexLock(&s->m); s->count++; condvarWakeOne(&s->cv); mutexUnlock(&s->m); return 0; }
static int s_getvalue(GSem *s, int *v) { *v = (int)s->count; return 0; }
static void *s_open(void) { errno = 38; return (void *)-1; }
static int s_close(void *s) { (void)s; return 0; }

const ShimSym g_shim_pthread[] = {
    SHIM_AS("pthread_mutexattr_init", p_mutexattr_init), SHIM_AS("pthread_mutexattr_destroy", p_mutexattr_destroy),
    SHIM_AS("pthread_mutexattr_settype", p_mutexattr_settype), SHIM_AS("pthread_mutex_init", p_mutex_init),
    SHIM_AS("pthread_mutex_destroy", p_mutex_destroy), SHIM_AS("pthread_mutex_lock", p_mutex_lock),
    SHIM_AS("pthread_mutex_trylock", p_mutex_trylock), SHIM_AS("pthread_mutex_unlock", p_mutex_unlock),
    SHIM_AS("pthread_condattr_init", p_condattr_init), SHIM_AS("pthread_condattr_destroy", p_condattr_destroy),
    SHIM_AS("pthread_condattr_setclock", p_condattr_setclock), SHIM_AS("pthread_cond_init", p_cond_init),
    SHIM_AS("pthread_cond_destroy", p_cond_destroy), SHIM_AS("pthread_cond_signal", p_cond_signal),
    SHIM_AS("pthread_cond_broadcast", p_cond_broadcast), SHIM_AS("pthread_cond_wait", p_cond_wait),
    SHIM_AS("pthread_cond_timedwait", p_cond_timedwait),
    SHIM_AS("__pthread_cond_timedwait_relative", p_cond_timedwait_relative),
    SHIM_AS("pthread_rwlock_init", p_rwlock_init), SHIM_AS("pthread_rwlock_destroy", p_rwlock_destroy),
    SHIM_AS("pthread_rwlock_rdlock", p_rwlock_rdlock), SHIM_AS("pthread_rwlock_wrlock", p_rwlock_wrlock),
    SHIM_AS("pthread_rwlock_tryrdlock", p_rwlock_tryrdlock), SHIM_AS("pthread_rwlock_trywrlock", p_rwlock_trywrlock),
    SHIM_AS("pthread_rwlock_unlock", p_rwlock_unlock),
    SHIM_AS("pthread_key_create", p_key_create), SHIM_AS("pthread_key_delete", p_key_delete),
    SHIM_AS("pthread_getspecific", p_getspecific), SHIM_AS("pthread_setspecific", p_setspecific),
    SHIM_AS("pthread_once", p_once),
    SHIM_AS("pthread_attr_init", p_attr_init), SHIM_AS("pthread_attr_destroy", p_attr_destroy),
    SHIM_AS("pthread_attr_setdetachstate", p_attr_setdetachstate), SHIM_AS("pthread_attr_setstacksize", p_attr_setstacksize),
    SHIM_AS("pthread_create", p_create), SHIM_AS("pthread_join", p_join), SHIM_AS("pthread_detach", p_detach),
    SHIM_AS("pthread_self", p_self), SHIM_AS("pthread_equal", p_equal), SHIM_AS("pthread_kill", p_kill),
    SHIM_AS("pthread_setname_np", p_setname), SHIM_AS("pthread_getschedparam", p_getschedparam),
    SHIM_AS("pthread_setschedparam", p_setschedparam), SHIM_AS("pthread_atfork", p_atfork),
    SHIM_AS("sched_get_priority_max", sched_prio), SHIM_AS("sched_get_priority_min", sched_prio),
    SHIM_AS("sched_yield", p_sched_yield), SHIM_AS("__cxa_thread_atexit_impl", p_cxa_thread_atexit),
    SHIM_AS("__pthread_cleanup_push", p_cleanup_push), SHIM_AS("__pthread_cleanup_pop", p_cleanup_pop),
    SHIM_AS("sem_init", s_init), SHIM_AS("sem_destroy", s_destroy), SHIM_AS("sem_wait", s_wait),
    SHIM_AS("sem_trywait", s_trywait), SHIM_AS("sem_post", s_post), SHIM_AS("sem_getvalue", s_getvalue),
    SHIM_AS("sem_open", s_open), SHIM_AS("sem_close", s_close),
};
const size_t g_shim_pthread_count = sizeof g_shim_pthread / sizeof g_shim_pthread[0];
