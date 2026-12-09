#include "elfload.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern char **environ;

// ---- ELF64 definitions (kept local so the core builds on newlib and glibc) ----
typedef struct {
    uint8_t e_ident[16];
    uint16_t e_type, e_machine;
    uint32_t e_version;
    uint64_t e_entry, e_phoff, e_shoff;
    uint32_t e_flags;
    uint16_t e_ehsize, e_phentsize, e_phnum, e_shentsize, e_shnum, e_shstrndx;
} Ehdr;
typedef struct {
    uint32_t p_type, p_flags;
    uint64_t p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, p_align;
} Phdr;
typedef struct {
    int64_t d_tag;
    uint64_t d_val;
} Dyn;
typedef struct {
    uint32_t st_name;
    uint8_t st_info, st_other;
    uint16_t st_shndx;
    uint64_t st_value, st_size;
} Sym;
typedef struct {
    uint64_t r_offset, r_info;
    int64_t r_addend;
} Rela;

enum { PT_LOAD_ = 1, PT_DYNAMIC_ = 2, PT_TLS_ = 7 };
enum {
    DT_NULL_ = 0, DT_NEEDED_ = 1, DT_PLTRELSZ_ = 2, DT_HASH_ = 4, DT_STRTAB_ = 5, DT_SYMTAB_ = 6,
    DT_RELA_ = 7, DT_RELASZ_ = 8, DT_STRSZ_ = 10, DT_INIT_ = 12, DT_FINI_ = 13, DT_SONAME_ = 14,
    DT_JMPREL_ = 23, DT_INIT_ARRAY_ = 25, DT_FINI_ARRAY_ = 26, DT_INIT_ARRAYSZ_ = 27,
    DT_FINI_ARRAYSZ_ = 28, DT_RELRSZ_ = 35, DT_RELR_ = 36, DT_GNU_HASH_ = 0x6ffffef5,
    DT_ANDROID_REL_ = 0x6000000f, DT_ANDROID_RELA_ = 0x60000011,
};
enum {
    R_ABS64 = 257, R_GLOB_DAT = 1025, R_JUMP_SLOT = 1026, R_RELATIVE = 1027,
    R_TLS_DTPMOD = 1028, R_TLS_DTPREL = 1029, R_TLS_TPREL = 1030, R_TLSDESC = 1031,
    R_IRELATIVE = 1032,
};
#define STB_WEAK_ 2
#define PAGE 0x1000u

#define LOGF(ld, ...) do { if ((ld)->log) (ld)->log(__VA_ARGS__); } while (0)
#define VLOGF(ld, ...) do { if ((ld)->log && ((ld)->flags & ELF_LOADER_FLAG_VERBOSE)) (ld)->log(__VA_ARGS__); } while (0)

// ---------------------------------------------------------------- hashing
static uint32_t gnu_hash_fn(const char *s) {
    uint32_t h = 5381;
    for (; *s; s++) h = h * 33 + (uint8_t)*s;
    return h;
}
static uint32_t elf_hash_fn(const char *s) {
    uint32_t h = 0, g;
    while (*s) {
        h = (h << 4) + (uint8_t)*s++;
        g = h & 0xf0000000;
        if (g) h ^= g >> 24;
        h &= ~g;
    }
    return h;
}

static const Sym *symtab_of(const ElfLib *l) { return (const Sym *)(l->view + l->symtab); }
static const char *strtab_of(const ElfLib *l) { return (const char *)(l->view + l->strtab); }

static uint32_t count_syms(const ElfLib *l) {
    if (l->hash) {
        const uint32_t *h = (const uint32_t *)(l->view + l->hash);
        return h[1]; // nchain
    }
    if (l->gnu_hash) {
        const uint32_t *h = (const uint32_t *)(l->view + l->gnu_hash);
        uint32_t nbuckets = h[0], symoffset = h[1], bloom_size = h[2];
        const uint64_t *bloom = (const uint64_t *)(h + 4);
        const uint32_t *buckets = (const uint32_t *)(bloom + bloom_size);
        const uint32_t *chain = buckets + nbuckets;
        uint32_t maxb = 0;
        for (uint32_t i = 0; i < nbuckets; i++)
            if (buckets[i] > maxb) maxb = buckets[i];
        if (maxb < symoffset) return symoffset;
        uint32_t idx = maxb;
        while (!(chain[idx - symoffset] & 1)) idx++;
        return idx + 1;
    }
    return 0;
}

