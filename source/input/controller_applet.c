#include "controller_applet.h"

#include <string.h>

// Mirrors libnx nx/source/applets/hid_la.c (ISC), split into a start and a poll step.
static u32 applet_args_version(void) {
    if (hosversionAtLeast(11, 0, 0)) return 0x8;
    if (hosversionAtLeast(8, 0, 0)) return 0x7;
    return 0x5;
}

Result controller_applet_begin(ControllerApplet *a, int max_players) {
    if (a->active) return 0;
    if (hosversionBefore(8, 0, 0)) return MAKERESULT(Module_Libnx, LibnxError_IncompatSysVer); // older arg layout not handled

    HidLaControllerSupportArg arg;
    hidLaCreateControllerSupportArg(&arg);
    arg.hdr.player_count_max = max_players;

    HidLaControllerSupportArgPrivate priv;
    memset(&priv, 0, sizeof priv);
    priv.private_size = sizeof priv;
    priv.arg_size = sizeof arg;
    priv.mode = HidLaControllerSupportMode_ShowControllerSupport;
    u32 style_set = 0;
    HidNpadJoyHoldType hold = HidNpadJoyHoldType_Horizontal;
    Result rc = hidGetSupportedNpadStyleSet(&style_set);
    if (R_SUCCEEDED(rc)) rc = hidGetNpadJoyHoldType(&hold);
    if (R_FAILED(rc)) return rc;
    priv.npad_style_set = style_set;
    priv.npad_joy_hold_type = hold;

    rc = appletCreateLibraryApplet(&a->holder, AppletId_LibraryAppletController, LibAppletMode_AllForeground);
    if (R_FAILED(rc)) return rc;
    LibAppletArgs common;
    libappletArgsCreate(&common, applet_args_version());
    libappletArgsSetPlayStartupSound(&common, false);
    rc = libappletArgsPush(&common, &a->holder);
    if (R_SUCCEEDED(rc)) rc = libappletPushInData(&a->holder, &priv, sizeof priv);
    if (R_SUCCEEDED(rc)) rc = libappletPushInData(&a->holder, &arg, sizeof arg);
    // Keep running while the applet is on screen (application type only; ignored result otherwise).
    if (R_SUCCEEDED(rc)) appletHolderSetOutOfFocusApplicationSuspendingEnabled(&a->holder, false);
    if (R_SUCCEEDED(rc)) rc = appletHolderStart(&a->holder);
    if (R_FAILED(rc)) { appletHolderClose(&a->holder); return rc; }
    a->active = true;
    return 0;
}

bool controller_applet_poll(ControllerApplet *a, Result *out) {
    if (!a->active) { *out = 0; return true; }
    if (!appletHolderCheckFinished(&a->holder)) return false;
    appletHolderJoin(&a->holder); // already finished: returns at once and records the exit reason
    Result rc = 0;
    LibAppletExitReason why = appletHolderGetExitReason(&a->holder);
    if (why != LibAppletExitReason_Normal) rc = MAKERESULT(Module_Libnx, LibnxError_LibAppletBadExit);
    HidLaControllerSupportResultInfoInternal res;
    memset(&res, 0, sizeof res);
    libappletPopOutData(&a->holder, &res, sizeof res, NULL);
    if (R_SUCCEEDED(rc) && res.res != 0) rc = MAKERESULT(Module_Libnx, LibnxError_LibAppletBadExit); // e.g. cancelled
    appletHolderClose(&a->holder);
    a->active = false;
    *out = rc;
    return true;
}
