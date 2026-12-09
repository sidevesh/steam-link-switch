#include "system_ui.h"

#include <stdio.h>
#include <switch.h>

#include "shim/shim.h"

// Steam Link uses this to report why a stream failed.
bool system_ui_message_box(SDL_MessageBoxFlags flags, const char *title, const char *message, SDL_Window *window) {
    (void)flags; (void)window;
    char text[0x700];
    snprintf(text, sizeof text, "%s%s%s", title ? title : "", title && message ? "\n\n" : "", message ? message : "");
    shim_log("[message] %s\n", text);
    ErrorApplicationConfig c;
    Result rc = errorApplicationCreate(&c, text, NULL);
    if (R_SUCCEEDED(rc)) rc = errorApplicationShow(&c);
    return R_SUCCEEDED(rc) ? true : SDL_SetError("error applet failed (0x%x)", rc);
}

bool system_ui_open_url(const char *url) {
    if (!url) return SDL_InvalidParamError("url");
    shim_log("[web] opening %s\n", url);
    WebCommonConfig config;
    WebCommonReply reply;
    Result rc = webPageCreate(&config, url);
    if (R_SUCCEEDED(rc)) rc = webConfigSetWhitelist(&config, "^http*");
    if (R_SUCCEEDED(rc)) rc = webConfigShow(&config, &reply);
    return R_SUCCEEDED(rc) ? true : SDL_SetError("web applet failed (0x%x)", rc);
}
