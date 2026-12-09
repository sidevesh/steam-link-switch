// Runs Valve's Qt menus (libshell) without Android: plays the part of Qt's Java classes
// (QtLoader / QtActivityDelegate / QtSurface) towards Qt's own Android platform plugin.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "loader/elfload.h"

typedef struct {
    ElfLoader *loader;
    const char *libdir;  // where the app's libraries are
    const char *datadir; // writable, for settings and pairing
    const char *fontdir; // TrueType fonts for the menus
    int width, height;
    double density;      // Android display density (1.0 = 160 dpi)
} QtBootConfig;

// Load the libraries, register the natives and start Qt on its own thread. False if something is missing.
bool qt_boot_start(const QtBootConfig *cfg);
// Call regularly from the host's thread: delivers what Java would post to the UI thread.
void qt_boot_pump(void);
// The surface Qt paints into (for window_read), or NULL.
void *qt_boot_surface(int *width, int *height);
void qt_boot_mouse(int phase /* 0 down, 1 move, 2 up */, int x, int y);
void qt_boot_key(int android_keycode, int unicode, bool down);
// Qt::InputMethodHint: what a text box accepts.
#define QT_BOOT_DIGITS_ONLY 0x10000u
#define QT_BOOT_NUMBERS_ONLY 0x20000u // digits, with a decimal point and a sign
// True once each time Qt wants the on-screen keyboard; `hints` describes the box.
bool qt_boot_take_keyboard_request(unsigned *hints);
// The whole of the focused text field: read it to start the keyboard with, then replace it.
void qt_boot_get_text(char *utf8, size_t size);
void qt_boot_set_text(const char *utf8);
// A web page the menus asked to open since the last call, or NULL.
const char *qt_boot_take_url(void);
// The display changed (docked or handheld): Qt redraws at the new size.
void qt_boot_resize(int width, int height, double density);

// Provided by the host.
void qt_boot_thread_start(void); // called first on the Qt thread