// Look `name` up in a single library's own exports. Returns the symbol or NULL.
static const Sym *lib_find_sym(const ElfLib *l, const char *name) {
    const Sym *syms = symtab_of(l);
    const char *str = strtab_of(l);
    if (l->gnu_hash) {
        const uint32_t *h = (const uint32_t *)(l->view + l->gnu_hash);
        uint32_t nbuckets = h[0], symoffset = h[1], bloom_size = h[2], shift = h[3];
        const uint64_t *bloom = (const uint64_t *)(h + 4);
        const uint32_t *buckets = (const uint32_t *)(bloom + bloom_size);
        const uint32_t *chain = buckets + nbuckets;
        uint32_t hash = gnu_hash_fn(name);
        uint64_t word = bloom[(hash / 64) % bloom_size];
        uint64_t mask = (1ull << (hash % 64)) | (1ull << ((hash >> shift) % 64));
        if ((word & mask) != mask) return NULL;
        uint32_t idx = buckets[hash % nbuckets];
        if (idx < symoffset) return NULL;
        for (;; idx++) {
            uint32_t ch = chain[idx - symoffset];
            if (((ch ^ hash) >> 1) == 0) {
                const Sym *s = &syms[idx];
                if (s->st_shndx != 0 && strcmp(str + s->st_name, name) == 0) return s;
            }
            if (ch & 1) break;
        }
        return NULL;
    }
    if (l->hash) {
        const uint32_t *h = (const uint32_t *)(l->view + l->hash);
        uint32_t nbucket = h[0];
        const uint32_t *bucket = h + 2, *chain = h + 2 + nbucket;
        for (uint32_t i = bucket[elf_hash_fn(name) % nbucket]; i; i = chain[i]) {
            const Sym *s = &syms[i];
            if (s->st_shndx != 0 && strcmp(str + s->st_name, name) == 0) return s;
        }
    }
    return NULL;
}

void *elf_lookup(ElfLoader *ld, ElfLib *lib, const char *name) {
    if (lib) {
        const Sym *s = lib_find_sym(lib, name);
        return s ? (void *)(lib->base + s->st_value) : NULL;
    }
    for (ElfLib *l = ld->libs; l; l = l->next) {
        const Sym *s = lib_find_sym(l, name);
        if (s) return (void *)(l->base + s->st_value);
    }
    return NULL;
}

ElfLib *elf_find(ElfLoader *ld, const char *n) {
    for (ElfLib *l = ld->libs; l; l = l->next)
        if (!strcmp(l->name, n) || !strcmp(l->soname, n)) return l;
    return NULL;
}

int elf_unresolved_total(ElfLoader *ld) {
    int t = 0;
    for (ElfLib *l = ld->libs; l; l = l->next) t += l->n_unresolved;
    return t;
}

// ---------------------------------------------------------------- loading
static int read_at(FILE *f, uint64_t off, void *dst, size_t n) {
    if (fseek(f, (long)off, SEEK_SET) != 0) return -1;
    return fread(dst, 1, n, f) == n ? 0 : -1;
}

static void free_lib(ElfLib *l) {
    free(l->unresolved);
    free(l);
}

