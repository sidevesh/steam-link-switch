// The Switch "Controllers" (controller support) applet, launched WITHOUT blocking the caller.
//
// libnx's hidLaShowControllerSupport() blocks only because it calls appletHolderStart() and then
// immediately appletHolderJoin(). Here the two are split: begin() starts the applet and returns, and
// poll() checks appletHolderCheckFinished() so the caller's loop keeps running.
#pragma once
#include <stdbool.h>
#include <switch.h>

typedef struct {
    AppletHolder holder;
    bool active;
} ControllerApplet;

Result controller_applet_begin(ControllerApplet *a, int max_players);
// Returns true once the applet has closed (and releases it); *rc receives the outcome.
bool controller_applet_poll(ControllerApplet *a, Result *rc);
