#include <stdio.h>
#include <string.h>
#include "input/pad_logic.h"

static int g_fail;
#define CHECK(label, c) do { if (c) printf("ok   %s\n", label); else { printf("FAIL %s (line %d)\n", label, __LINE__); g_fail++; } } while (0)
#define BTN(x) (1ull << (x))
#define GP(x) (1u << (x))

static PadOut map(PadKind k, uint64_t buttons, int lx, int ly, int rx, int ry) {
    PadRaw in = { buttons, lx, ly, rx, ry };
    PadOut o;
    pad_map(k, &in, &o);
    return o;
}

static void mapping(void) {
    PadOut o = map(PAD_PRO, BTN(NX_B), 0, 32767, -32767, 0);
    CHECK("pro: B is the bottom button", o.buttons == GP(GP_SOUTH));
    CHECK("pro: stick up is negative y", o.axes[GP_LY] == -32767 && o.axes[GP_RX] == -32767);
    CHECK("pro: triggers rest at minimum", o.axes[GP_LT] == INT16_MIN && o.axes[GP_RT] == INT16_MIN);
    o = map(PAD_DUAL, BTN(NX_ZR) | BTN(NX_PLUS) | BTN(NX_UP), 0, 0, 0, 0);
    CHECK("pair: ZR trigger, plus, d-pad", o.axes[GP_RT] == INT16_MAX && o.buttons == (GP(GP_START) | GP(GP_DUP)));
    o = map(PAD_JOY_LEFT, BTN(NX_LEFT) | BTN(NX_LSL), 0, 32767, 0, 0);
    CHECK("left joy-con sideways: d-pad left is bottom button, SL is L", o.buttons == (GP(GP_SOUTH) | GP(GP_LSHOULDER)));
    CHECK("left joy-con sideways: physical up pushes left", o.axes[GP_LX] == -32767 && o.axes[GP_LY] == 0);
    o = map(PAD_JOY_LEFT, 0, 32767, 0, 0, 0);
    CHECK("left joy-con sideways: physical right pushes up", o.axes[GP_LX] == 0 && o.axes[GP_LY] == -32767);
    o = map(PAD_JOY_RIGHT, BTN(NX_A) | BTN(NX_RSR), 0, 0, 0, 32767);
    CHECK("right joy-con sideways: A is bottom button, SR is R", o.buttons == (GP(GP_SOUTH) | GP(GP_RSHOULDER)));
    CHECK("right joy-con sideways: physical up pushes right", o.axes[GP_LX] == 32767 && o.axes[GP_LY] == 0);
    o = map(PAD_JOY_RIGHT, 0, 0, 0, INT16_MIN, INT16_MIN);
    CHECK("extreme stick values stay in range", o.axes[GP_LX] == INT16_MIN && o.axes[GP_LY] == INT16_MIN);
}

static void combo(void) {
    const uint32_t back = GP(GP_BACK), start = GP(GP_START), guide = GP(GP_GUIDE), a = GP(GP_SOUTH);
    PadCombo c = { 0 };
    CHECK("minus alone is held back at first", pad_combo(&c, PAD_PRO, back | a, 0) == a);
    CHECK("plus follows: only the Steam button", pad_combo(&c, PAD_PRO, back | start | a, 40) == (guide | a));
    CHECK("stays while both held", pad_combo(&c, PAD_PRO, back | start, 400) == guide);
    CHECK("one released: other is swallowed", pad_combo(&c, PAD_PRO, back, 420) == 0 && pad_combo(&c, PAD_PRO, back, 900) == 0);
    CHECK("then both released: back to normal", pad_combo(&c, PAD_PRO, 0, 950) == 0);
    CHECK("short tap of plus: nothing yet", pad_combo(&c, PAD_PRO, start, 1000) == 0);
    CHECK("short tap of plus: delivered on release", pad_combo(&c, PAD_PRO, 0, 1030) == start);
    CHECK("short tap of plus: lasts a moment", pad_combo(&c, PAD_PRO, 0, 1050) == start);
    CHECK("short tap of plus: then released", pad_combo(&c, PAD_PRO, 0, 1100) == 0);
    pad_combo(&c, PAD_PRO, back, 2000);
    CHECK("holding minus passes it through (Steam Link's overlay)", pad_combo(&c, PAD_PRO, back, 2000 + PAD_COMBO_MS) == back);
    CHECK("plus pressed late is not a combo", pad_combo(&c, PAD_PRO, back | start, 2600) == (back | start));
    pad_combo(&c, PAD_PRO, 0, 2700);
    CHECK("single joy-con: start + stick click", pad_combo(&c, PAD_JOY_LEFT, start | GP(GP_LSTICK), 3000) == guide);
}