static int parse_dynamic(ElfLoader *ld, ElfLib *l, const Phdr *ph, int phnum, const char *name) {
    const Dyn *dyn = NULL;
    for (int i = 0; i < phnum; i++)
        if (ph[i].p_type == PT_DYNAMIC_) dyn = (const Dyn *)(l->view + ph[i].p_vaddr);
    if (!dyn) { LOGF(ld, "%s: no PT_DYNAMIC\n", name); return -1; }
    uint64_t soname_off = 0; int have_soname = 0;
    for (const Dyn *d = dyn; d->d_tag != DT_NULL_; d++) {
        switch (d->d_tag) {
        case DT_HASH_: l->hash = d->d_val; break;
        case DT_GNU_HASH_: l->gnu_hash = d->d_val; break;
        case DT_STRTAB_: l->strtab = d->d_val; break;
        case DT_SYMTAB_: l->symtab = d->d_val; break;
        case DT_STRSZ_: l->strsz = d->d_val; break;
        case DT_RELA_: l->rela = d->d_val; break;
        case DT_RELASZ_: l->relasz = d->d_val; break;
        case DT_JMPREL_: l->jmprel = d->d_val; break;
        case DT_PLTRELSZ_: l->pltrelsz = d->d_val; break;
        case DT_INIT_: l->init = d->d_val; break;
        case DT_FINI_: l->fini = d->d_val; break;
        case DT_INIT_ARRAY_: l->init_array = d->d_val; break;
        case DT_INIT_ARRAYSZ_: l->init_arraysz = d->d_val; break;
        case DT_FINI_ARRAY_: l->fini_array = d->d_val; break;
        case DT_FINI_ARRAYSZ_: l->fini_arraysz = d->d_val; break;
        case DT_SONAME_: soname_off = d->d_val; have_soname = 1; break;
        case DT_RELR_: case DT_RELRSZ_: case DT_ANDROID_REL_: case DT_ANDROID_RELA_:
            LOGF(ld, "%s: packed relocations (tag 0x%llx) not supported\n", name, (unsigned long long)d->d_tag);
            return -1;
        }
    }
    if (!l->symtab || !l->strtab || (!l->hash && !l->gnu_hash)) {
        LOGF(ld, "%s: missing symtab/strtab/hash\n", name);
        return -1;
    }
    if (have_soname) snprintf(l->soname, sizeof l->soname, "%s", strtab_of(l) + soname_off);
    l->nsyms = count_syms(l);
    return 0;
}

static int build_runs(ElfLoader *ld, const Phdr *ph, int phnum, ElfRun *runs, int *nruns, size_t *span) {
    int n = 0;
    uint64_t maxend = 0;
    for (int i = 0; i < phnum; i++) {
        if (ph[i].p_type == PT_TLS_ && ph[i].p_memsz) { LOGF(ld, "PT_TLS present: unsupported\n"); return -1; }
        if (ph[i].p_type != PT_LOAD_) continue;
        uint64_t s = ph[i].p_vaddr & ~(uint64_t)(PAGE - 1);
        uint64_t e = (ph[i].p_vaddr + ph[i].p_memsz + PAGE - 1) & ~(uint64_t)(PAGE - 1);
        int prot = ((ph[i].p_flags & 4) ? ELF_PROT_R : 0) | ((ph[i].p_flags & 2) ? ELF_PROT_W : 0) |
                   ((ph[i].p_flags & 1) ? ELF_PROT_X : 0);
        if (e > maxend) maxend = e;
        if (n && s < runs[n - 1].off + runs[n - 1].len) {
            // shares a page with the previous run: merge permissions
            int merged = runs[n - 1].prot | prot;
            if ((merged & ELF_PROT_W) && (merged & ELF_PROT_X)) { LOGF(ld, "W^X conflict between segments\n"); return -1; }
            runs[n - 1].prot = merged;
            if (e > runs[n - 1].off + runs[n - 1].len) runs[n - 1].len = e - runs[n - 1].off;
            continue;
        }
        if (n >= 16) return -1;
        runs[n].off = s; runs[n].len = e - s; runs[n].prot = prot; n++;
    }
    *nruns = n;
    *span = (size_t)((maxend + 0xffff) & ~(uint64_t)0xffff);
    return n ? 0 : -1;
}

