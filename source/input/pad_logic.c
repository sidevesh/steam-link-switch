#include "pad_logic.h"

#include <string.h>

void pad_neutral(PadOut *out) {
    memset(out, 0, sizeof *out);
    out->axes[GP_LT] = out->axes[GP_RT] = INT16_MIN; // released trigger
}

static int16_t clamp16(int32_t v) { return v > INT16_MAX ? INT16_MAX : v < INT16_MIN ? INT16_MIN : (int16_t)v; }

typedef struct { uint8_t from, to; } Map;

static void map_buttons(const PadRaw *in, PadOut *out, const Map *m, int n) {
    for (int i = 0; i < n; i++)
        if (in->buttons & (1ull << m[i].from)) out->buttons |= 1u << m[i].to;
}

void pad_map(PadKind kind, const PadRaw *in, PadOut *out) {
    pad_neutral(out);
    if (kind == PAD_NONE) return;

    if (kind == PAD_JOY_LEFT) { // held sideways, rail up: the d-pad becomes the face buttons
        static const Map m[] = { { NX_LEFT, GP_SOUTH }, { NX_DOWN, GP_EAST }, { NX_UP, GP_WEST }, { NX_RIGHT, GP_NORTH },
                                 { NX_LSL, GP_LSHOULDER }, { NX_LSR, GP_RSHOULDER }, { NX_MINUS, GP_START }, { NX_STICKL, GP_LSTICK } };
        map_buttons(in, out, m, sizeof m / sizeof m[0]);
        out->axes[GP_LX] = clamp16(-in->ly);
        out->axes[GP_LY] = clamp16(-in->lx);
        return;
    }
    if (kind == PAD_JOY_RIGHT) {
        static const Map m[] = { { NX_A, GP_SOUTH }, { NX_X, GP_EAST }, { NX_B, GP_WEST }, { NX_Y, GP_NORTH },
                                 { NX_RSL, GP_LSHOULDER }, { NX_RSR, GP_RSHOULDER }, { NX_PLUS, GP_START }, { NX_STICKR, GP_LSTICK } };
        map_buttons(in, out, m, sizeof m / sizeof m[0]);
        out->axes[GP_LX] = clamp16(in->ry);
        out->axes[GP_LY] = clamp16(in->rx);
        return;
    }

    static const Map m[] = { { NX_B, GP_SOUTH }, { NX_A, GP_EAST }, { NX_Y, GP_WEST }, { NX_X, GP_NORTH },
                             { NX_MINUS, GP_BACK }, { NX_PLUS, GP_START }, { NX_STICKL, GP_LSTICK }, { NX_STICKR, GP_RSTICK },
                             { NX_L, GP_LSHOULDER }, { NX_R, GP_RSHOULDER }, { NX_UP, GP_DUP }, { NX_DOWN, GP_DDOWN },
                             { NX_LEFT, GP_DLEFT }, { NX_RIGHT, GP_DRIGHT } };
    map_buttons(in, out, m, sizeof m / sizeof m[0]);
    out->axes[GP_LX] = clamp16(in->lx);
    out->axes[GP_LY] = clamp16(-in->ly);
    out->axes[GP_RX] = clamp16(in->rx);
    out->axes[GP_RY] = clamp16(-in->ry);
    if (in->buttons & (1ull << NX_ZL)) out->axes[GP_LT] = INT16_MAX;
    if (in->buttons & (1ull << NX_ZR)) out->axes[GP_RT] = INT16_MAX;
}

void pad_motion_axes(PadKind kind, const float s[3], float out[3]) {
    const float x = s[0], y = s[1], z = s[2];
    if (kind == PAD_JOY_LEFT) { out[0] = -y; out[1] = x; out[2] = z; }
    else if (kind == PAD_JOY_RIGHT) { out[0] = y; out[1] = -x; out[2] = z; }
    else { out[0] = x; out[1] = z; out[2] = -y; }
}

uint32_t pad_swap_face(uint32_t buttons) {
    const uint32_t face = (1u << GP_SOUTH) | (1u << GP_EAST) | (1u << GP_WEST) | (1u << GP_NORTH);
    uint32_t out = buttons & ~face;
    if (buttons & (1u << GP_SOUTH)) out |= 1u << GP_EAST;
    if (buttons & (1u << GP_EAST)) out |= 1u << GP_SOUTH;
    if (buttons & (1u << GP_WEST)) out |= 1u << GP_NORTH;
    if (buttons & (1u << GP_NORTH)) out |= 1u << GP_WEST;
    return out;
}