typedef struct { PadManager m; PadKind now[PAD_SLOTS]; uint64_t t; bool held, applet, focus; int applets; unsigned changed; PadStep s; } Sim;
static void run(Sim *x, int ms) {
    x->changed = 0;
    for (int i = 0; i < ms; i += 16, x->t += 16) {
        x->s = pad_manager_step(&x->m, x->now, x->t, x->held, x->applet, x->focus);
        x->changed |= x->s.changed;
        if (x->s.open_applet) { x->applets++; x->applet = true; x->focus = false; }
    }
}
static void close_applet(Sim *x) { x->applet = false; x->focus = true; }

static void manager(void) {
    Sim x = { .focus = true };
    x.now[0] = PAD_HANDHELD;
    run(&x, 100);
    CHECK("start: attaches at once and forwards", x.changed == 1 && x.s.forward && !x.applets);

    x.now[0] = PAD_NONE; run(&x, 200);
    CHECK("change: input goes neutral immediately", !x.s.forward && !x.changed);
    x.now[0] = PAD_DUAL; run(&x, 1000);
    CHECK("joy-cons detached from console: swap, no screen", x.changed == 1 && !x.applets && x.s.forward);

    x.now[0] = PAD_NONE; run(&x, 200); x.now[0] = PAD_DUAL; run(&x, 1000);
    CHECK("brief dropout: nothing changes", !x.changed && !x.applets && x.s.forward);

    x.now[1] = PAD_PRO; run(&x, 1000);
    CHECK("second player joins: added without a screen", x.changed == 2 && !x.applets && x.s.forward);

    x.now[1] = PAD_NONE; run(&x, 1000);
    CHECK("second player lost: screen opens, input stops", x.applets == 1 && !x.s.forward && x.changed == 2);
    run(&x, 3000);
    CHECK("waits while the screen is up", x.applets == 1 && !x.s.forward);
    close_applet(&x); x.held = true; run(&x, 1000);
    CHECK("closed but a button still held: still no input", !x.s.forward);
    x.held = false; run(&x, 100);
    CHECK("released: input resumes, screen not reopened", x.s.forward && x.applets == 1);

    x.now[0] = PAD_NONE; run(&x, 1000);
    CHECK("only controller lost: screen opens", x.applets == 2);
    x.now[0] = PAD_JOY_LEFT; x.now[1] = PAD_JOY_RIGHT; run(&x, 200);
    close_applet(&x); run(&x, 1000);
    CHECK("two single joy-cons chosen there: both attached", x.s.forward && x.m.applied[0] == PAD_JOY_LEFT && x.m.applied[1] == PAD_JOY_RIGHT);

    x.now[0] = x.now[1] = PAD_NONE; run(&x, 1000); close_applet(&x); run(&x, 1500);
    CHECK("cancelled with nothing connected: no loop", x.applets == 3);

    x.now[0] = PAD_PRO; run(&x, 1000);
    CHECK("controller returns later", x.s.forward && x.m.applied[0] == PAD_PRO && x.applets == 3);
    x.focus = false; run(&x, 100);
    CHECK("no input while something covers the app", !x.s.forward);
}

int main(void) {
    mapping();
    combo();
    manager();
    const float in[3] = { 1, 2, 3 };
    float v[3];
    pad_motion_axes(PAD_PRO, in, v);
    CHECK("motion axes: full controller", v[0] == 1 && v[1] == 3 && v[2] == -2);
    pad_motion_axes(PAD_JOY_LEFT, in, v);
    CHECK("motion axes: sideways left joy-con", v[0] == -2 && v[1] == 1 && v[2] == 3);
    pad_motion_axes(PAD_JOY_RIGHT, in, v);
    CHECK("motion axes: sideways right joy-con", v[0] == 2 && v[1] == -1 && v[2] == 3);
    CHECK("label layout swaps A/B and X/Y only",
          pad_swap_face(GP(GP_SOUTH) | GP(GP_NORTH) | GP(GP_START)) == (GP(GP_EAST) | GP(GP_WEST) | GP(GP_START)));
    const uint32_t chord = GP(GP_LSHOULDER) | GP(GP_RSHOULDER) | GP(GP_START) | GP(GP_BACK);
    CHECK("settings: L + R + Minus + Plus", pad_settings_chord(PAD_PRO, chord) && !pad_settings_chord(PAD_PRO, chord & ~GP(GP_BACK)));
    CHECK("settings on a single joy-con: SL + SR + Plus + stick",
          pad_settings_chord(PAD_JOY_RIGHT, (chord & ~GP(GP_BACK)) | GP(GP_LSTICK)));
    printf("controllers: %s (%d failures)\n", g_fail ? "FAILED" : "ALL PASSED", g_fail);
    CHECK("a single Joy-Con declares no Back, so its stream menu button is Start",
          !(pad_button_mask(PAD_JOY_LEFT) & GP(GP_BACK)) && (pad_button_mask(PAD_JOY_LEFT) & GP(GP_START)) &&
          (pad_button_mask(PAD_JOY_RIGHT) & GP(GP_GUIDE)) && (pad_button_mask(PAD_DUAL) & GP(GP_BACK)));
    return g_fail != 0;
}
