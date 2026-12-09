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

static u32 prot_to_perm(int prot) {
    u32 p = 0;
    if (prot & ELF_PROT_R) p |= Perm_R;
    if (prot & ELF_PROT_W) p |= Perm_W;
    if (prot & ELF_PROT_X) p |= Perm_X;
    return p;
}

static int hz_commit(uintptr_t base, void *stage, size_t span, const ElfRun *runs, int nruns) {
    (void)span;
    bool code_mem = envIsSyscallHinted(0x4B) && envIsSyscallHinted(0x4C);
    bool set_perm = envIsSyscallHinted(0x73) && envIsSyscallHinted(0x77) && envIsSyscallHinted(0x78) &&
                    envGetOwnProcessHandle() != INVALID_HANDLE;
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
    }
    return 0;
}

const ElfBackend g_horizon_backend = { hz_reserve, hz_alloc_stage, hz_commit };
