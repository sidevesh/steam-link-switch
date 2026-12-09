#include "settings.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#define DEFAULTS { .motion = true, .rumble = true, .labels = false, .steam_combo = true, .hints = true }
Settings g_settings = DEFAULTS;

static const struct { const char *key, *name, *on, *off; size_t field; } k_rows[SETTINGS_ROWS] = {
    { "motion", "Motion controls", "When the PC asks", "Off", offsetof(Settings, motion) },
    { "rumble", "Rumble", "On", "Off", offsetof(Settings, rumble) },
    { "labels", "A B X Y buttons", "Match the letters", "Match the position", offsetof(Settings, labels) },
    { "steam_combo", "Minus + Plus", "Steam button", "Sent as they are", offsetof(Settings, steam_combo) },
    { "hints", "Button hints", "On", "Off", offsetof(Settings, hints) },
};
static char g_path[256];

static bool *field(int row) { return (bool *)((char *)&g_settings + k_rows[row].field); }
const char *settings_name(int row) { return k_rows[row].name; }
const char *settings_value(int row) { return *field(row) ? k_rows[row].on : k_rows[row].off; }

void settings_load(const char *path) {
    snprintf(g_path, sizeof g_path, "%s", path);
    g_settings = (Settings)DEFAULTS;
    FILE *f = fopen(path, "r");
    if (!f) return;
    char line[64], key[32];
    int value;
    while (fgets(line, sizeof line, f))
        if (sscanf(line, "%31[^=]=%d", key, &value) == 2)
            for (int i = 0; i < SETTINGS_ROWS; i++)
                if (!strcmp(key, k_rows[i].key)) *field(i) = value != 0;
    fclose(f);
}

void settings_save(void) {
    FILE *f = g_path[0] ? fopen(g_path, "w") : NULL;
    if (!f) return;
    for (int i = 0; i < SETTINGS_ROWS; i++) fprintf(f, "%s=%d\n", k_rows[i].key, *field(i));
    fclose(f);
}

void settings_menu_open(SettingsMenu *m, unsigned held) { *m = (SettingsMenu){ true, 0, held }; }

void settings_menu_input(SettingsMenu *m, unsigned keys) {
    const unsigned pressed = keys & ~m->held;
    m->held = keys;
    if (!m->open) return;
    if (pressed & MENU_UP) m->row = (m->row + SETTINGS_ROWS - 1) % SETTINGS_ROWS;
    if (pressed & MENU_DOWN) m->row = (m->row + 1) % SETTINGS_ROWS;
    if (pressed & MENU_CHANGE) *field(m->row) = !*field(m->row);
    if (pressed & MENU_CLOSE) { m->open = false; settings_save(); }
}
