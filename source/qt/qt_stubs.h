// What Qt's Android plugin imports but does not need for the menus, which paint in software:
// a pretend EGL display (Qt insists on one at start-up), no-op GL, no APK assets, no Java bitmaps.
// Shared by the Switch build and the PC harness.
#pragma once
#include <stddef.h>

#include "../shim/shim.h"

extern const ShimSym g_shim_qt[];
extern const size_t g_shim_qt_count;
// A no-op for any glXxx name, else NULL.
void *qt_stub_gl(const char *name);
