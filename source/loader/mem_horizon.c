// Horizon memory backend for the ELF loader.
//
// Guest libraries are position independent but reach their data PC-relatively, so
// every segment must sit at its exact offset from the text. We reserve one range
// of code-memory address space and map each segment run into it separately, with
// its own permissions, from a staging buffer on the normal heap.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <switch.h>

#include "elfload.h"
#include "shim/shim.h"

static uintptr_t hz_reserve(size_t span) {
    virtmemLock();
    void *a = virtmemFindCodeMemory(span, 0x10000);
    if (a) virtmemAddReservation(a, span);
    virtmemUnlock();
    return (uintptr_t)a;
}

static void *hz_alloc_stage(size_t span) {
    void *p = aligned_alloc(0x1000, span);
    if (p) memset(p, 0, span);
    return p;
}

// A sum over a mapped run, to compare what was staged with what the mapping shows.
static uint64_t run_sum(const uint8_t *p, size_t len) {
    uint64_t sum = 0;
    for (size_t i = 0; i + 8 <= len; i += 8) sum = (sum << 1 | sum >> 63) ^ *(const uint64_t *)(p + i);
    return sum;
}

static u32 prot_to_perm(int prot) {
    u32 p = 0;
    if (prot & ELF_PROT_R) p |= Perm_R;
    if (prot & ELF_PROT_W) p |= Perm_W;
    if (prot & ELF_PROT_X) p |= Perm_X;
    return p;
}

static int hz_commit(uintptr_t base, void *stage, size_t span, const ElfRun *runs, int nruns) {
    (void)span;
    bool set_perm = envIsSyscallHinted(0x73) && envIsSyscallHinted(0x77) && envIsSyscallHinted(0x78) &&
                    envGetOwnProcessHandle() != INVALID_HANDLE;
    // Mapping the process's own memory is preferred: on a real Switch (firmware 20.5, Atmosphere 1.9.5) a CodeMemory
    // read-execute mapping read back as all ones, so the loader could not even read its own tables.
    bool code_mem = !set_perm && envIsSyscallHinted(0x4B) && envIsSyscallHinted(0x4C);
    if (!code_mem && !set_perm) {
        shim_log("JIT/code memory unavailable (needs Atmosphere/hbloader with JIT syscalls).\n"
                 "Launch the app by holding R while starting a game (title takeover), not via the Album.\n");
        return -1;
    }

    for (int i = 0; i < nruns; i++) {
        uint8_t *src = (uint8_t *)stage + runs[i].off;
        uint64_t dst = base + runs[i].off;
        size_t len = runs[i].len;
        shim_log("    map run %d: dst=0x%llx src=%p len=0x%zx prot=%c%c%c via %s\n", i, (unsigned long long)dst, (void *)src, len,
                 (runs[i].prot & ELF_PROT_R) ? 'r' : '-', (runs[i].prot & ELF_PROT_W) ? 'w' : '-', (runs[i].prot & ELF_PROT_X) ? 'x' : '-',
                 code_mem ? "CodeMemory" : "MapProcessCodeMemory");
        armDCacheFlush(src, len);
        // The CodeMemory way once mapped something else than what was staged (all ones); that way is checked.
        const uint64_t staged_sum = code_mem ? run_sum(src, len) : 0;
        uint32_t staged_head[4];
        memcpy(staged_head, src, sizeof staged_head);
        Result rc;

        if (code_mem) {
            Handle h;
            rc = svcCreateCodeMemory(&h, src, len);
            if (R_FAILED(rc)) { shim_log("svcCreateCodeMemory failed: 0x%x\n", rc); return -1; }
            if (runs[i].prot & ELF_PROT_W) {
                rc = svcControlCodeMemory(h, CodeMapOperation_MapOwner, (void *)dst, len, Perm_Rw);
            } else {
                // Slave mappings are only R/RX; the owner view is created first, as libnx's jit does.
                virtmemLock();
                void *tmp = virtmemFindCodeMemory(len, 0x1000);
                rc = svcControlCodeMemory(h, CodeMapOperation_MapOwner, tmp, len, Perm_Rw);
                virtmemUnlock();
                if (R_SUCCEEDED(rc))
                    rc = svcControlCodeMemory(h, CodeMapOperation_MapSlave, (void *)dst, len,
                                              (runs[i].prot & ELF_PROT_X) ? Perm_Rx : Perm_R);
            }
            if (R_FAILED(rc)) { shim_log("svcControlCodeMemory failed: 0x%x (run %d off=%zx len=%zx)\n", rc, i, runs[i].off, len); return -1; }
        } else {
            Handle proc = envGetOwnProcessHandle();
            rc = svcMapProcessCodeMemory(proc, dst, (u64)src, len);
            if (R_FAILED(rc)) { shim_log("svcMapProcessCodeMemory failed: 0x%x (run %d off=%zx len=%zx)\n", rc, i, runs[i].off, len); return -1; }
            rc = svcSetProcessMemoryPermission(proc, dst, len, prot_to_perm(runs[i].prot));
            if (R_FAILED(rc)) { shim_log("svcSetProcessMemoryPermission failed: 0x%x (run %d prot=%d)\n", rc, i, runs[i].prot); return -1; }
        }
        if (runs[i].prot & ELF_PROT_X) armICacheInvalidate((void *)dst, len);
        if (code_mem && run_sum((const uint8_t *)dst, len) != staged_sum) {
            const uint32_t *m = (const uint32_t *)dst;
            shim_log("mapped run %d differs from what was staged: staged %08x %08x %08x %08x, mapped %08x %08x %08x %08x\n", i,
                     staged_head[0], staged_head[1], staged_head[2], staged_head[3], m[0], m[1], m[2], m[3]);
            return -1;
        }
    }
    return 0;
}

const ElfBackend g_horizon_backend = { hz_reserve, hz_alloc_stage, hz_commit };
