#pragma once
#include <stddef.h>

// Logs firmware/CFW versions, which JIT syscalls the loader environment hints, process memory and
// address-space sizes, and a heap/VA probe. Run once at start so even a crash leaves useful context.
void diag_log_environment(void);

// Logs the size of the libraries about to be loaded against free memory. Returns how many are missing.
int diag_preflight(const char *libdir, const char *const *libs, size_t nlibs);
