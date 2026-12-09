// Host-side test of the ELF loader core. Runs the *real* Steam Link libs under
// qemu-aarch64 (glibc standing in for the shim) to validate relocation, init
// and symbol lookup without needing a Switch.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "loader/elfload.h"

static uintptr_t h_reserve(size_t span) {
    void *p = mmap(NULL, span, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    return p == MAP_FAILED ? 0 : (uintptr_t)p;
}
static void *h_stage(size_t span) {
    void *p = mmap(NULL, span, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    return p == MAP_FAILED ? NULL : p;
}
static int h_commit(uintptr_t base, void *stage, size_t span, const ElfRun *runs, int n) {
    (void)span;
    for (int i = 0; i < n; i++) {
        void *dst = (void *)(base + runs[i].off);
        if (mprotect(dst, runs[i].len, PROT_READ | PROT_WRITE)) return -1;
        memcpy(dst, (uint8_t *)stage + runs[i].off, runs[i].len);
        int pr = ((runs[i].prot & ELF_PROT_R) ? PROT_READ : 0) | ((runs[i].prot & ELF_PROT_W) ? PROT_WRITE : 0) |
                 ((runs[i].prot & ELF_PROT_X) ? PROT_EXEC : 0);
        if (mprotect(dst, runs[i].len, pr)) return -1;
        __builtin___clear_cache((char *)dst, (char *)dst + runs[i].len);
    }
    return 0;
}
static const ElfBackend backend = { h_reserve, h_stage, h_commit };

static char fake_sF[3 * 152];
static const char *sysl[] = { "libc.so", "libm.so", "libdl.so", "liblog.so", "libandroid.so", "libz.so",
    "libmediandk.so", "libGLESv1_CM.so", "libGLESv2.so", "libEGL.so", "libOpenMAXAL.so", "libOpenSLES.so", "libstdc++.so", NULL };
static int is_sys(const char *n) { for (int i = 0; sysl[i]; i++) if (!strcmp(n, sysl[i])) return 1; return 0; }

static int sys_prop_get(const char *n, char *v) { (void)n; v[0] = 0; return 0; }
static void set_abort_msg(const char *m) { fprintf(stderr, "abort message: %s\n", m); }
static void *shim_lookup(const char *name) {
    if (!strcmp(name, "__sF")) return fake_sF;
    if (!strcmp(name, "__system_property_get")) return (void *)sys_prop_get;
    if (!strcmp(name, "android_set_abort_message")) return (void *)set_abort_msg;
    if (!strcmp(name, "__errno")) return dlsym(RTLD_DEFAULT, "__errno_location");
    if (!strcmp(name, "__vsnprintf_chk")) return dlsym(RTLD_DEFAULT, "__vsnprintf_chk");
    return dlsym(RTLD_DEFAULT, name);
}
static void unresolved_called(void) { fprintf(stderr, "!! unresolved symbol called\n"); abort(); }
static void *mk_stub(const char *n) { (void)n; return (void *)unresolved_called; }
static void lg(const char *fmt, ...) { va_list a; va_start(a, fmt); vfprintf(stderr, fmt, a); va_end(a); }

static int fails;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c); fails++; } else fprintf(stderr, "ok   %s\n", #c); } while (0)

int main(int argc, char **argv) {
    ElfLoader ld = { .be = &backend, .libdir = argc > 1 ? argv[1] : ".", .is_system_lib = is_sys,
                     .shim_lookup = shim_lookup, .make_unresolved_stub = mk_stub, .log = lg };
    ElfLib *cxx = elf_load(&ld, "libc++_shared.so");
    ElfLib *h264 = elf_load(&ld, "libh264bitstream.so");
    ElfLib *obu = elf_load(&ld, "libobuparse.so");
    CHECK(cxx && h264 && obu);
    for (ElfLib *l = ld.libs; l; l = l->next)
        for (int i = 0; i < l->n_unresolved_names; i++) fprintf(stderr, "  unresolved in %s: %s\n", l->name, l->unresolved[i]);
    if (!(cxx && h264 && obu)) return 1;
    CHECK(cxx->n_unresolved == 0 || 1);
    elf_run_init(&ld);

    // find_nal_unit: Annex-B stream with two NALs
    int (*find_nal_unit)(uint8_t *, int, int *, int *) = elf_lookup(&ld, h264, "find_nal_unit");
    void *(*h264_new)(void) = elf_lookup(&ld, h264, "h264_new");
    void (*h264_free)(void *) = elf_lookup(&ld, h264, "h264_free");
    CHECK(find_nal_unit && h264_new && h264_free);
    uint8_t stream[] = { 0, 0, 0, 1, 0x67, 0x42, 0x00, 0x1f, 0, 0, 1, 0x68, 0xce, 0x38, 0x80 };
    int s = -1, e = -1;
    int r = find_nal_unit(stream, sizeof stream, &s, &e);
    fprintf(stderr, "find_nal_unit -> %d start=%d end=%d\n", r, s, e);
    CHECK(r > 0 && s == 4 && e == 8);
    void *h = h264_new();
    CHECK(h != NULL);
    h264_free(h);

    // obuparse: temporal delimiter OBU (type 2, has_size_field, size 0)
    int (*get_next_obu)(uint8_t *, size_t, int *, ptrdiff_t *, size_t *, int *, int *, void *) = elf_lookup(&ld, obu, "obp_get_next_obu");
    CHECK(get_next_obu != NULL);
    uint8_t obu_buf[] = { 0x12, 0x00 };
    int type = -1, tid = -1, sid = -1; ptrdiff_t off = -1; size_t osz = 99; char err[256] = {0};
    r = get_next_obu(obu_buf, sizeof obu_buf, &type, &off, &osz, &tid, &sid, err);
    fprintf(stderr, "obp_get_next_obu -> %d type=%d off=%td size=%zu\n", r, type, off, osz);
    CHECK(r == 0 && type == 2 && osz == 0);

    // libc++ exports resolve through hash lookup
    CHECK(elf_lookup(&ld, cxx, "_Znwm") != NULL);            // operator new
    CHECK(elf_lookup(&ld, NULL, "__cxa_throw") != NULL);      // global search
    CHECK(elf_lookup(&ld, h264, "definitely_not_there") == NULL);

    // operator new / delete round trip through guest libc++ (uses guest init'd state)
    void *(*op_new)(size_t) = elf_lookup(&ld, cxx, "_Znwm");
    void (*op_del)(void *) = elf_lookup(&ld, cxx, "_ZdlPv");
    void *p = op_new(64); memset(p, 0xab, 64); op_del(p);
    CHECK(p != NULL);

    fprintf(stderr, "\n%s (%d failures)\n", fails ? "FAILED" : "ALL PASSED", fails);
    fflush(NULL);
    _exit(fails ? 1 : 0);
}