static uint32_t combo_pair(PadKind kind) { return (1u << GP_START) | (1u << (pad_is_single(kind) ? GP_LSTICK : GP_BACK)); }

bool pad_settings_chord(PadKind kind, uint32_t buttons) {
    const uint32_t all = combo_pair(kind) | (1u << GP_LSHOULDER) | (1u << GP_RSHOULDER);
    return (buttons & all) == all;
}

enum { C_IDLE, C_PENDING, C_HELD, C_COMBO, C_DRAIN, C_TAP };

uint32_t pad_combo(PadCombo *c, PadKind kind, uint32_t buttons, uint64_t now) {
    const bool single = pad_is_single(kind);
    const uint32_t a = 1u << GP_START;
    const uint32_t pair = combo_pair(kind), held = buttons & pair, rest = buttons & ~pair, guide = 1u << GP_GUIDE;

    switch (c->state) {
    case C_IDLE:
        if (held == pair) { c->state = C_COMBO; return rest | guide; }
        if (held) { c->state = C_PENDING; c->first = held == a ? GP_START : (single ? GP_LSTICK : GP_BACK); c->since = now; }
        return rest;
    case C_PENDING:
        if (held == pair) { c->state = C_COMBO; return rest | guide; }
        if (!held) { c->state = C_TAP; c->since = now; return rest | (1u << c->first); } // short press: send it now
        if (now - c->since >= PAD_COMBO_MS) { c->state = C_HELD; return buttons; }
        return rest;
    case C_HELD: // the window has passed: ordinary buttons until both are released
        if (!held) c->state = C_IDLE;
        return buttons;
    case C_COMBO:
        if (held == pair) return rest | guide;
        c->state = held ? C_DRAIN : C_IDLE;
        return rest;
    case C_DRAIN: // one of the two is still down after the combo: swallow it
        if (!held) c->state = C_IDLE;
        return rest;
    case C_TAP:
        if (now - c->since < PAD_TAP_MS) return rest | (1u << c->first);
        c->state = C_IDLE;
        return rest;
    }
    return buttons;
}

enum { M_RUNNING, M_SETTLING, M_APPLET, M_RELEASE };

static int players(const PadKind k[PAD_SLOTS]) {
    int n = 0;
    for (int i = 0; i < PAD_SLOTS; i++) n += k[i] != PAD_NONE;
    return n;
}

static unsigned apply(PadManager *m, const PadKind now[PAD_SLOTS]) {
    unsigned changed = 0;
    for (int i = 0; i < PAD_SLOTS; i++)
        if (m->applied[i] != now[i]) { m->applied[i] = now[i]; changed |= 1u << i; }
    return changed;
}

PadStep pad_manager_step(PadManager *m, const PadKind now[PAD_SLOTS], uint64_t now_ms,
                         bool any_held, bool applet_active, bool in_focus) {
    PadStep s = { 0 };
    const size_t bytes = sizeof m->applied;
    if (!m->started) {
        m->started = true;
        s.changed = apply(m, now);
        m->phase = M_RUNNING;
    }
    switch (m->phase) {
    case M_RUNNING:
        if (memcmp(now, m->applied, bytes)) { memcpy(m->seen, now, bytes); m->changed_at = now_ms; m->phase = M_SETTLING; }
        break;
    case M_SETTLING:
        if (memcmp(now, m->seen, bytes)) { memcpy(m->seen, now, bytes); m->changed_at = now_ms; break; }
        if (now_ms - m->changed_at < PAD_SETTLE_MS) break;
        if (!memcmp(now, m->applied, bytes) && !m->after_applet) { m->phase = M_RUNNING; break; } // it came back
        {
            // Docking or undocking Joy-Cons keeps the player count, so no screen is needed for that.
            const bool lost = players(now) < players(m->applied) || players(now) == 0;
            s.changed = apply(m, now);
            if (lost && !m->after_applet) { s.open_applet = true; m->phase = M_APPLET; }
            else m->phase = M_RELEASE;
            m->after_applet = false; // never reopen it for what the player chose in it
        }
        break;
    case M_APPLET:
        if (applet_active) break;
        memcpy(m->seen, now, bytes);
        m->changed_at = now_ms;
        m->after_applet = true;
        m->phase = M_SETTLING;
        break;
    case M_RELEASE:
        if (memcmp(now, m->applied, bytes)) { memcpy(m->seen, now, bytes); m->changed_at = now_ms; m->phase = M_SETTLING; }
        else if (!any_held && in_focus) m->phase = M_RUNNING;
        break;
    }
    s.forward = m->phase == M_RUNNING && in_focus;
    return s;
}
