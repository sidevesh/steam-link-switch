// The few choices that are ours rather than Steam Link's, and the little menu that changes them.
// No Switch or SDL dependency.
#pragma once
#include <stdbool.h>

typedef struct { bool motion, rumble, labels, steam_combo, hints; } Settings;
extern Settings g_settings;

#define SETTINGS_ROWS 5
const char *settings_name(int row);
const char *settings_value(int row);

void settings_load(const char *path); // missing file or entries: the defaults
void settings_save(void);             // to the path last loaded

enum { MENU_UP = 1, MENU_DOWN = 2, MENU_CHANGE = 4, MENU_CLOSE = 8 };
typedef struct { bool open; int row; unsigned held; } SettingsMenu;
void settings_menu_open(SettingsMenu *m, unsigned held); // `held`: ignored until released
void settings_menu_input(SettingsMenu *m, unsigned keys); // closing saves
