// "Start streaming" and back again.
//
// On Android the menus call SteamShellActivity.startStreaming(args), which opens the streaming
// activity and blocks until it reports a result. Here the menu thread posts the request and blocks,
// the main thread takes it, runs the stream and posts the result.
#pragma once
#include <stdbool.h>

#define HANDOFF_MAX_ARGS 64

typedef struct {
    int argc;
    char *argv[HANDOFF_MAX_ARGS + 1];
    int flags;
} StreamRequest;

int handoff_request(int argc, const char *const *argv, int flags); // menu thread; returns the result
bool handoff_take(StreamRequest *out);                             // main thread; false if nothing waits
void handoff_finish(int result);                                   // main thread
void handoff_release(StreamRequest *r);
