#include "path_map.h"

#include <stdio.h>
#include <string.h>

static char g_fonts[PATH_MAP_MAX / 2];

void path_map_set_fonts(const char *dir) { snprintf(g_fonts, sizeof g_fonts, "%s", dir ? dir : ""); }

const char *path_map(const char *path, char *buf) {
    // A path that has "sdmc:" somewhere inside is a folder name with the current folder wrongly put in front;
    // only what starts at the last "sdmc:" means anything to the system (and the system crashes on the rest).
    if (path) {
        const char *last = NULL;
        for (const char *p = strstr(path, "sdmc:"); p; p = strstr(p + 1, "sdmc:")) last = p;
        if (last && last != path) path = last;
    }
    static const char k_android[] = "/system/fonts";
    const size_t n = sizeof k_android - 1;
    if (!path || !g_fonts[0] || strncmp(path, k_android, n) || (path[n] && path[n] != '/')) return path;
    const int len = snprintf(buf, PATH_MAP_MAX, "%s%s", g_fonts, path + n);
    return len > 0 && len < PATH_MAP_MAX ? buf : path;
}
