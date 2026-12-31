// One scripted controller for source/input/pads.c, so Valve's menus can be driven by buttons on the PC.
// PAD=pro|dual|handheld|left|right picks the controller; PAD=left,right is two Joy-Cons held separately; PRESS="seconds:name;..." presses its buttons.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <switch.h>
#include <time.h>

#include "input/controller_applet.h"
#include "ui/overlay.h"

static u64 g_buttons;
static s32 g_stick_x, g_stick_y;

static double now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

// Holds a button, or pushes the stick, for `length` seconds.
static double g_release;
void pad_host_press(const char *name, double length) {
    static const struct { const char *name; int bit, x, y; } k[] = {
        { "a", 0, 0, 0 }, { "b", 1, 0, 0 }, { "x", 2, 0, 0 }, { "y", 3, 0, 0 }, { "l", 6, 0, 0 }, { "r", 7, 0, 0 },
        { "plus", 10, 0, 0 }, { "minus", 11, 0, 0 }, { "left", 12, 0, 0 }, { "up", 13, 0, 0 }, { "right", 14, 0, 0 },
        { "down", 15, 0, 0 }, { "stickleft", -1, -30000, 0 }, { "stickright", -1, 30000, 0 },
        { "stickup", -1, 0, 30000 }, { "stickdown", -1, 0, -30000 }, { "steam", -2, 0, 0 },
    };
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++)
        if (!strcmp(name, k[i].name)) {
            g_buttons = k[i].bit >= 0 ? BITL(k[i].bit) : k[i].bit == -2 ? BITL(10) | BITL(11) : 0; // steam: Plus and Minus
            g_stick_x = k[i].x;
            g_stick_y = k[i].y;
        }
    fprintf(stderr, "press %s\n", name);
    g_release = now() + length;
}

// Called by the harness's loop: lets go when it is time, and plays PRESS (each press lasts 150 ms).
void pad_host_script(double seconds) {
    static const char *next;
    static int started;
    if (!started) { next = getenv("PRESS"); started = 1; }
    if (g_release && now() >= g_release) { g_buttons = 0; g_stick_x = g_stick_y = 0; g_release = 0; }
    double at;
    char name[16];
    int used = 0;
    if (!next || sscanf(next, "%lf:%15[a-z]%n", &at, name, &used) != 2 || seconds < at) return;
    pad_host_press(name, 0.15);
    next += used;
    if (*next == ';') next++;
}

void pad_host_init(PadState *pad, int id) { pad->slot = id; }
void padConfigureInput(u32 players, u32 styles) { (void)players; (void)styles; }
void hidSetNpadJoyHoldType(int type) { (void)type; }
void padUpdate(PadState *pad) { (void)pad; }
// the kind of controller in a slot: PAD holds one name per player, separated by commas
static const char *pad_kind(int slot, int *count) {
    static char list[64];
    static double start;
    if (!start) start = now();
    // PADSWAP="12:left,right" changes the controllers to that list after 12 seconds
    const char *swap = getenv("PADSWAP");
    const char *use = getenv("PAD") ? getenv("PAD") : "pro";
    double after;
    if (swap && sscanf(swap, "%lf:", &after) == 1 && now() - start >= after) use = strchr(swap, ':') + 1;
    snprintf(list, sizeof list, "%s", use);
    int n = 0;
    char *kind = NULL, *save = NULL;
    for (char *t = strtok_r(list, ",", &save); t; t = strtok_r(NULL, ",", &save), n++)
        if (n == slot) kind = t;
    if (count) *count = n;
    return kind;
}
bool padIsConnected(const PadState *pad) { int n; return pad_kind(pad->slot, &n) != NULL; }
u32 padGetStyleSet(const PadState *pad) {
    const char *kind = pad_kind(pad->slot, NULL);
    if (!kind) return 0;
    return !strcmp(kind, "dual") ? HidNpadStyleTag_NpadJoyDual : !strcmp(kind, "handheld") ? HidNpadStyleTag_NpadHandheld
         : !strcmp(kind, "left") ? HidNpadStyleTag_NpadJoyLeft : !strcmp(kind, "right") ? HidNpadStyleTag_NpadJoyRight
         : HidNpadStyleTag_NpadFullKey;
}
u32 padGetAttributes(const PadState *pad) { (void)pad; return 0; }
u64 padGetButtons(const PadState *pad) { return padIsConnected(pad) ? g_buttons : 0; }
HidAnalogStickState padGetStickPos(const PadState *pad, unsigned stick) {
    // the one stick the script moves: the left one, or the only one of a right Joy-Con
    const bool mine = padIsConnected(pad) && stick == (padGetStyleSet(pad) == HidNpadStyleTag_NpadJoyRight);
    return (HidAnalogStickState){ mine ? g_stick_x : 0, mine ? g_stick_y : 0 };
}
Result hidInitializeVibrationDevices(HidVibrationDeviceHandle *h, s32 n, HidNpadIdType id, HidNpadStyleTag style) { (void)h; (void)n; (void)id; (void)style; return 1; }
Result hidSendVibrationValues(const HidVibrationDeviceHandle *h, const HidVibrationValue *v, s32 n) { (void)h; (void)v; (void)n; return 0; }
Result hidGetSixAxisSensorHandles(HidSixAxisSensorHandle *h, s32 n, HidNpadIdType id, HidNpadStyleTag style) { (void)h; (void)n; (void)id; (void)style; return 1; }
Result hidStartSixAxisSensor(HidSixAxisSensorHandle h) { (void)h; return 0; }
Result hidStopSixAxisSensor(HidSixAxisSensorHandle h) { (void)h; return 0; }
size_t hidGetSixAxisSensorStates(HidSixAxisSensorHandle h, HidSixAxisSensorState *s, size_t n) { (void)h; (void)s; (void)n; return 0; }
int appletGetFocusState(void) { return AppletFocusState_InFocus; }

// The parts of the app around pads.c that the harness does without.
Result controller_applet_begin(ControllerApplet *a, int max_players) { (void)a; (void)max_players; return 1; }
bool controller_applet_poll(ControllerApplet *a, Result *rc) { (void)a; (void)rc; return false; }
void overlay_hint(PadKind kind) { (void)kind; }
bool overlay_settings_open(void) { return false; }
void overlay_open_settings(unsigned held) { (void)held; }
void overlay_settings_input(unsigned keys) { (void)keys; }
void overlay_draw(SDL_Renderer *r) { (void)r; }
