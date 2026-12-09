// The app proper: Valve's menus on screen, starting streams from them and coming back.
#pragma once
#include <stdbool.h>

#include "loader/elfload.h"

// Runs until the app is closed. False if the menus could not be started.
bool menus_run(ElfLoader *loader);
