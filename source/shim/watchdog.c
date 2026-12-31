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

// ---- sampling: with switch/steamlink/trace.txt, where every thread stands 50 times a second, summed up
// every 5 seconds, so that a thread that is always busy shows what it spends its time on.
#define BUCKETS 512
typedef struct { uint64_t pc, lr; unsigned n; } Bucket;
static Bucket g_buckets[MAX_THREADS][BUCKETS];
static unsigned g_samples[MAX_THREADS];

static void sample_once(void) {
    const Handle me = threadGetCurHandle();
    Handle hs[MAX_THREADS]; int idx[MAX_THREADS], n = 0;
    mutexLock(&g_mtx);
    for (int i = 0; i < MAX_THREADS; i++) if (g_threads[i].h && g_threads[i].h != me) { hs[n] = g_threads[i].h; idx[n] = i; n++; }
    mutexUnlock(&g_mtx);
    for (int k = 0; k < n; k++) {
        ThreadContext ctx;
        if (R_FAILED(svcSetThreadActivity(hs[k], ThreadActivity_Paused))) continue;
        const bool ok = R_SUCCEEDED(svcGetThreadContext3(&ctx, hs[k]));
        svcSetThreadActivity(hs[k], ThreadActivity_Runnable);
        if (!ok) continue;
        Bucket *b = g_buckets[idx[k]];
        const uint64_t key = ctx.pc.x;
        int slot = (int)((key >> 2) % BUCKETS), tries = 0;
        while (b[slot].n && b[slot].pc != key && tries++ < BUCKETS) slot = (slot + 1) % BUCKETS;
        if (b[slot].n == 0 || b[slot].pc == key) { b[slot].pc = key; b[slot].lr = ctx.lr; b[slot].n++; }
        g_samples[idx[k]]++;
    }
}

static void sample_report(int round) {
    shim_log("[prof] round %d (shim_log is at %p)\n", round, (void *)shim_log);
    for (int t = 0; t < MAX_THREADS; t++) {
        if (g_samples[t] < 20) { memset(g_buckets[t], 0, sizeof g_buckets[t]); g_samples[t] = 0; continue; }
        shim_log("[prof]   %s: %u samples\n", g_threads[t].name, g_samples[t]);
        for (int line = 0; line < 6; line++) {
            int best = -1;
            for (int i = 0; i < BUCKETS; i++) if (g_buckets[t][i].n && (best < 0 || g_buckets[t][i].n > g_buckets[t][best].n)) best = i;
            if (best < 0 || g_buckets[t][best].n * 20 < g_samples[t]) break; // under 5 percent
            char w[96], l[96];
            shim_where(g_buckets[t][best].pc, w, sizeof w);
            shim_where(g_buckets[t][best].lr, l, sizeof l);
            shim_log("[prof]     %3u%%  pc %s  (lr %s)\n", g_buckets[t][best].n * 100 / g_samples[t], w, l);
            g_buckets[t][best].n = 0;
        }
        memset(g_buckets[t], 0, sizeof g_buckets[t]);
        g_samples[t] = 0;
    }
}

static void profile(void *arg) {
    (void)arg;
    svcSleepThread(15000000000ll); // let the menus come up first
    for (int round = 1; round <= 36; round++) { // three minutes
        for (int i = 0; i < 250; i++) { svcSleepThread(20000000ll); sample_once(); }
        sample_report(round);
    }
}

static void watch(void *arg) {
    (void)arg;
    for (int round = 1; round <= 2; round++) {
        svcSleepThread(20000000000ll);
        dump(round);
    }
}

static Thread g_profiler;
void watchdog_start(void) {
    if (g_started) return;
    g_started = true;
    if (R_SUCCEEDED(threadCreate(&g_thread, watch, NULL, NULL, 0x8000, 0x3B, -2))) threadStart(&g_thread);
    if (g_shim_trace && R_SUCCEEDED(threadCreate(&g_profiler, profile, NULL, NULL, 0x8000, 0x3B, -2))) threadStart(&g_profiler);
}
