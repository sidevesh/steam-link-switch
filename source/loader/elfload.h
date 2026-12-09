// Minimal AArch64 ELF shared-object loader ("so-loader").
//
// Loads unmodified Android (bionic) .so files into a process that has no
// dynamic linker. The memory side is abstracted behind ElfBackend so the same
// core runs on Horizon (svcMapProcessCodeMemory) and on a Linux host (mmap),
// which is how it is unit-tested under qemu.
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ELF_PROT_R 1
#define ELF_PROT_W 2
#define ELF_PROT_X 4

// A page-aligned run of the image that must be mapped with `prot`.
typedef struct {
    size_t off;
    size_t len;
    int prot;
} ElfRun;

typedef struct ElfBackend {
    // Reserve `span` bytes of address space (64 KiB aligned). Returns base or 0.
    uintptr_t (*reserve)(size_t span);
    // Zeroed, page-aligned, writable scratch buffer of `span` bytes.
    void *(*alloc_stage)(size_t span);
    // Make stage[run.off..] appear at base+run.off with run.prot for every run.
    // Relocations are already applied to the stage when this is called.
    // Returns 0 on success.
    int (*commit)(uintptr_t base, void *stage, size_t span, const ElfRun *runs, int nruns);
} ElfBackend;

typedef struct ElfLib ElfLib;

typedef struct ElfLoader {
    const ElfBackend *be;
    const char *libdir; // directory searched for DT_NEEDED libraries
    // Return non-zero if `soname` is provided by the shim (libc.so, libm.so ...).
    int (*is_system_lib)(const char *soname);
    // Resolve a symbol against the shim. NULL if not provided.
    void *(*shim_lookup)(const char *name);
    // Return a stub for a symbol nobody provides (logs when called). Never NULL.
    void *(*make_unresolved_stub)(const char *name);
    void (*log)(const char *fmt, ...);
    ElfLib *libs; // load order == dependency order
    int flags;
} ElfLoader;

#define ELF_LOADER_FLAG_VERBOSE 1

struct ElfLib {
    ElfLib *next;
    char name[96];   // file name used to load it
    char soname[96]; // DT_SONAME (or name)
    uintptr_t base;
    size_t span;
    uint8_t *view; // stage before commit, == base afterwards (safe read access)
    int committed;
    int inited;

    // Offsets relative to base (virtual addresses inside the image).
    uint64_t symtab, strtab, strsz, gnu_hash, hash;
    uint64_t rela, relasz, jmprel, pltrelsz;
    uint64_t init, init_array, init_arraysz, fini, fini_array, fini_arraysz;
    uint64_t phdr_off; // offset of program headers within the image (file offset 0 mapped)
    uint16_t phnum;
    uint32_t nsyms;

    int n_unresolved;
    char (*unresolved)[64]; // names of unresolved symbols (first few)
    int n_unresolved_names;
    ElfLib *deps[24];
    int ndeps;
};

// Load `name` (a file in loader->libdir) and all its non-system dependencies.
// Returns NULL on failure (details logged). Already loaded libs are reused.
ElfLib *elf_load(ElfLoader *ld, const char *name);

// Run DT_INIT / DT_INIT_ARRAY for every loaded, not-yet-initialised library.
void elf_run_init(ElfLoader *ld);

// Find an exported symbol in one library (lib != NULL) or in all (lib == NULL).
void *elf_lookup(ElfLoader *ld, ElfLib *lib, const char *name);

ElfLib *elf_find(ElfLoader *ld, const char *soname_or_name);

// Total number of unresolved (stubbed) imports over all libs.
int elf_unresolved_total(ElfLoader *ld);

#ifdef __cplusplus
}
#endif
