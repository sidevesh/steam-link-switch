#include "pads.h"

#include <SDL3/SDL.h>
#include <string.h>
#include <switch.h>

#include "controller_applet.h"
#include "pad_logic.h"
#include "shim/shim.h"
#include "ui/overlay.h"

_Static_assert(HidNpadButton_A == BITL(NX_A) && HidNpadButton_Plus == BITL(NX_PLUS) && HidNpadButton_Minus == BITL(NX_MINUS) &&
               HidNpadButton_Down == BITL(NX_DOWN) && HidNpadButton_LeftSL == BITL(NX_LSL) && HidNpadButton_RightSR == BITL(NX_RSR),
               "libnx button bits");
_Static_assert((int)GP_SOUTH == (int)SDL_GAMEPAD_BUTTON_SOUTH && (int)GP_GUIDE == (int)SDL_GAMEPAD_BUTTON_GUIDE &&
               (int)GP_DRIGHT == (int)SDL_GAMEPAD_BUTTON_DPAD_RIGHT && (int)GP_RT == (int)SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, "SDL order");

typedef struct {
    PadState pad;
    SDL_JoystickID id;
    SDL_Joystick *joy;
    PadKind kind;
    PadCombo combo;
    HidSixAxisSensorHandle sensors[2]; // a Joy-Con pair has one in each
    int nsensors;
    bool sensor_on;                    // the PC asked for motion data
    HidVibrationDeviceHandle motors[2];
    int nmotors;
} Slot;

static Slot g_slots[PAD_SLOTS];
static PadManager g_manager;
static ControllerApplet g_applet;
static bool g_ready, g_wait_release;
static int g_hint_slot = -1; // show the button hint once this controller can be used

bool slink_pads_active(void) { return true; }

static HidNpadIdType npad_id(int slot, PadKind kind) {
    return kind == PAD_HANDHELD ? HidNpadIdType_Handheld : (HidNpadIdType)(HidNpadIdType_No1 + slot);
}

static HidNpadStyleTag style_tag(PadKind kind) {
    switch (kind) {
    case PAD_PRO: return HidNpadStyleTag_NpadFullKey;
    case PAD_HANDHELD: return HidNpadStyleTag_NpadHandheld;
    case PAD_JOY_LEFT: return HidNpadStyleTag_NpadJoyLeft;
    case PAD_JOY_RIGHT: return HidNpadStyleTag_NpadJoyRight;
    default: return HidNpadStyleTag_NpadJoyDual;
    }
}

static PadKind kind_of(PadState *pad) {
    if (!padIsConnected(pad)) return PAD_NONE;
    const u32 style = padGetStyleSet(pad);
    if (style & HidNpadStyleTag_NpadHandheld) return PAD_HANDHELD;
    if (style & HidNpadStyleTag_NpadFullKey) return PAD_PRO;
    if (style & HidNpadStyleTag_NpadJoyDual) return PAD_DUAL;
    if (style & HidNpadStyleTag_NpadJoyLeft) return PAD_JOY_LEFT;
    if (style & HidNpadStyleTag_NpadJoyRight) return PAD_JOY_RIGHT;
    return PAD_PRO; // other pads the system accepts
}

static void send_rumble(Slot *s, float low, float high) {
    HidVibrationValue v[2];
    for (int i = 0; i < s->nmotors; i++) v[i] = (HidVibrationValue){ low, 160.0f, high, 320.0f };
    if (s->nmotors) hidSendVibrationValues(s->motors, v, s->nmotors);
}

void pads_stop_rumble(void) {
    for (int i = 0; i < PAD_SLOTS; i++)
        if (g_slots[i].id) send_rumble(&g_slots[i], 0, 0);
}

static bool SDLCALL on_rumble(void *ud, Uint16 low, Uint16 high) {
    if (!g_settings.rumble) low = high = 0;
    send_rumble(ud, low / 65535.0f, high / 65535.0f);
    return true;
}

static void run_sensors(Slot *s, bool on) {
    for (int i = 0; i < s->nsensors; i++) {
        const Result rc = on ? hidStartSixAxisSensor(s->sensors[i]) : hidStopSixAxisSensor(s->sensors[i]);
        shim_log("[pads] motion sensor %s -> 0x%x\n", on ? "on" : "off", rc);
    }
}

static bool SDLCALL on_sensors(void *ud, bool enabled) {
    Slot *s = ud;
    s->sensor_on = enabled;
    run_sensors(s, enabled);
    return true;
}

// The rumble and motion handles depend on how the controller is held, so they follow the kind.
static void bind_hardware(int index, PadKind kind) {
    Slot *s = &g_slots[index];
    send_rumble(s, 0, 0);
    if (s->sensor_on) run_sensors(s, false);
    const HidNpadIdType id = npad_id(index, kind);
    const HidNpadStyleTag style = style_tag(kind);
    s->nmotors = pad_is_single(kind) ? 1 : 2;
    if (R_FAILED(hidInitializeVibrationDevices(s->motors, s->nmotors, id, style))) s->nmotors = 0;
    s->nsensors = kind == PAD_DUAL ? 2 : 1;
    if (R_FAILED(hidGetSixAxisSensorHandles(s->sensors, s->nsensors, id, style))) s->nsensors = 0;
    s->kind = kind;
    if (s->sensor_on) run_sensors(s, true);
}

