// Shim core: symbol table, logging, unresolved-symbol trampolines, guest TLS and dl*().
#include "shim.h"
#include "qt/qt_stubs.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <switch.h>

ElfLoader *g_shim_loader;

// ---------------------------------------------------------------- logging
static FILE *g_log_file;
static Mutex g_log_mutex;

// Every line is handed to the file system at once, but waiting for the SD card to commit it (fsync) stalls
// whoever logged, so a background thread does that once a second. A crash can lose at most that last second.
static Thread g_log_flusher;
static volatile bool g_log_dirty, g_log_stop;

static void log_flusher(void *arg) {
    (void)arg;
    for (int tick = 0; !g_log_stop; svcSleepThread(100000000ull)) {
        if (++tick < 10) continue;
        tick = 0;
        if (g_log_dirty && g_log_file) { g_log_dirty = false; fsync(fileno(g_log_file)); }
    }
}

void shim_set_log_file(void *f) {
    if (!f && g_log_file) { // stop the flusher before the file goes away
        g_log_stop = true;
        threadWaitForExit(&g_log_flusher);
        threadClose(&g_log_flusher);
    }
    mutexLock(&g_log_mutex); // other threads may be writing
    if (g_log_file) fsync(fileno(g_log_file));
    g_log_file = f;
    mutexUnlock(&g_log_mutex);
    if (f) {
        g_log_stop = false;
        if (R_SUCCEEDED(threadCreate(&g_log_flusher, log_flusher, NULL, NULL, 0x4000, 0x3B, -2))) threadStart(&g_log_flusher);
    }
}

void shim_log(const char *fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    mutexLock(&g_log_mutex);
    if (g_log_file) { fputs(buf, g_log_file); fflush(g_log_file); g_log_dirty = true; }
    mutexUnlock(&g_log_mutex);
}

__attribute__((noreturn)) void shim_fatal(const char *msg) {
    shim_log("FATAL: %s\n", msg);
    if (g_log_file) { fflush(g_log_file); fsync(fileno(g_log_file)); }
    exit(1);
}

// ---------------------------------------------------------------- lookup
#define HASH_SIZE 4096
static const ShimSym *g_hash[HASH_SIZE];

static uint32_t name_hash(const char *s) {
    uint32_t h = 2166136261u;
    for (; *s; s++) h = (h ^ (uint8_t)*s) * 16777619u;
    return h;
}

static void add_table(const ShimSym *t, size_t n) {
    for (size_t i = 0; i < n; i++) {
        uint32_t h = name_hash(t[i].name) & (HASH_SIZE - 1);
        while (g_hash[h] && strcmp(g_hash[h]->name, t[i].name)) h = (h + 1) & (HASH_SIZE - 1);
        if (!g_hash[h]) g_hash[h] = &t[i]; // first table wins
    }
}

void shim_init(void) {
    add_table(g_shim_libc, g_shim_libc_count);
    add_table(g_shim_pthread, g_shim_pthread_count);
    add_table(g_shim_android, g_shim_android_count);
    add_table(g_shim_dl, g_shim_dl_count);
    add_table(g_shim_net, g_shim_net_count);
    add_table(g_shim_media, g_shim_media_count);
    add_table(g_shim_vfd, g_shim_vfd_count);
    add_table(g_shim_qt, g_shim_qt_count);
    add_table(g_shim_sdl, g_shim_sdl_count);     // Android stand-ins first
    add_table(g_shim_sdl_gen, g_shim_sdl_gen_count);
}

void *shim_lookup(const char *name) {
    uint32_t h = name_hash(name) & (HASH_SIZE - 1);
    while (g_hash[h]) {
        if (!strcmp(g_hash[h]->name, name)) return g_hash[h]->addr;
        h = (h + 1) & (HASH_SIZE - 1);
    }
    return qt_stub_gl(name); // Qt links OpenGL it does not use for the menus
}

static const char *const k_system_libs[] = {
    "libc.so", "libm.so", "libdl.so", "liblog.so", "libandroid.so", "libz.so", "libmediandk.so",
    "libGLESv1_CM.so", "libGLESv2.so", "libGLESv3.so", "libEGL.so", "libOpenMAXAL.so", "libOpenSLES.so",
    "libstdc++.so", "libSDL3.so", "libjnigraphics.so", "libnativewindow.so", "libaaudio.so", "libvulkan.so", NULL,
};

int shim_is_system_lib(const char *soname) {
    for (int i = 0; k_system_libs[i]; i++)
        if (!strcmp(soname, k_system_libs[i])) return 1;
    return 0;
}

