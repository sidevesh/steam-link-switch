// Android folders the guest has hard-coded, redirected to where we keep their contents.
#pragma once

// Android's font folder (Qt's plugin ignores any setting and reads /system/fonts).
void path_map_set_fonts(const char *dir);
// `path`, or its redirected form written into `buf` (PATH_MAP_MAX bytes).
#define PATH_MAP_MAX 512
const char *path_map(const char *path, char *buf);