static void detach(Slot *s) {
    if (!s->id) return;
    send_rumble(s, 0, 0);
    if (s->sensor_on) run_sensors(s, false);
    if (s->joy) SDL_CloseJoystick(s->joy);
    SDL_DetachVirtualJoystick(s->id);
    s->id = 0;
    s->joy = NULL;
    s->sensor_on = false;
    s->kind = PAD_NONE;
}

// Nintendo's USB ids, so Steam can draw the matching controller. 0x2008 (pair) is a Linux
// convention; whether the PC recognises it is unverified.
static Uint16 product_id(PadKind kind) {
    static const Uint16 k_product[] = { [PAD_PRO] = 0x2009, [PAD_DUAL] = 0x2008, [PAD_HANDHELD] = 0x2008,
                                        [PAD_JOY_LEFT] = 0x2006, [PAD_JOY_RIGHT] = 0x2007 };
    return k_product[kind];
}

static void attach(int index, PadKind kind) {
    Slot *s = &g_slots[index];
    if (kind == PAD_NONE) { detach(s); return; }
    // Docking turns a handheld console into a Joy-Con pair: the same controller to the PC, so a game keeps it.
    if (s->id && product_id(s->kind) == product_id(kind)) { bind_hardware(index, kind); return; }
    detach(s);

    static const SDL_VirtualJoystickSensorDesc k_sensors[] = { { SDL_SENSOR_ACCEL, 60.0f }, { SDL_SENSOR_GYRO, 60.0f } };
    s->combo = (PadCombo){ 0 };
    bind_hardware(index, kind);

    SDL_VirtualJoystickDesc d;
    SDL_INIT_INTERFACE(&d);
    d.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    d.vendor_id = 0x057e;
    d.product_id = product_id(kind);
    d.name = kind == PAD_PRO ? "Nintendo Switch Pro Controller"
           : kind == PAD_JOY_LEFT ? "Nintendo Switch Joy-Con (L)"
           : kind == PAD_JOY_RIGHT ? "Nintendo Switch Joy-Con (R)" : "Nintendo Switch Joy-Con (L/R)";
    d.nbuttons = GP_BUTTONS;
    d.naxes = GP_AXES;
    d.button_mask = pad_button_mask(kind);
    d.axis_mask = (1u << GP_AXES) - 1;
    d.userdata = s;
    d.Rumble = on_rumble;
    if (s->nsensors) {
        d.nsensors = 2;
        d.sensors = k_sensors;
        d.SetSensorsEnabled = on_sensors;
    }
    s->id = SDL_AttachVirtualJoystick(&d);
    if (s->id) s->joy = SDL_OpenJoystick(s->id);
    shim_log("[pads] player %d: %s%s\n", index + 1, d.name, s->joy ? "" : " (SDL attach failed)");
}

// Only runs when the PC has asked for motion data: Steam Link switches the sensors on at its request.
static void send_motion(Slot *s) {
    if (!s->sensor_on || !s->nsensors || !g_settings.motion) return;
    const int which = s->nsensors == 2 && (padGetAttributes(&s->pad) & HidNpadAttribute_IsRightConnected) ? 1 : 0;
    HidSixAxisSensorState st;
    if (!hidGetSixAxisSensorStates(s->sensors[which], &st, 1)) return;
    const float raw_accel[3] = { st.acceleration.x, st.acceleration.y, st.acceleration.z };
    const float raw_gyro[3] = { st.angular_velocity.x, st.angular_velocity.y, st.angular_velocity.z };
    float accel[3], gyro[3];
    pad_motion_axes(s->kind, raw_accel, accel);
    pad_motion_axes(s->kind, raw_gyro, gyro);
    for (int i = 0; i < 3; i++) {
        accel[i] *= -SDL_STANDARD_GRAVITY; // G -> m/s^2; the Switch reports the opposite sign to SDL
        gyro[i] *= 2.0f * SDL_PI_F;        // revolutions/s -> rad/s
    }
    const Uint64 t = SDL_GetTicksNS();
    SDL_SendJoystickVirtualSensorData(s->joy, SDL_SENSOR_ACCEL, t, accel, 3);
    SDL_SendJoystickVirtualSensorData(s->joy, SDL_SENSOR_GYRO, t, gyro, 3);
}

// What a controller is asking of the settings panel (positional: A is the right-hand face button).
static unsigned menu_keys(const PadOut *o) {
    const uint32_t b = o->buttons;
    unsigned keys = 0;
    if ((b & (1u << GP_DUP)) || o->axes[GP_LY] < -16000) keys |= MENU_UP;
    if ((b & (1u << GP_DDOWN)) || o->axes[GP_LY] > 16000) keys |= MENU_DOWN;
    if (b & ((1u << GP_EAST) | (1u << GP_DLEFT) | (1u << GP_DRIGHT))) keys |= MENU_CHANGE;
    if (b & ((1u << GP_SOUTH) | (1u << GP_START))) keys |= MENU_CLOSE;
    return keys;
}

