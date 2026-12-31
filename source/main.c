// Steam Link for Horizon: loads Valve's unmodified ARM64 Android libraries from
// sdmc:/switch/steamlink/lib, satisfies their imports and runs them.
#include <SDL3/SDL.h>
#include <netinet/in.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <switch.h>
#include <unistd.h>

#include "app/menus.h"
#include "loader/diag.h"
#include "loader/elfload.h"
#include "shim/shim.h"
#include "ui/overlay.h"
#include "ui/settings.h"

#define APP_DIR "sdmc:/switch/steamlink"
#define LIB_DIR APP_DIR "/lib"
#define STARTING APP_DIR "/data/starting"

extern const ElfBackend g_horizon_backend;
extern u32 __nx_applet_exit_mode;

static ElfLoader g_loader;
static PadState g_pad;

// Valve's code reports through SDL's logging ("Network test complete, average network time ..."), which on the
// console goes nowhere; it is written to the log file here.
static void sdl_log_to_file(void *userdata, int category, SDL_LogPriority priority, const char *message) {
    (void)userdata;
    shim_log("[sdl %d/%d] %s\n", category, (int)priority, message);
}

static void loader_log(const char *fmt, ...) {
    char buf[512];
    va_list ap; va_start(ap, fmt); vsnprintf(buf, sizeof buf, fmt, ap); va_end(ap);
    shim_log("%s", buf);
}

// Can several UDP sockets be opened and given this much receive buffer?
static bool udp_works(int size) {
    int fds[4], n = 0;
    bool ok = true;
    while (ok && n < 4) {
        const int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (fd < 0) break;
        fds[n++] = fd;
        struct sockaddr_in any = { .sin_len = sizeof any, .sin_family = AF_INET };
        ok = !setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &size, sizeof size) && !setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &size, sizeof size) &&
             !bind(fd, (struct sockaddr *)&any, sizeof any);
    }
    ok = ok && n == 4;
    while (n) close(fds[--n]);
    return ok;
}

// As Moonlight-Switch does: many sockets, and the largest UDP receive buffer that really works. The
// service may accept a size and still be unable to provide it.
static u32 g_net_buffer; // the UDP buffer size the network service was started with (0: its defaults)
static void start_network(void) {
    SocketInitConfig cfg = *socketGetDefaultInitConfig();
    cfg.num_bsd_sessions = 12;
    cfg.sb_efficiency = 8;
    // Valve's stream code asks for 4 MiB each way. The service does not start with more than 1 MiB here (measured:
    // sockets cannot be opened with 2 or 4 MiB), and the size makes no difference to how fast packets are read.
    static const u32 sizes[] = { 1 << 20, 512 << 10, 256 << 10 };
    for (size_t i = 0; i < sizeof sizes / sizeof sizes[0]; i++) {
        cfg.udp_rx_buf_size = sizes[i];
        cfg.udp_tx_buf_size = sizes[i];
        if (R_FAILED(socketInitialize(&cfg))) continue;
        if (udp_works((int)sizes[i])) { g_net_buffer = sizes[i]; return; }
        socketExit();
    }
    socketInitializeDefault();
}

// Valve's menus and stream screens ask SDL for the language, which its Switch port cannot tell them, so
// the console's language is passed on as SDL's override.
static void use_system_language(void) {
    static const struct { const char *console, *locale; } k_languages[] = {
        { "ja", "ja_JP" }, { "en-US", "en_US" }, { "en-GB", "en_US" }, { "fr", "fr_FR" }, { "fr-CA", "fr_FR" },
        { "de", "de_DE" }, { "it", "it_IT" }, { "es", "es_ES" }, { "es-419", "es_419" }, { "nl", "nl_NL" },
        { "pt", "pt_PT" }, { "pt-BR", "pt_BR" }, { "ru", "ru_RU" }, { "ko", "ko_KR" }, { "zh-CN", "zh_CN" },
        { "zh-Hans", "zh_CN" }, { "zh-TW", "zh_TW" }, { "zh-Hant", "zh_TW" },
    };
    u64 code = 0;
    if (R_FAILED(setInitialize())) return;
    const Result rc = setGetSystemLanguage(&code); // the code is the name itself, such as "en-US"
    setExit();
    if (R_FAILED(rc)) return;
    for (size_t i = 0; i < sizeof k_languages / sizeof k_languages[0]; i++)
        if (!strncmp((const char *)&code, k_languages[i].console, sizeof code)) {
            SDL_setenv_unsafe(SDL_HINT_PREFERRED_LOCALES, k_languages[i].locale, 1); // still there after SDL_Quit
            shim_log("[main] language %s\n", k_languages[i].locale);
        }
}

