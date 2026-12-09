// Driving the harness while it runs, and running the stream in it as the app does.
#pragma once
#include "loader/elfload.h"

void live_start(ElfLoader *loader);  // before the menus start
void live_pump(void);                // from whichever loop is running
void live_run_stream(void);          // runs a stream the menus have asked for, and returns when it ends
int live_quit(void);                 // "quit" has been asked for