static void setup(void) {
    padConfigureInput(PAD_SLOTS, HidNpadStyleSet_NpadStandard);
    hidSetNpadJoyHoldType(HidNpadJoyHoldType_Horizontal);
    memset(g_slots, 0, sizeof g_slots);
    memset(&g_manager, 0, sizeof g_manager);
    static bool hinted; // once at launch, then only when controllers change
    g_hint_slot = hinted ? PAD_SLOTS : -1;
    hinted = true;
    padInitialize(&g_slots[0].pad, HidNpadIdType_No1, HidNpadIdType_Handheld);
    for (int i = 1; i < PAD_SLOTS; i++) padInitialize(&g_slots[i].pad, HidNpadIdType_No1 + i);
    g_ready = true;
}

void pads_pump(void) {
    if (!SDL_WasInit(SDL_INIT_JOYSTICK)) { g_ready = false; return; } // SDL drops virtual pads on quit
    if (!g_ready) setup();

    PadKind now[PAD_SLOTS];
    PadRaw raw[PAD_SLOTS];
    bool held = false;
    for (int i = 0; i < PAD_SLOTS; i++) {
        PadState *p = &g_slots[i].pad;
        padUpdate(p);
        now[i] = kind_of(p);
        const HidAnalogStickState l = padGetStickPos(p, 0), r = padGetStickPos(p, 1);
        raw[i] = (PadRaw){ padGetButtons(p), l.x, l.y, r.x, r.y };
        const u64 pseudo = 0xff0000ull; // stick-direction pseudo buttons
        held |= (raw[i].buttons & ~pseudo) != 0;
    }

    if (g_applet.active) {
        Result rc;
        if (controller_applet_poll(&g_applet, &rc)) shim_log("[pads] controller screen closed (0x%x)\n", rc);
    }
    const bool in_focus = appletGetFocusState() == AppletFocusState_InFocus;
    const PadStep step = pad_manager_step(&g_manager, now, SDL_GetTicks(), held, g_applet.active, in_focus);

    for (int i = 0; i < PAD_SLOTS; i++)
        if (step.changed & (1u << i)) {
            attach(i, g_manager.applied[i]);
            if (g_manager.applied[i] != PAD_NONE && g_hint_slot < 0) g_hint_slot = i;
        }
    if (step.open_applet) {
        const Result rc = controller_applet_begin(&g_applet, 4);
        shim_log("[pads] opening controller screen -> 0x%x\n", rc);
    }
    if (step.forward && g_hint_slot >= 0) {
        if (g_hint_slot < PAD_SLOTS && g_slots[g_hint_slot].kind != PAD_NONE)
            overlay_hint(g_slots[g_hint_slot].kind);
        g_hint_slot = -1;
    }

    PadOut out[PAD_SLOTS];
    unsigned keys = 0, buttons = 0;
    bool chord = false;
    for (int i = 0; i < PAD_SLOTS; i++) {
        pad_map(g_slots[i].joy ? g_slots[i].kind : PAD_NONE, &raw[i], &out[i]);
        keys |= menu_keys(&out[i]);
        buttons |= out[i].buttons;
        chord |= pad_settings_chord(g_slots[i].kind, out[i].buttons);
    }
    if (overlay_settings_open()) {
        overlay_settings_input(keys);
        g_wait_release = true; // the button that closes the panel must not reach the game
    } else if (chord && step.forward) {
        overlay_open_settings(keys);
        pads_stop_rumble();
        g_wait_release = true;
    } else if (!buttons) {
        g_wait_release = false;
    }

    // Typing on the Switch keyboard must not drive the game either.
    const bool forward = step.forward && !g_wait_release && !SDL_TextInputActive(SDL_GetKeyboardFocus());
    for (int i = 0; i < PAD_SLOTS; i++) {
        Slot *s = &g_slots[i];
        if (!s->joy) continue;
        if (!forward) {
            pad_neutral(&out[i]);
            s->combo = (PadCombo){ 0 };
        } else {
            if (g_settings.steam_combo) out[i].buttons = pad_combo(&s->combo, s->kind, out[i].buttons, SDL_GetTicks());
            if (g_settings.labels && !pad_is_single(s->kind)) out[i].buttons = pad_swap_face(out[i].buttons);
        }
        for (int b = 0, raw_index = 0; b < GP_BUTTONS; b++) // SDL numbers only the buttons the controller has
            if (pad_button_mask(s->kind) & (1u << b))
                SDL_SetJoystickVirtualButton(s->joy, raw_index++, out[i].buttons & (1u << b));
        for (int a = 0; a < GP_AXES; a++) SDL_SetJoystickVirtualAxis(s->joy, a, out[i].axes[a]);
        send_motion(s);
    }
}