// Steam on the PC lists this device under the console's own name (System Settings > Console Nickname).
static void use_console_nickname(void) {
    SetSysDeviceNickName nick = { 0 };
    if (R_FAILED(setInitialize())) return;
    const Result rc = setGetDeviceNickname(&nick); // 10.1.0 and later
    setExit();
    if (R_FAILED(rc) || !nick.nickname[0]) return;
    nick.nickname[sizeof nick.nickname - 1] = 0;
    shim_set_device_name(nick.nickname);
    shim_log("[main] device name from console nickname\n");
}

// The console reads about 45 Mbit/s at most (one read of a packet costs the network service 100 to 250 us). Left
// at "automatic", Steam Link's speed test pushes the PC far past that: packets queue up, arrive 100 ms late and the
// test calls the connection poor. Capped at 40 Mbit/s it ends "excellent". So on the very first start, before the
// settings file exists, the bandwidth limit (field 6 of streaming_settings.bin, in kbit/s) is set to 40000. The player
// can change it in Streaming Settings > Customize, and a settings file that exists is never touched.
static void seed_bandwidth_limit(void) {
    struct stat st;
    if (stat(APP_DIR "/data/streaming_settings.bin", &st) == 0) return;
    static const unsigned char k_limit_40000[] = { 0x30, 0xc0, 0xb8, 0x02 }; // field 6, varint 40000
    FILE *f = fopen(APP_DIR "/data/streaming_settings.bin", "wb");
    if (!f) return;
    fwrite(k_limit_40000, 1, sizeof k_limit_40000, f);
    fclose(f);
    shim_log("[main] first start: bandwidth limit set to 40 Mbit/s\n");
}

// Like a game, nothing starts without a controller: the system's Controllers screen stays until there is one.
static bool wait_for_controller(void) {
    hidSetNpadJoyHoldType(HidNpadJoyHoldType_Horizontal);
    for (int i = 0; i < 30 && !padIsConnected(&g_pad); i++) { // give the system a moment to report them
        svcSleepThread(16000000ull);
        padUpdate(&g_pad);
    }
    while (appletMainLoop()) {
        padUpdate(&g_pad);
        if (padIsConnected(&g_pad)) return true;
        HidLaControllerSupportArg arg;
        hidLaCreateControllerSupportArg(&arg);
        arg.hdr.player_count_min = 1;
        arg.hdr.enable_single_mode = 1; // one player is enough, and handheld counts
        const Result rc = hidLaShowControllerSupport(NULL, &arg);
        if (R_FAILED(rc)) { shim_log("[main] controller screen: 0x%x\n", rc); svcSleepThread(500000000ull); }
    }
    return false;
}

static bool run_app(void) {
    FILE *marker = fopen(STARTING, "w"); // removed once the menus have drawn
    if (marker) fclose(marker);
    // Valve's threads and code are still there afterwards, so returning to the Homebrew Menu in the
    // same process is not safe: closing Steam Link closes the whole application.
    __nx_applet_exit_mode = 1;
    watchdog_register("main");
    watchdog_start();
    return menus_run(&g_loader);
}

