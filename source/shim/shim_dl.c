// dlopen and friends over our loader. Portable, so the host harness uses the same code.
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "shim.h"

// ---------------------------------------------------------------- dl*
static char g_dlerr[160];
static int g_dlerr_set;

static const char *base_name(const char *p) {
    const char *s = strrchr(p, '/');
    return s ? s + 1 : p;
}

#define HANDLE_GLOBAL ((void *)1)

static void *b_dlopen(const char *file, int flags) {
    (void)flags;
    if (!file) return HANDLE_GLOBAL;
    const char *n = base_name(file);
    if (shim_is_system_lib(n)) return HANDLE_GLOBAL;
    ElfLib *l = elf_find(g_shim_loader, n);
    if (!l) {
        l = elf_load(g_shim_loader, n);
        if (l) elf_run_init(g_shim_loader);
    }
    if (!l) { snprintf(g_dlerr, sizeof g_dlerr, "library \"%s\" not found", file); g_dlerr_set = 1; shim_gap("dlopen: library %s not found", file); }
    return l;
}

static void *b_dlsym(void *h, const char *name) {
    void *p = NULL;
    if (h == HANDLE_GLOBAL || h == NULL || h == (void *)-1) {
        p = elf_lookup(g_shim_loader, NULL, name);
        if (!p) p = shim_lookup(name);
    } else {
        p = elf_lookup(g_shim_loader, (ElfLib *)h, name);
    }
    if (!p) { snprintf(g_dlerr, sizeof g_dlerr, "undefined symbol: %s", name); g_dlerr_set = 1; shim_gap("dlsym: %s not found", name); }
    return p;
}

static int b_dlclose(void *h) { (void)h; return 0; }

static char *b_dlerror(void) {
    if (!g_dlerr_set) return NULL;
    g_dlerr_set = 0;
    return g_dlerr;
}

typedef struct { const char *dli_fname; void *dli_fbase; const char *dli_sname; void *dli_saddr; } BDlInfo;

static int b_dladdr(const void *addr, BDlInfo *info) {
    uintptr_t a = (uintptr_t)addr;
    for (ElfLib *l = g_shim_loader->libs; l; l = l->next) {
        if (a >= l->base && a < l->base + l->span) {
            info->dli_fname = l->name;
            info->dli_fbase = (void *)l->base;
            info->dli_sname = NULL;
            info->dli_saddr = NULL;
            return 1;
        }
    }
    return 0;
}

typedef struct {
    uint64_t dlpi_addr;
    const char *dlpi_name;
    const void *dlpi_phdr;
    uint16_t dlpi_phnum;
    uint64_t dlpi_adds, dlpi_subs;
    size_t dlpi_tls_modid;
    void *dlpi_tls_data;
} BDlPhdrInfo;

static int b_dl_iterate_phdr(int (*cb)(BDlPhdrInfo *, size_t, void *), void *data) {
    int ret = 0;
    int n = 0;
    for (ElfLib *l = g_shim_loader->libs; l; l = l->next) n++;
    for (ElfLib *l = g_shim_loader->libs; l && !ret; l = l->next) {
        BDlPhdrInfo info = { 0 };
        info.dlpi_addr = l->base;
        info.dlpi_name = l->name;
        info.dlpi_phdr = (const void *)(l->base + l->phdr_off);
        info.dlpi_phnum = l->phnum;
        info.dlpi_adds = n;
        info.dlpi_subs = 0;
        ret = cb(&info, sizeof info, data);
    }
    return ret;
}

const ShimSym g_shim_dl[] = {
    SHIM_AS("dlopen", b_dlopen),
    SHIM_AS("dlsym", b_dlsym),
    SHIM_AS("dlclose", b_dlclose),
    SHIM_AS("dlerror", b_dlerror),
    SHIM_AS("dladdr", b_dladdr),
    SHIM_AS("dl_iterate_phdr", b_dl_iterate_phdr),
};
const size_t g_shim_dl_count = sizeof g_shim_dl / sizeof g_shim_dl[0];
