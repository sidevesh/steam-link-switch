#include <stdio.h>
#include <string.h>
#include "ui/settings.h"

static int g_fail;
#define CHECK(label, c) do { if (c) printf("ok   %s\n", label); else { printf("FAIL %s (line %d)\n", label, __LINE__); g_fail++; } } while (0)

int main(void) {
    remove("settings.txt");
    settings_load("settings.txt");
    CHECK("defaults", g_settings.motion && g_settings.rumble && !g_settings.labels && g_settings.steam_combo && g_settings.hints);

    SettingsMenu m;
    settings_menu_open(&m, MENU_CLOSE);
    settings_menu_input(&m, MENU_CLOSE);
    CHECK("buttons already held when it opens are ignored", m.open);
    settings_menu_input(&m, 0);
    settings_menu_input(&m, MENU_DOWN);
    settings_menu_input(&m, MENU_DOWN);
    CHECK("a held direction moves once", m.row == 1);
    settings_menu_input(&m, 0);
    settings_menu_input(&m, MENU_CHANGE);
    CHECK("A changes the selected row", !g_settings.rumble && !strcmp(settings_value(1), "Off"));
    settings_menu_input(&m, 0);
    settings_menu_input(&m, MENU_UP);
    settings_menu_input(&m, 0);
    settings_menu_input(&m, MENU_UP);
    CHECK("moving up wraps around", m.row == SETTINGS_ROWS - 1);
    settings_menu_input(&m, 0);
    settings_menu_input(&m, MENU_CLOSE);
    CHECK("B closes", !m.open);

    g_settings.rumble = true;
    settings_load("settings.txt");
    CHECK("closing saved the change", !g_settings.rumble && g_settings.motion);

    FILE *f = fopen("settings.txt", "w");
    fputs("junk\nunknown=1\nlabels=1\n", f);
    fclose(f);
    settings_load("settings.txt");
    CHECK("unknown lines are skipped", g_settings.labels && g_settings.rumble);

    printf("settings: %s (%d failures)\n", g_fail ? "FAILED" : "ALL PASSED", g_fail);
    return g_fail != 0;
}