static void run(void) {
    const AppletType type = appletGetAppletType();
    if (type != AppletType_Application && type != AppletType_SystemApplication) {
        // Started from the Album there is far too little memory: say so instead of failing later.
        overlay_screen(&g_pad, "Open Steam Link from a game",
                       "There isn't enough memory when it is opened from the Album.\n\n"
                       "Hold R while starting any installed game, and keep holding\n"
                       "until the Homebrew Menu appears. Then open Steam Link.", NULL);
        return;
    }
    if (!wait_for_controller()) return;

    static const char *const needed[] = { "libmain.so", "libsteamwebrtc.so", "libshell_arm64-v8a.so", "libQt5Core_arm64-v8a.so",
                                          "libQt5Widgets_arm64-v8a.so", "libplugins_platforms_qtforandroid_arm64-v8a.so" };
    if (diag_preflight(LIB_DIR, needed, sizeof needed / sizeof needed[0])) {
        overlay_screen(&g_pad, "Some files are missing",
                       "Copy the steamlink folder into the switch folder\non your SD card again.", NULL);
        return;
    }

    struct stat st;
    if (stat(STARTING, &st) == 0) { // the last start never got as far as drawing the menus
        remove(STARTING);
        rename(APP_DIR "/log.prev.txt", APP_DIR "/log.failed.txt");
        if (!overlay_screen(&g_pad, "Steam Link didn't start last time",
                            "If it happens again, the details are on your SD card in\nswitch/steamlink/log.failed.txt", "Try again"))
            return;
    }

    g_loader.be = &g_horizon_backend;
    g_loader.libdir = LIB_DIR;
    g_loader.is_system_lib = shim_is_system_lib;
    g_loader.shim_lookup = shim_lookup;
    g_loader.make_unresolved_stub = shim_make_unresolved;
    g_loader.log = loader_log;
    g_shim_loader = &g_loader;

    if (!run_app())
        overlay_screen(&g_pad, "Steam Link couldn't start", "The details are on your SD card in\nswitch/steamlink/log.txt", NULL);
}

int main(void) {
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&g_pad);
    start_network();
    appletSetWirelessPriorityMode(AppletWirelessPriorityMode_OptimizedForWlan); // as Moonlight-Switch does

    mkdir(APP_DIR, 0777);
    mkdir(APP_DIR "/data", 0777);
    settings_load(APP_DIR "/data/settings.txt");
    remove(APP_DIR "/log.prev.txt"); // keep the last run, so relaunching cannot lose test results
    rename(APP_DIR "/log.txt", APP_DIR "/log.prev.txt");
    FILE *logf = fopen(APP_DIR "/log.txt", "w");
    shim_set_log_file(logf);

    shim_log("Steam Link for Horizon\n");
    shim_init();
    shim_log("[net] network service started with %u KiB UDP buffers\n", g_net_buffer >> 10);
    { struct stat ts; shim_set_trace(stat(APP_DIR "/trace.txt", &ts) == 0); } // a file with this name asks for the full list of files touched
    seed_bandwidth_limit();
    diag_log_environment();
    guest_thread_init();
    use_system_language();
    use_console_nickname();
    // libmain draws video only through SDL's OpenGL ES renderer (or Vulkan), as on Android. This SDL build
    // would otherwise pick desktop OpenGL first.
    SDL_setenv_unsafe(SDL_HINT_RENDER_DRIVER, "opengles2", 1);
    SDL_SetLogOutputFunction(sdl_log_to_file, NULL);
    // libmain's OpenSSL finds out what the CPU can do by trying instructions, including SHA-512 ones the
    // Switch's CPU lacks, and has no way to survive that here. This setting skips the trying and names what
    // the console's CPU (a Cortex-A57 with the crypto extension, but no SHA-512) does have.
    SDL_setenv_unsafe("OPENSSL_armcap", "61", 1); // NEON, AES, SHA-1, SHA-256, PMULL
    run();

    shim_set_log_file(NULL); // Valve's threads are still running and may log
    if (logf) fclose(logf);
    socketExit();
    return 0;
}