// ---------------------------------------------------------------- unresolved stubs
#define MAX_UNRES 1024
extern char unresolved_stub_table[]; // MAX_UNRES stubs of 8 bytes, see shim_asm.S
static char g_unres_names[MAX_UNRES][64];
static int g_unres_count;

void *shim_make_unresolved(const char *name) {
    for (int i = 0; i < g_unres_count; i++)
        if (!strcmp(g_unres_names[i], name)) return unresolved_stub_table + i * 8;
    int idx = g_unres_count < MAX_UNRES ? g_unres_count++ : MAX_UNRES - 1;
    snprintf(g_unres_names[idx], 64, "%s", name);
    return unresolved_stub_table + idx * 8;
}

int shim_unresolved_count(void) { return g_unres_count; }
const char *shim_unresolved_name(int i) { return i < g_unres_count ? g_unres_names[i] : ""; }

__attribute__((noreturn)) void shim_unresolved_hit(unsigned idx) {
    char msg[128];
    snprintf(msg, sizeof msg, "guest called unresolved import '%s'", idx < MAX_UNRES ? g_unres_names[idx] : "?");
    shim_fatal(msg);
}

// ---------------------------------------------------------------- guest TLS (TPIDR_EL0)
// Asked by SDL for each thread it starts (tools/sdl-patches): Valve's audio callbacks run on those.
void slink_thread_start(void) { guest_thread_init(); }

// bionic aarch64 TLS slots we care about: [0]=self, [1]=thread record, [5]=stack guard.
void guest_thread_init(void) {
    uint64_t *blk = aligned_alloc(16, 0x400);
    memset(blk, 0, 0x400);
    uint64_t canary = 0;
    randomGet(&canary, sizeof canary);
    canary &= ~0xffull; // bionic keeps the low byte zero to stop string-based leaks
    blk[0] = (uint64_t)blk;
    blk[5] = canary ? canary : 0x5a17c0de0badf00dull;
    __asm__ volatile("msr tpidr_el0, %0" ::"r"(blk));
}

// "libQt5Core_arm64-v8a.so + 0x1234" for an address inside a loaded guest library, else just the address.
void shim_where(uint64_t addr, char *out, size_t n) {
    for (ElfLib *l = g_shim_loader ? g_shim_loader->libs : NULL; l; l = l->next)
        if (addr >= l->base && addr < l->base + l->span) { snprintf(out, n, "%s + 0x%llx", l->name, (unsigned long long)(addr - l->base)); return; }
    snprintf(out, n, "0x%llx", (unsigned long long)addr);
}

// ---------------------------------------------------------------- copies of descriptors
// A copy made with dup() or fcntl(F_DUPFD) of a real socket cannot be used for waiting on the console (polling it
// fails, and the epoll wait the guest builds on it then fails altogether). So the copy is only a number that
// stands for the original: calls with it go to the original, and the original stays open until every copy is closed.
#define ALIAS_BASE 1100
#define ALIAS_COUNT 64
static int g_alias_real[ALIAS_COUNT];
static uint8_t g_dups[1024], g_pending[1024];
static Mutex g_alias_mtx;

int shim_unalias_fd(int fd) {
    return fd >= ALIAS_BASE && fd < ALIAS_BASE + ALIAS_COUNT && g_alias_real[fd - ALIAS_BASE] ? g_alias_real[fd - ALIAS_BASE] : fd;
}
int shim_alias_fd(int fd) {
    fd = shim_unalias_fd(fd);
    int r = -1;
    mutexLock(&g_alias_mtx);
    for (int i = 0; i < ALIAS_COUNT && r < 0; i++)
        if (!g_alias_real[i] && fd > 0 && fd < 1024) { g_alias_real[i] = fd; g_dups[fd]++; r = ALIAS_BASE + i; }
    mutexUnlock(&g_alias_mtx);
    return r;
}
// What to really close when the guest closes `fd`: that descriptor, another (when the last copy goes), or -1 for nothing yet.
int shim_fd_closing(int fd) {
    int r = fd;
    mutexLock(&g_alias_mtx);
    if (fd >= ALIAS_BASE && fd < ALIAS_BASE + ALIAS_COUNT && g_alias_real[fd - ALIAS_BASE]) {
        const int real = g_alias_real[fd - ALIAS_BASE];
        g_alias_real[fd - ALIAS_BASE] = 0;
        if (g_dups[real]) g_dups[real]--;
        r = (!g_dups[real] && g_pending[real]) ? real : -1;
        if (r >= 0) g_pending[real] = 0;
    } else if (fd > 0 && fd < 1024 && g_dups[fd]) {
        g_pending[fd] = 1; // closed by the guest, but copies are still in use
        r = -1;
    }
    mutexUnlock(&g_alias_mtx);
    return r;
}