static void *resolve_symbol(ElfLoader *ld, ElfLib *l, uint32_t idx) {
    const Sym *s = &symtab_of(l)[idx];
    const char *name = strtab_of(l) + s->st_name;
    if (s->st_shndx != 0) return (void *)(l->base + s->st_value); // defined here
    for (ElfLib *o = ld->libs; o; o = o->next) {
        const Sym *d = lib_find_sym(o, name);
        if (d) return (void *)(o->base + d->st_value);
    }
    if (ld->shim_lookup) {
        void *p = ld->shim_lookup(name);
        if (p) return p;
    }
    if ((s->st_info >> 4) == STB_WEAK_) return NULL;
    l->n_unresolved++;
    if (l->unresolved && l->n_unresolved_names < 4096) {
        snprintf(l->unresolved[l->n_unresolved_names++], 64, "%s", name);
    }
    return ld->make_unresolved_stub ? ld->make_unresolved_stub(name) : NULL;
}

static int relocate(ElfLoader *ld, ElfLib *l) {
    uintptr_t *cache = calloc(l->nsyms ? l->nsyms : 1, sizeof(uintptr_t));
    uint8_t *have = calloc(l->nsyms ? l->nsyms : 1, 1);
    if (!cache || !have) { free(cache); free(have); return -1; }
    int rc = 0;
    struct { uint64_t off, sz; } tabs[2] = { { l->rela, l->relasz }, { l->jmprel, l->pltrelsz } };
    for (int t = 0; t < 2 && !rc; t++) {
        if (!tabs[t].off) continue;
        const Rela *r = (const Rela *)(l->view + tabs[t].off);
        size_t n = tabs[t].sz / sizeof(Rela);
        for (size_t i = 0; i < n; i++) {
            uint32_t type = (uint32_t)r[i].r_info, sym = (uint32_t)(r[i].r_info >> 32);
            uint64_t *where = (uint64_t *)(l->view + r[i].r_offset);
            if (type == R_RELATIVE) { *where = l->base + r[i].r_addend; continue; }
            if (type != R_ABS64 && type != R_GLOB_DAT && type != R_JUMP_SLOT) {
                LOGF(ld, "%s: unsupported relocation type %u\n", l->name, type);
                rc = -1; break;
            }
            if (sym >= l->nsyms) { LOGF(ld, "%s: bad symbol index %u\n", l->name, sym); rc = -1; break; }
            if (!have[sym]) { cache[sym] = (uintptr_t)resolve_symbol(ld, l, sym); have[sym] = 1; }
            *where = cache[sym] + (type == R_ABS64 ? (uint64_t)r[i].r_addend : 0);
        }
    }
    free(cache);
    free(have);
    return rc;
}

