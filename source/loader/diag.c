#include "diag.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <switch.h>

#include "shim/shim.h"

static const char *yesno(bool b) { return b ? "yes" : "NO"; }

static u64 info(u32 id) {
    u64 v = 0;
    return R_SUCCEEDED(svcGetInfo(&v, id, CUR_PROCESS_HANDLE, 0)) ? v : 0;
}

void diag_log_environment(void) {
    shim_log("== environment ==\n");
    shim_log("build: %s %s\n", __DATE__, __TIME__);

    u32 hv = hosversionGet();
    shim_log("Horizon version: %u.%u.%u\n", HOSVER_MAJOR(hv), HOSVER_MINOR(hv), HOSVER_MICRO(hv));
    if (R_SUCCEEDED(setsysInitialize())) {
        SetSysFirmwareVersion fw;
        if (R_SUCCEEDED(setsysGetFirmwareVersion(&fw))) shim_log("firmware: %s\n", fw.display_version);
        setsysExit();
    }
    if (R_SUCCEEDED(splInitialize())) {
        u64 v = 0;
        if (R_SUCCEEDED(splGetConfig((SplConfigItem)65000, &v)))
            shim_log("Atmosphere: %u.%u.%u\n", (unsigned)((v >> 56) & 0xff), (unsigned)((v >> 48) & 0xff), (unsigned)((v >> 40) & 0xff));
        else shim_log("Atmosphere: not detected (spl config 65000 unavailable)\n");
        splExit();
    }
    shim_log("applet type: %d (0 = application / title takeover; anything else = applet mode, low memory)\n", (int)appletGetAppletType());
    shim_log("title id: %016llx\n", (unsigned long long)info(InfoType_ProgramId));

    shim_log("loader hints (needed for JIT / code memory):\n");
    shim_log("  CodeMemory svcs 0x4B+0x4C: %s\n", yesno(envIsSyscallHinted(0x4B) && envIsSyscallHinted(0x4C)));
    shim_log("  svcSetProcessMemoryPermission 0x73: %s\n", yesno(envIsSyscallHinted(0x73)));
    shim_log("  svcMapProcessCodeMemory 0x77: %s, svcUnmapProcessCodeMemory 0x78: %s\n", yesno(envIsSyscallHinted(0x77)), yesno(envIsSyscallHinted(0x78)));
    shim_log("  own process handle: %s\n", yesno(envGetOwnProcessHandle() != INVALID_HANDLE));
    shim_log("  heap override: %s (%llu MiB)\n", envHasHeapOverride() ? "yes" : "no", (unsigned long long)(envGetHeapOverrideSize() >> 20));

    u64 total = info(InfoType_TotalMemorySize), used = info(InfoType_UsedMemorySize);
    shim_log("process memory: total %llu MiB, used %llu MiB, free %llu MiB\n", (unsigned long long)(total >> 20),
             (unsigned long long)(used >> 20), (unsigned long long)((total - used) >> 20));
    shim_log("address space: ASLR %llu GiB, heap region %llu MiB, alias region %llu MiB\n",
             (unsigned long long)(info(InfoType_AslrRegionSize) >> 30), (unsigned long long)(info(InfoType_HeapRegionSize) >> 20),
             (unsigned long long)(info(InfoType_AliasRegionSize) >> 20));

    // How large a contiguous, page-aligned heap block can the loader stage? (libshell needs ~20 MiB, Qt ~7 MiB each)
    static const size_t probes[] = { 32, 64, 128, 256, 512, 1024 };
    shim_log("heap probe (aligned_alloc): ");
    for (size_t i = 0; i < sizeof probes / sizeof probes[0]; i++) {
        void *p = aligned_alloc(0x1000, probes[i] << 20);
        shim_log("%zuM:%s ", probes[i], p ? "ok" : "FAIL");
        if (!p) break;
        free(p);
    }
    shim_log("\n");

    virtmemLock();
    void *code = virtmemFindCodeMemory(128 << 20, 0x10000);
    virtmemUnlock();
    shim_log("code-memory VA for 128 MiB: %s (%p)\n", code ? "found" : "NOT FOUND", code);
}

int diag_preflight(const char *libdir, const char *const *libs, size_t nlibs) {
    unsigned long long sum = 0;
    int missing = 0;
    for (size_t i = 0; i < nlibs; i++) {
        char path[512];
        struct stat st;
        snprintf(path, sizeof path, "%s/%s", libdir, libs[i]);
        if (stat(path, &st) == 0) sum += st.st_size;
        else { shim_log("  MISSING: %s\n", path); missing++; }
    }
    u64 total = info(InfoType_TotalMemorySize), used = info(InfoType_UsedMemorySize);
    unsigned long long free_mb = (total - used) >> 20;
    shim_log("preflight: %zu libs, %llu MiB on disk (loader needs roughly 2x: staging + mapped), %llu MiB free%s\n", nlibs,
             sum >> 20, free_mb, (sum >> 20) * 2 > free_mb ? "  ** LOW MEMORY **" : "");
    if (missing) shim_log("preflight: %d libraries missing -- copy sdcard/switch/steamlink/lib/*.so to the SD card\n", missing);
    return missing;
}
