// Bionic / Android NDK compatibility shim for guest libraries.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "loader/elfload.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *name;
    void *addr;
} ShimSym;

#define SHIM_FN(sym) { #sym, (void *)(sym) }
#define SHIM_AS(name, impl) { name, (void *)(impl) }
#define SHIM_DATA(name, obj) { name, (void *)&(obj) }

// Symbol tables provided by the individual shim files.
extern const ShimSym g_shim_libc[];
extern const size_t g_shim_libc_count;
extern const ShimSym g_shim_pthread[];
extern const size_t g_shim_pthread_count;
extern const ShimSym g_shim_android[];
extern const size_t g_shim_android_count;
extern const ShimSym g_shim_sdl[];
extern const size_t g_shim_sdl_count;
extern const ShimSym g_shim_sdl_gen[];
extern const size_t g_shim_sdl_gen_count;
extern const ShimSym g_shim_vfd[];
extern const size_t g_shim_vfd_count;
extern const ShimSym g_shim_media[];
extern const size_t g_shim_media_count;
extern const ShimSym g_shim_net[];
extern const size_t g_shim_net_count;
extern const ShimSym g_shim_dl[];
extern const size_t g_shim_dl_count;

void shim_init(void);
void *shim_lookup(const char *name);
int shim_is_system_lib(const char *soname);
void *shim_make_unresolved(const char *name);
void shim_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void shim_set_log_file(void *file /* FILE* */);
void shim_set_device_name(const char *name); // what Steam shows for this device; empty keeps "Nintendo Switch"

// Loader instance the dl*() shims operate on.
extern ElfLoader *g_shim_loader;

// Every thread that runs guest code must call this once: it points TPIDR_EL0 at
// a bionic-style TLS block (stack-protector canary lives at +0x28).
void guest_thread_init(void);
// A request the shim could not or would not honour (an option ignored, a feature missing, a lookup that failed).
// Each different message is logged once, so a run lists all of its gaps without repeating them.
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
static inline void shim_gap(const char *fmt, ...) {
    static uint32_t seen[128];
    static int count;
    char msg[200];
    va_list ap; va_start(ap, fmt); vsnprintf(msg, sizeof msg, fmt, ap); va_end(ap);
    uint32_t h = 2166136261u;
    for (const char *c = msg; *c; c++) h = (h ^ (uint8_t)*c) * 16777619u;
    h |= 1;
    for (int i = 0; i < count; i++) if (seen[i] == h) return;
    if (count >= 128) return;
    seen[count++] = h;
    shim_log("[gap] %s\n", msg);
}
int shim_unalias_fd(int fd);   // the real descriptor behind a copy made with dup()
int shim_alias_fd(int fd);     // a copy of a real descriptor
int shim_fd_closing(int fd);   // which descriptor to really close, or -1
extern bool g_shim_trace;    // detailed logging of the network and of every file touched (switch/steamlink/trace.txt)
void shim_set_trace(bool on); // list every file the guest touches, not only the missing ones
void watchdog_register(const char *name); // threads to look at if the start-up hangs
void watchdog_unregister(void);
void watchdog_start(void);
void shim_where(uint64_t addr, char *out, size_t n); // library and offset of a guest address, for the log

// Names recorded for unresolved stubs (for diagnostics).
int shim_unresolved_count(void);
const char *shim_unresolved_name(int idx);

#ifdef __cplusplus
}
#endif