ElfLib *elf_load(ElfLoader *ld, const char *name) {
    ElfLib *existing = elf_find(ld, name);
    if (existing) return existing;

    LOGF(ld, "loading %s ...\n", name);
    char path[512];
    snprintf(path, sizeof path, "%s/%s", ld->libdir, name);
    FILE *f = fopen(path, "rb");
    if (!f) { LOGF(ld, "cannot open %s\n", path); return NULL; }

    Ehdr eh;
    Phdr *ph = NULL;
    ElfLib *l = NULL;
    void *stage = NULL;
    if (read_at(f, 0, &eh, sizeof eh) || memcmp(eh.e_ident, "\177ELF", 4) || eh.e_ident[4] != 2 ||
        eh.e_machine != 183 /* EM_AARCH64 */ || eh.e_phentsize != sizeof(Phdr)) {
        LOGF(ld, "%s: not an AArch64 ELF64\n", path);
        goto fail;
    }
    ph = malloc(eh.e_phnum * sizeof(Phdr));
    if (!ph || read_at(f, eh.e_phoff, ph, eh.e_phnum * sizeof(Phdr))) goto fail;

    ElfRun runs[16]; int nruns; size_t span;
    if (build_runs(ld, ph, eh.e_phnum, runs, &nruns, &span)) { LOGF(ld, "%s: bad segments\n", path); goto fail; }

    l = calloc(1, sizeof *l);
    if (!l) goto fail;
    snprintf(l->name, sizeof l->name, "%s", name);
    snprintf(l->soname, sizeof l->soname, "%s", name);
    l->span = span;
    l->unresolved = calloc(4096, 64);

    l->base = ld->be->reserve(span);
    stage = ld->be->alloc_stage(span);
    if (!l->base || !stage) { LOGF(ld, "%s: out of address space/memory for %zu KiB (base=%p stage=%p)\n", path, span >> 10, (void *)l->base, stage); goto fail; }
    LOGF(ld, "  %s: reserved VA %p, staged %zu KiB at %p, %d runs\n", name, (void *)l->base, span >> 10, stage, nruns);
    l->view = stage;

    for (int i = 0; i < eh.e_phnum; i++) {
        if (ph[i].p_type != PT_LOAD_ || !ph[i].p_filesz) continue;
        if (ph[i].p_vaddr + ph[i].p_filesz > span || read_at(f, ph[i].p_offset, (uint8_t *)stage + ph[i].p_vaddr, ph[i].p_filesz)) {
            LOGF(ld, "%s: segment read failed\n", path);
            goto fail;
        }
    }
    fclose(f); f = NULL;

    // Program headers are inside the first mapped segment (file offset 0).
    l->phdr_off = eh.e_phoff;
    l->phnum = eh.e_phnum;
    if (parse_dynamic(ld, l, ph, eh.e_phnum, path)) goto fail;

    // Dependencies first so they are in the list (and resolvable) before us.
    const Dyn *dyn = NULL;
    for (int i = 0; i < eh.e_phnum; i++)
        if (ph[i].p_type == PT_DYNAMIC_) dyn = (const Dyn *)(l->view + ph[i].p_vaddr);
    for (const Dyn *d = dyn; d->d_tag != DT_NULL_; d++) {
        if (d->d_tag != DT_NEEDED_) continue;
        const char *need = strtab_of(l) + d->d_val;
        if (ld->is_system_lib && ld->is_system_lib(need)) continue;
        ElfLib *dep = elf_load(ld, need);
        if (!dep) { LOGF(ld, "%s: missing dependency %s\n", name, need); goto fail; }
        if (l->ndeps < 24) l->deps[l->ndeps++] = dep;
    }

    if (relocate(ld, l)) goto fail;

    if (ld->be->commit(l->base, stage, span, runs, nruns)) { LOGF(ld, "%s: commit failed\n", path); goto fail; }
    l->view = (uint8_t *)l->base;
    l->committed = 1;
    l->next = NULL;
    if (!ld->libs) ld->libs = l;
    else { ElfLib *t = ld->libs; while (t->next) t = t->next; t->next = l; }
    LOGF(ld, "loaded %-34s base=%p span=%zuK syms=%u unresolved=%d\n", l->name, (void *)l->base,
         span >> 10, l->nsyms, l->n_unresolved);
    free(ph);
    return l;

fail:
    if (f) fclose(f);
    free(ph);
    if (l && !l->committed) free_lib(l);
    return NULL;
}

void elf_run_init(ElfLoader *ld) {
    for (ElfLib *l = ld->libs; l; l = l->next) {
        if (l->inited) continue;
        l->inited = 1;
        if (l->init) {
            VLOGF(ld, "init %s: DT_INIT\n", l->name);
            ((void (*)(void))(l->base + l->init))();
        }
        size_t n = l->init_arraysz / sizeof(uint64_t);
        for (size_t i = 0; i < n; i++) {
            uint64_t fn = ((const uint64_t *)(l->base + l->init_array))[i];
            if (fn == 0 || fn == (uint64_t)-1) continue;
            VLOGF(ld, "init %s: init_array[%zu]\n", l->name, i);
            ((void (*)(int, char **, char **))fn)(0, NULL, environ);
        }
        VLOGF(ld, "init %s: done\n", l->name);
    }
}
