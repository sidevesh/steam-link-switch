// Bionic / Android NDK compatibility shim for guest libraries.
#pragma once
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

// Names recorded for unresolved stubs (for diagnostics).
int shim_unresolved_count(void);
const char *shim_unresolved_name(int idx);

#ifdef __cplusplus
}
#endif
