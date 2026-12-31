// A start-up that hangs leaves no trace in the log. This looks at what every thread is doing after 20 and
// 40 seconds (where it stands, and which library functions are on its stack) and writes that down.
#include <stdio.h>
#include <string.h>
#include <switch.h>

#include "shim.h"

#define MAX_THREADS 48
typedef struct { Handle h; char name[24]; } Entry;
static Entry g_threads[MAX_THREADS];
static Mutex g_mtx;
static Thread g_thread;
static bool g_started;

void watchdog_register(const char *name) {
    mutexLock(&g_mtx);
    for (int i = 0; i < MAX_THREADS; i++)
        if (!g_threads[i].h) { g_threads[i].h = threadGetCurHandle(); snprintf(g_threads[i].name, sizeof g_threads[i].name, "%s", name); break; }
    mutexUnlock(&g_mtx);
}

void watchdog_unregister(void) {
    const Handle me = threadGetCurHandle();
    mutexLock(&g_mtx);
    for (int i = 0; i < MAX_THREADS; i++) if (g_threads[i].h == me) g_threads[i].h = 0;
    mutexUnlock(&g_mtx);
}

typedef struct { char name[24]; uint64_t pc, lr, sp; uint64_t seen[8]; int nseen; bool ok; } Snap;

static void snapshot(Handle h, const char *name, Snap *s) {
    memset(s, 0, sizeof *s);
    snprintf(s->name, sizeof s->name, "%s", name);
    ThreadContext ctx;
    if (R_FAILED(svcSetThreadActivity(h, ThreadActivity_Paused))) return;
    if (R_SUCCEEDED(svcGetThreadContext3(&ctx, h))) {
        s->ok = true; s->pc = ctx.pc.x; s->lr = ctx.lr; s->sp = ctx.sp;
        // return addresses lying on the stack that point into a guest library
        MemoryInfo mi; u32 pi;
        if (R_SUCCEEDED(svcQueryMemory(&mi, &pi, ctx.sp)) && (mi.perm & Perm_R) && ctx.sp >= mi.addr) {
            const uint64_t end = mi.addr + mi.size;
            for (uint64_t a = ctx.sp; a + 8 <= end && a < ctx.sp + 4096 && s->nseen < 8; a += 8) {
                const uint64_t v = *(const uint64_t *)a;
                char w[8];
                shim_where(v, w, sizeof w); // only to tell "inside a library" from a bare number
                if (v > 0x100000 && w[0] && !(w[0] == '0' && w[1] == 'x')) s->seen[s->nseen++] = v;
            }
        }
    }
    svcSetThreadActivity(h, ThreadActivity_Runnable);
}

static void dump(int round) {
    static Snap snaps[MAX_THREADS];
    int n = 0;
    const Handle me = threadGetCurHandle();
    // all threads stopped for a moment and written down; the log is only touched once they run again
    Handle hs[MAX_THREADS]; char names[MAX_THREADS][24];
    mutexLock(&g_mtx);
    for (int i = 0; i < MAX_THREADS; i++) if (g_threads[i].h && g_threads[i].h != me) { hs[n] = g_threads[i].h; memcpy(names[n], g_threads[i].name, 24); n++; }
    mutexUnlock(&g_mtx);
    for (int i = 0; i < n; i++) snapshot(hs[i], names[i], &snaps[i]);
    shim_log("[watchdog] round %d: %d threads\n", round, n);
    for (int i = 0; i < n; i++) {
        char w[96];
        if (!snaps[i].ok) { shim_log("[watchdog]   %s: no information\n", snaps[i].name); continue; }
        shim_where(snaps[i].pc, w, sizeof w);
        shim_log("[watchdog]   %s: at %s\n", snaps[i].name, w);
        shim_where(snaps[i].lr, w, sizeof w);
        shim_log("[watchdog]     lr %s\n", w);
        for (int k = 0; k < snaps[i].nseen; k++) { shim_where(snaps[i].seen[k], w, sizeof w); shim_log("[watchdog]     stack %s\n", w); }
    }
}

static void watch(void *arg) {
    (void)arg;
    for (int round = 1; round <= 2; round++) {
        svcSleepThread(20000000000ll);
        dump(round);
    }
}

void watchdog_start(void) {
    if (g_started || !g_shim_trace) return; // only with switch/steamlink/trace.txt
    g_started = true;
    if (R_SUCCEEDED(threadCreate(&g_thread, watch, NULL, NULL, 0x8000, 0x3B, -2))) threadStart(&g_thread);
}
