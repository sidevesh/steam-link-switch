// Plays the part of the Android "SteamLink" activity: prepares what Java would, then runs libmain.
#pragma once
#include "loader/elfload.h"
#include "handoff.h"

// The Java methods both activities call. The two callbacks are the menus' (may be NULL).
void stream_install_java_ops(void (*start_streaming)(int, const char *const *, int), void (*shell_complete)(void));

// Returns the stream's result, or -1 if it could not be started. As on Android, the client stays loaded
// and can be run again.
int stream_run(ElfLoader *loader, const StreamRequest *request);
