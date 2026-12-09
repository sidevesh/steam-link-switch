// The patched SDL_switchtouch.c fed with scripted panel states; checks the finger events it sends.
#include <stddef.h>
#include <stdio.h>
#include "SDL_internal.h"
#include <switch.h>

void SWITCH_InitTouch(void);
void SWITCH_PollTouch(Uint64 timestamp);

static char g_trace[512];
static HidTouchScreenState g_panel;
static void note(char kind, SDL_FingerID f, float x) {
    sprintf(g_trace + strlen(g_trace), "%c%d@%d ", kind, (int)f, (int)(x * 1280 + 0.5f));
}
SDL_Window *SDL_GetKeyboardFocus(void) { return (SDL_Window *)1; }
int SDL_AddTouch(SDL_TouchID i, int t, const char *n) { (void)i; (void)t; (void)n; return 0; }
void SDL_DelTouch(SDL_TouchID i) { (void)i; }
bool SDL_SetHintWithPriority(const char *n, const char *v, int p) { (void)n; (void)v; (void)p; return true; }
void hidInitializeTouchScreen(void) {}
size_t hidGetTouchScreenStates(HidTouchScreenState *s, size_t n) { (void)n; *s = g_panel; return 1; }
void SDL_SendTouch(Uint64 ts, SDL_TouchID i, SDL_FingerID f, SDL_Window *w, SDL_EventType type, float x, float y, float p) {
    (void)ts; (void)i; (void)w; (void)y; (void)p;
    note(type == SDL_EVENT_FINGER_DOWN ? 'D' : type == SDL_EVENT_FINGER_UP ? 'U' : '?', f, x);
}
void SDL_SendTouchMotion(Uint64 ts, SDL_TouchID i, SDL_FingerID f, SDL_Window *w, float x, float y, float p) {
    (void)ts; (void)i; (void)w; (void)y; (void)p;
    note('M', f, x);
}

static bool g_blocked; // the application's panel is open
bool slink_touch_blocked(void) { return g_blocked; }

static int g_fail;
// panel contents as {id,x} pairs
static void frame(const char *label, int n, const int (*t)[2], const char *want) {
    g_panel.count = n;
    for (int i = 0; i < n; i++) g_panel.touches[i] = (HidTouchState){ (uint32_t)t[i][0], (uint32_t)t[i][1], 100 };
    g_trace[0] = 0;
    SWITCH_PollTouch(0);
    if (!strcmp(g_trace, want)) printf("ok   %s\n", label);
    else { printf("FAIL %s\n  want: %s\n  got:  %s\n", label, want, g_trace); g_fail++; }
}
#define F(...) (const int[][2]){ __VA_ARGS__ }

int main(void) {
    SWITCH_InitTouch();
    frame("tap: down", 1, F({0, 10}), "D1@10 ");
    frame("held still: nothing", 1, F({0, 10}), "");
    frame("tap: up", 0, F({0, 0}), "U1@10 ");
    frame("drag: down", 1, F({0, 100}), "D1@100 ");
    frame("drag: move", 1, F({0, 120}), "M1@120 ");
    frame("second finger", 2, F({0, 120}, {1, 500}), "D2@500 ");
    frame("both move", 2, F({0, 130}, {1, 510}), "M1@130 M2@510 ");
    frame("first lifts", 1, F({1, 510}), "U1@130 ");
    frame("one lifts as another lands", 1, F({2, 700}), "D3@700 U2@510 ");
    frame("last lifts", 0, F({0, 0}), "U3@700 ");
    frame("panel: down", 1, F({0, 50}), "D1@50 ");
    g_blocked = true;
    frame("panel opens: finger is lifted", 1, F({0, 50}), "U1@50 ");
    frame("panel open: nothing sent", 2, F({0, 60}, {1, 90}), "");
    g_blocked = false;
    frame("panel closed: touching again", 1, F({1, 90}), "D2@90 ");
    printf("touch: %s (%d failures)\n", g_fail ? "FAILED" : "ALL PASSED", g_fail);
    return g_fail != 0;
}
