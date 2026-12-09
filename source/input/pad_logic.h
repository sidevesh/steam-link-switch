// Controller decisions with no Switch or SDL dependency, so they can be tested on a PC.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define PAD_SLOTS 8

typedef enum { PAD_NONE, PAD_PRO, PAD_DUAL, PAD_HANDHELD, PAD_JOY_LEFT, PAD_JOY_RIGHT } PadKind;

// libnx HidNpadButton bit positions (checked against libnx in pads.c).
enum { NX_A, NX_B, NX_X, NX_Y, NX_STICKL, NX_STICKR, NX_L, NX_R, NX_ZL, NX_ZR, NX_PLUS, NX_MINUS,
       NX_LEFT, NX_UP, NX_RIGHT, NX_DOWN, NX_LSL = 24, NX_LSR, NX_RSL, NX_RSR };

// SDL_GamepadButton / SDL_GamepadAxis order (checked against SDL in pads.c). Buttons are positional.
enum { GP_SOUTH, GP_EAST, GP_WEST, GP_NORTH, GP_BACK, GP_GUIDE, GP_START, GP_LSTICK, GP_RSTICK,
       GP_LSHOULDER, GP_RSHOULDER, GP_DUP, GP_DDOWN, GP_DLEFT, GP_DRIGHT, GP_BUTTONS };
enum { GP_LX, GP_LY, GP_RX, GP_RY, GP_LT, GP_RT, GP_AXES };

typedef struct { uint64_t buttons; int32_t lx, ly, rx, ry; } PadRaw; // libnx conventions: stick up is +y
typedef struct { uint32_t buttons; int16_t axes[GP_AXES]; } PadOut;  // SDL conventions: stick down is +y

void pad_neutral(PadOut *out);
void pad_map(PadKind kind, const PadRaw *in, PadOut *out);
// Turn a Switch sensor vector into SDL's axes (x right, y out of the face, z towards the player), allowing
// for a Joy-Con held sideways. Same axes as Moonlight-Switch; the accelerometer also needs its sign flipped.
void pad_motion_axes(PadKind kind, const float sensor[3], float out[3]);

static inline bool pad_is_single(PadKind kind) { return kind == PAD_JOY_LEFT || kind == PAD_JOY_RIGHT; }
// The buttons a virtual controller says it has. A sideways Joy-Con has no Back, and saying so matters:
// holding Back opens Steam Link's stream menu, or Start on a controller without one.
static inline uint32_t pad_button_mask(PadKind kind) {
    return ((1u << GP_BUTTONS) - 1) & ~(pad_is_single(kind) ? 1u << GP_BACK : 0u);
}
// A and B, and X and Y, trade places, so the printed letters match what games expect.
uint32_t pad_swap_face(uint32_t buttons);
// L + R + both halves of the Steam button combo (SL + SR on a single Joy-Con) opens the settings.
bool pad_settings_chord(PadKind kind, uint32_t buttons);

// Minus+Plus pressed together become the Steam (guide) button. A single press of either is delayed
// by PAD_COMBO_MS to see whether the other follows. A single Joy-Con has only one of the two, so
// there the partner is the stick click.
#define PAD_COMBO_MS 100
#define PAD_TAP_MS 50
typedef struct { uint8_t state, first; uint64_t since; } PadCombo;
uint32_t pad_combo(PadCombo *c, PadKind kind, uint32_t buttons, uint64_t now_ms);

// What to do when controllers appear, vanish or change style.
#define PAD_SETTLE_MS 500
typedef struct {
    PadKind applied[PAD_SLOTS], seen[PAD_SLOTS];
    uint64_t changed_at;
    int phase;
    bool started, after_applet;
} PadManager;

typedef struct {
    unsigned changed;  // bit per slot: `applied` changed, so replace that virtual controller
    bool forward;      // false: send neutral input
    bool open_applet;  // a player lost their controller: show the system Controllers screen
} PadStep;

PadStep pad_manager_step(PadManager *m, const PadKind now[PAD_SLOTS], uint64_t now_ms,
                         bool any_held, bool applet_active, bool in_focus);
