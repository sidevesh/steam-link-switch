# Status, findings and roadmap

## Where things stand

**Running on a real Switch** (firmware 20.5.0, Atmosphère 1.9.5, started by holding R while launching a game).
Reported working by the tester there: the menus, controllers (single and dual Joy-Con, wireless, rumble and motion
in every setup), the help links, finding computers on the network and through Steam's servers, pairing (with the PIN
typed into Steam on the PC), the network test (with the bandwidth limit, see below), and streaming for over ten
minutes with smooth picture and sound, the PC's mouse cursor, stopping and starting again, HOME and back, docking
and undocking, the touch controls, and the console nickname as the device name in Steam. The first runs
on the console needed the fixes listed under "First runs on a real Switch" below.

Not done yet:
- The home screen's connection label ("Slow Connection") does not follow the network test: after a test that ends
  "excellent" it still says Slow. It probably comes from timing samples kept from real stream sessions
  (`streaming_stats.bin` in the data folder); not confirmed.
- Video speed and latency have only been judged by eye; nothing is measured. Stream logs show "Video overflow (170 to
  200 ms queued)" now and then at the 40 Mbit/s limit.
- Sleep: the stream is not paused before the console sleeps (the network is already down), so after waking every send
  fails and Valve's client shows the old frame until it gives up after 15 seconds and returns to the menus.
- Touch no longer moves the mouse while a wireless controller is connected, and the touch controls flash briefly after
  every controller change: both follow Steam's own messages (`TouchConfigActive`, device announcements), probably as on
  Android.
- Once, Valve's Controller Settings screen listed two separate Joy-Cons as "(R)" twice. The log and the PC test
  (including controllers changing while the screen is open) show the right names; not reproduced.
- The Switch's own keyboard has not been seen: Valve opens it only when the PC asks, or from the touch controls'
  keyboard button (untried). Tapping a text field shows Steam's own keyboard.
- Dropping Wi-Fi on purpose during a stream has not been tried.
- Reconnecting after a network drop is left to Steam Link's own behaviour.
- Pressing the drawn touch controls has not been checked (see "Touch controls" below).
- No HOME-menu icon yet; that comes after it is proven to work.
- PyroWave (a low-latency video mode) is not supported.

## First runs on a real Switch (2026-12-31)

What broke on the console, and what was done. "Worked around" means the cause is not understood or not fixed at its root.

Fixed at the root:
- The menu window was created without the OpenGL flag, which this SDL port needs to load EGL.
- `pthread_attr_t` was 64 bytes in the shim; Android's is 56, so starting a Qt thread overwrote the stack guard.
- There is no `/dev/urandom`: a reader that waits for its bytes spun forever. Opening it now gives a descriptor
  that reads from the console's random source.
- `inet_pton` answered "error" (true) for IPv6 text, so curl took every host name for an IP address and left the
  server name out of the TLS hello; Steam's servers answered with an internal-error alert.

Worked around:
- Mapping a library's read-execute part with CodeMemory read back as all ones (cause unknown); the loader uses
  `svcMapProcessCodeMemory` + `svcSetProcessMemoryPermission` first and checks every mapping against what it staged.
- Qt tries to compile regular expressions to machine code (PCRE2 JIT). Memory that can run as code is refused, so Qt
  falls back to its interpreter.
- Paths: the console reports the current folder as `sdmc:/...`, which Valve's code takes as relative. `getcwd` and
  `realpath` drop the prefix, and any path with `sdmc:` inside it is cut down to the last one (such a path crashes
  `mkdir`). Where the guest gets the first `sdmc:` from is not confirmed.
- Messages to 255.255.255.255 never reach the network from the console, so every one is also sent to the
  network's own broadcast address (from `nifm`). Netlink (`getifaddrs`) is not implemented, nor is IPv6.
- Buffer sizes: Valve asks for 4 MiB; the console only starts sockets with at most 1 MiB (2 and 4 MiB: sockets fail
  to open), so a refused size is halved until it works and success is reported. The size makes no difference to read speed.
- `dup()` of a socket cannot be polled on the console; a copy is only a number that stands for the original.
- Valve's receive loop reads "until nothing is left" while holding its socket lock. During the speed test the
  console is slower than the PC, so it never ended and no report could be sent; after 32 packets in a row one read
  answers "nothing now" (only on non-blocking datagram sockets).
- OpenSSL: probing for CPU features runs instructions without signal handling, so its capabilities are set by
  hand: NEON, AES, SHA-1, SHA-256, PMULL (not SHA-512).

Limits found by measuring (the numbers are in the 2026-12-31 log notes of the commits):
- One read that returns a packet costs the console's network service 100 to 250 us, whatever the buffer size,
  thread priority or session type, and several reading threads do not add up. About 4,000 packets per second
  (about 45 Mbit/s) is the most one reader gets. An empty read costs 23 us.
- The speed test's verdict is "poor" when jitter is 16 ms or more or loss is 1% or more, "excellent" when loss is under
  0.25% and jitter under 8 ms (read from `libshell`). Unlimited, the PC floods the console, packets queue up and arrive
  about 100 ms late (102 ms average, 65 ms jitter: poor). With the bandwidth limit at 40 Mbit/s it ended with 10 ms,
  3 ms, 0% loss: excellent. So the first start writes a limit of 40000 kbit/s (field 6 of `streaming_settings.bin`)
  when no settings file exists. A first test after a pause can still come out poor (Wi-Fi waking up).
- The service has a "receive many packets in one call" command that libnx does not wrap; using it might raise the
  limit, but needs raw service calls.

Debugging aids (all quiet unless asked for):
- `switch/steamlink/log.txt` (and `log.prev.txt`): every start; `[stub]`, `[gap]` and `[file]` lines list what
  the shim only pretends to do, what it refuses and what the guest looked for and did not find.
- A file `switch/steamlink/trace.txt` turns on the detail: every file touched, and the network calls with the bytes
  sent and received.
  With it, a watchdog also writes where every thread stands after 20 and 40 seconds, so a hang leaves something in
  the log.
- Valve's own messages (SDL's log: the speed test's result line, session states, "Got control packet ...") are
  written to `log.txt` as `[sdl category/priority] ...`; the stream client's own `streaming_client.log` is in the
  data folder.
- Crash reports are in `/atmosphere/crash_reports/`; the addresses in them can be turned into functions with
  `addr2line` on `steamlink.elf` (the program's load address is in the report's module list).

## What Steam Link 1.4.9 is (analysed from the APKMirror bundle)

- Java side is trivial (332 KB dex: stock SDLActivity + `SteamLink`, `SteamShellActivity`, `VirtualHere`).
- Two native programs, both in `lib/arm64-v8a/`:
  - **`libmain.so`** (16 MB): `SDL_main`, the **streaming client**. Driven entirely by CLI flags:
    `--server --cert --appid --steamid --transport --relay --realm --universe --hwaccel --enable-hevc
    --enable-av1 --enable-pyrowave --bitrate --framerate ...`
  - **`libshell_arm64-v8a.so`** (20 MB): **Qt 5.14.1 Widgets** UI: host discovery, pairing, settings.
    It relaunches the app with the arguments above to start a stream. Pairing/auth (Valve protobufs,
    `CRemoteClient_*`, `--cert`) lives here, so the shell can't be skipped without reimplementing it.
- Support: `libsteamwebrtc` (transport/audio, OpenSL ES), `libpyrowave-shared` (low-latency wavelet
  codec), `libh264bitstream`, `libhevcbitstream`, `libobuparse`, SDL3 (+image/mixer/ttf), `libc++_shared`, Qt5.
- 664 distinct external symbols across all 26 libs (536 for the non-Qt ones). Only 4 relocation types
  (RELATIVE, ABS64, JUMP_SLOT, GLOB_DAT); **no TLS segments, TLS descriptors, IFUNC, or ShadowCallStack**.
  Stack-protector canaries are read from `TPIDR_EL0+0x28`, which is free on Horizon (libnx uses TPIDRRO_EL0).

## Why a so-loader

Android apps can't run on Horizon (no Android runtime), the protocol is undocumented and there's no open
Steam Link client. But the native code is position-independent with a small, well-defined import surface,
so loading it and providing the imports is far less work than a reimplementation.

## What was checked where

"PC" means checked on the PC (qemu or native host test); "live" means done under qemu against a real Windows gaming
PC (2026-12-09), with Linux stand-ins for the Switch's system layer and a software renderer; "built" means it
compiles and links into the NRO and nothing more; **Switch** means reported or seen in the log on a real console
(2026-12-31).

| Item | State |
|---|---|
| Loader, bionic shim | PC (loader against the real libraries); **Switch: runs** after the fixes below |
| Valve's menus (libshell / Qt) | PC: boot, paint, touch through welcome, discovery and main screen; **Switch: boot, paint, controllers, help links** |
| pipe / socketpair / eventfd / epoll | PC |
| Discovery, pairing, network test | live; **Switch: works**, with the subnet-broadcast workaround and the 40 Mbit/s bandwidth limit (below) |
| Start the stream, return to menus, stream again | live; **Switch: the stream starts and plays**; returning to the menus and streaming again not reported |
| Controllers in Valve's menus (every type) | PC, with the real controller code; menus told nothing during a stream |
| Video decode (H.264, HEVC) | live H.264, software decoding; HEVC PC; **Switch: picture plays**, speed not measured |
| Video on screen, PC cursor | live picture through our presenter (software renderer); **Switch: picture and cursor shown** (the cursor also shows under a touching finger, as Valve draws it) |
| Controllers, Minus+Plus, controller changes | live input, Steam button and stream menu; **Switch: controllers work** in menus and streams |
| Audio | live: stream opens and decodes (silent output on the PC); **Switch: sound is good** |
| Rumble, gyro (axes as in Moonlight-Switch) | **Switch: work**, single Joy-Cons and the pair, handheld and docked |
| Settings panel and button hint (3 s) | logic and drawing PC; on-screen overlay built |
| Keyboard in menus (edits what the box holds; number pad for number boxes) | PC (read, replace, box type); Switch keyboard built |
| Keyboard in a stream (sends as typed) | change logic checked on the PC; Switch: not seen (opens only when the PC asks) |
| Surround mixed to stereo, microphone | built |
| HOME / sleep pause, clean close | order PC; **Switch: HOME pauses and closing works** (seen in the log) |
| Touch (none passes behind the Settings panel) | PC; **Switch: the touch controls work** |
| Dock / undock; menus drawn at 1080p when docked | menus resizing PC; **Switch: works** (touch controls flash for a moment) |
| Stream error messages, links (including the menus' Support page) | menus ask for the address: PC; browser built |
| System language | menus in German, Japanese, Korean, Chinese: PC, with PC fonts; reading the setting built |
| Controller required at launch; Album, missing-file and failed-start screens | built |
| Reconnect after network loss | **not done**: left to Steam Link until we see what it does |
| PyroWave | not planned (needs Vulkan, which the build has no renderer for) |
| HOME menu entry | deferred until it works |

### What only the live runs showed
Each of these would have stopped the first stream on a Switch, and none was visible before:
- Qt's "activity" must be the `SteamShellActivity` object, or `startStreaming` goes nowhere.
- libmain aborts unless `SDL_GetVersion` says 3.5.0 or newer.
- OpenSSL's CPU probe kills the menus on a CPU without SHA-512 (see the audit below); setting `OPENSSL_armcap` prevents it.
- libmain asks `SDL.getContext()` with the signature `()Landroid/app/Activity;`.
- libmain draws video only with SDL's `opengles2` (or Vulkan) renderer; this SDL build prefers desktop OpenGL.
- After a stream the menus restart and take a new surface without releasing the old one.
- `-platform android` on the menus' command line reached the next stream's arguments and broke it.
- Android's `netdb.h` is BSD's: `struct addrinfo` order and the `AI_`/`NI_`/`EAI_` values differ from desktop Linux.

Seen but left as Valve does it: the PC's controller preference, saved during a stream, decides whether A or B
confirms in the menus; Steam lists the device by maker and model, so the app gives it the console nickname in their place (untested on a console); a "Mobile Touch
Control" is registered as a second controller.

## How it fits together

- **Layout:** `source/main.c`; `app/` (menus, stream, hand-off, pause), `input/` (controllers), `ui/` (settings, hint,
  system screens), `loader/`, `shim/`, `media/`, `qt/`.
- **Loader** (`source/loader/`) and **bionic shim** (`source/shim/`): libc, pthreads, sockets,
  dl*, a fake JVM, and `vfd.c` for the Linux descriptors Horizon lacks. Every import of the libraries we load is
  provided (OpenGL names used only by Qt are no-ops).
- **SDL3**: devkitPro's port, linked statically and exported to the guests, with our patches in `tools/sdl-patches`
  (touch, background/dock handling, app-owned controllers, audio pause/stereo/microphone, keyboard sending as typed,
  thread setup, video colour range).
- **Menus** (`source/app/menus.c`, `source/qt/`): we play Qt's Java classes towards Qt's own Android plugin. Widgets
  paint in software into an `ANativeWindow` which is shown with SDL. EGL is a pretend display, GL is not used.
  Fonts are the Switch's system fonts, redirected from `/system/fonts`. Docked, Qt draws 1920x1080 at density 1.5;
  a resize replaces the surface, as on Android. Text boxes and web links go through the same Java classes.
- **Language**: SDL's Switch port reports no locale, so `main.c` passes the console's on as `SDL_PREFERRED_LOCALES`.
  For Japanese, Korean, Chinese and Thai, libmain downloads a Noto font from Valve at the first stream and shows
  English on its stream screens until it has it (never run). Our panel and messages are English only.
- **Stream** (`source/app/stream.c`): `SteamShellActivity.startStreaming(args)` blocks (`app/handoff.c`), the main thread
  closes the menu window, runs libmain's `SDL_main(args)` in the same process (as Android does), then returns.
  SDL is **not** shut down in between: the menus' controller listener and sound live in it.
- **SDL ownership**, learned the hard way: only the menus start SDL's gamepad layer (SDL announces connected
  controllers to whoever starts it, so starting it ourselves left the menus deaf). The menus queue every event
  for their own thread, so `app/menu_watch.c` keeps a stream's input from them. They also call `SDL_PumpEvents`
  from that thread, which the video driver ignores. Every SDL thread gets the guest TLS block, because Valve's
  microphone callbacks run on SDL's audio threads.
- **Video** (`source/media/`): AMediaCodec on FFmpeg (nvtegra). libmain uses its *texture* path
  (`BShouldUseVideoSurface` is false for us), so the "external" texture it creates is made an NV12 texture and
  `updateVideoTexture` uploads the newest frame; libmain does layout and overlay itself. Assumes BT.709 limited.

### PC harness for the menus
`test/qtboot/run.sh <outdir> [seconds]` boots the real libshell under qemu with no network and writes
`frame.png`. `TAPS="640,535;227,630"` taps "Get Started" then "Skip". `QT_DEBUG=1` runs it under gdb. It has its
own Linux stand-ins (`host_shim.c`) and stubs SDL, so it proves the Java/Qt side, not the Switch shim: settings
saving and discovery are not exercised by it. It uses the PC's SDL3 and the real `input/pads.c`: `PAD=pro|dual|
handheld|left|right` picks the controller, `PRESS="9:up;10:a"` presses buttons at those seconds, `STREAM="8:13"`
treats the menus as during a stream. `LIVE=<data-dir>` joins the
network, runs real streams and takes commands from `<outdir>/cmd` (`test/qtboot/live.c`). `DOCKED=1` draws at 1080p,
`RESIZE="12:1920:1080:1.5"` docks after 12 s, `TYPE=text` is what to enter when a box asks for the keyboard.

## The Java contract (from parsing the app's dex: `tools/dexinfo.py`)

Valve's native code reaches Java only through `SDL.getContext()` (the activity) and:

| Class | Methods the native code calls | Our answer |
|---|---|---|
| `SteamLink` (stream) | `createVideoTexture(I)Surface`, `updateVideoTexture`, `releaseVideoTexture`, `setVideoDisplayRect(IIII)`, `show/hideVideoSurface`, `show/hideOverlaySurface`, `createCursorBitmap([III)`, `setCursor(Bitmap,II)`, `moveCursor(FFF)`, `showCursor(Z)`, `shouldEnableLowLatencyOptions`, `streamingComplete(I)`, `startVRLink` | forwarded to `JniHostOps` (log-only until the video pipeline exists) |
| `SteamShellActivity` (shell) | `startStreaming(String[],int)` (**how the shell launches the stream**), `setShellRunning`, `onShellComplete`, `onStreamingResult` | `startStreaming` -> `JniHostOps.start_streaming(argc, argv)` |
| `SteamLinkUtils` (static) | `canDisplay4KVideo`, `canDisplayHDRVideo`, `findBestDecoder(String)` | 4K/HDR false; decoder name from the host |
| `VirtualHere` (static) | `isInstalled()` | false (USB sharing disabled) |
| `java/util/ArrayList`, `java/lang/String`, `android/view/Surface`, `Bitmap` | minimal | implemented |

`libsteamwebrtc` references four `org/webrtc/voiceengine/*` classes, but only through its OpenSL/Java voice
engine, which we disable. `libshell` also references `org/qtproject/qt5/android/QtNative` (the Qt platform
plugin, roadmap item 5).

## Static audit of the guest libraries (no hardware needed)

- No LSE atomics, dot-product or other post-ARMv8.0 instructions in the streaming libs (Switch CPU is a
  Cortex-A57, ARMv8.0). No ShadowCallStack (x18). No TLS segments/descriptors/IFUNC.
- `libmain` contains ~3,300 `svc #0`, all behind `Plat_IsInDebugSession()`: Valve's debugger-break macro,
  not syscalls. Not reached in a normal run.
- `libmain` (and the menu libraries) carry OpenSSL's CPU probe: it **runs** instructions, including SHA-512 ones the
  Switch CPU (Cortex-A57) lacks, and relies on a SIGILL handler, which the shim cannot provide. Found by running the PC
  test on qemu's `cortex-a57` model (`QEMU_CPU=cortex-a57`): the menus died with "Illegal instruction" while their
  constructors ran. Fixed by setting `OPENSSL_armcap` before anything loads (OpenSSL then skips the probe). The PC
  harness uses `1` (basic vector instructions only; qemu's model has no crypto); the app sets `61` (NEON, AES, SHA-1,
  SHA-256, PMULL), which is what the console's Cortex-A57 has. The speed test went from about 3 to 45 Mbit/s when
  that was switched on, which suggests software crypto was the limit before; not proven.
- `libc++_shared` uses emulated TLS (`__emutls_get_address`), which rides on our pthread keys.

## First-run diagnostics

`source/loader/diag.c` logs Horizon/Atmosphere versions, applet type, which JIT syscalls the loader environment
hints, process/ASLR/heap/alias sizes, a heap probe (32 MiB..1 GiB) and whether code-memory VA is
available. The loader logs a breadcrumb before every library, reservation and per-segment mapping, and
`log.txt` is flushed per line and synced by a background thread once a second, so a crash still leaves a trail
(it did, on the console, for every crash).

## The Java -> native direction (activity emulation), found while scoping the video shim

The fake JVM answers calls *from* the guests. On Android the real `SteamLink` activity also calls *into*
`libmain` through exported natives, and `libmain` waits for them (log string
`BCreateDecoder(): Timed out waiting for the video surface`):

- `Java_com_valvesoftware_steamlink_SteamLink_useVideoSurface()Z`: asks libmain whether to use a SurfaceView
  (callback path) or a texture (`createVideoTexture`) for video.
- `..._videoSurfaceCreated(Surface)`, `..._videoSurfaceDestroyed()`, `..._overlaySurfaceCreated(Surface)`,
  `..._overlaySurfaceDestroyed()`, `..._freezeRendering()`, `..._thawRendering()`.

So the host has to *play the activity's role*: call `useVideoSurface`, then deliver the surface-created
callbacks (with fake `Surface` objects that `ANativeWindow_fromSurface` resolves to our video/overlay sinks)
once `SDL_main` is running. The shell has one equivalent, `SteamShellActivity.nativeSendEscape(Z)`.

Other facts from `libmain`'s strings, relevant to the video shim:
- MediaCodec is used **only for H.264/HEVC/AV1** (`video/avc`, `video/hevc`, `video/av01`) in synchronous mode
  (`dequeueInputBuffer`/`dequeueOutputBuffer` polling, no callbacks). Format keys read/written: `width`,
  `height`, `crop-left/right/top/bottom`, `color-standard/range/transfer`, `hdr-static-info`, `low-latency`,
  `operating-rate`, `priority`, `bitrate`, plus Qualcomm `vendor.*` low-latency keys (ignorable).
- Opus and raw audio decoders (`CStreamDecoderOpus/RawAudio`) and the PyroWave decoder are inside `libmain`
  and use SDL audio / GL, not MediaCodec. Only video needs the NVDEC bridge.
- Switch NVDEC has no AV1, so `findBestDecoder("video/av01")` returns null (the host already answers that way).

## Controllers (`source/input/`)

The stock SDL Switch driver (no VID/PID or mapping, blocking controller applet) is silenced; instead each
connected controller is an SDL virtual gamepad with Nintendo's ids: Pro 057e:2009, Joy-Con L 2006, R 2007, pair
and handheld 2008 (a Linux convention; whether the PC recognises it is unverified). Docking keeps the same virtual
pad. Single Joy-Cons are rotated. Minus+Plus = Steam button. L+R+Minus+Plus = our settings panel. On a change:
neutral input, 0.5 s settle, swap virtual pads; if a player lost their controller, show the Controllers screen
without blocking and resume once it is closed and buttons are released.

Motion sensors run only when the PC asks: the one caller of `SDL_SetGamepadSensorEnabled` in libmain is
`CHIDDeviceSDLGamepad::Write`, which handles commands from the PC. Axes follow Moonlight-Switch (f1d672b).

## Valve's stream menu (read from libmain 1.4.9; not yet looked at on the console)

Holding one button for 1 s (`CControllerOverlay::BProcessDeviceState`, 65536 units of 16.16 seconds) opens the tray.
With "Controller Overlay: Default Button", `GetControllerOverlayButton` picks Back if the SDL mapping has Back plus
Start or Guide, so single Joy-Cons are declared without Back and get Start. The tray's keyboard is Valve's own
(`COverlayKeyboard`). `SDL_StartTextInput` (the Switch keyboard) is reached only through `ShowOnScreenKeyboard`: a
request from the PC, or the keyboard button of the touch controls. On the first controller input of a stream libmain
shows "Hold BACK to control remote session", so our button hint does not mention the tray. The tray is drawn with the SDL renderer
(`BShouldUseVideoSurface` is false) using fonts built into libmain.

## Differences from Moonlight-Switch (compared at e4b1845)

| Area | Moonlight-Switch | Here |
|---|---|---|
| Video | zero-copy into its own deko3d renderer | frame copied to memory, then uploaded to an SDL texture |
| Threads | places its known streaming threads on chosen cores | Valve's threads: any core, time-sliced priority |
| HOME / sleep | session left running | PC told to pause (as Valve's Android app) |
| Exit | back to the Homebrew Menu | whole application closes |
| Minus + Plus | its in-game menu; no Steam button combo by default | Steam button |
| Combo wait | 60 ms | 100 ms |
| Keyboard | its own on-screen PC keyboard (single keys, modifiers) | Valve's keyboard in the stream menu; Switch keyboard when the PC asks |
| Controllers lost | player 1 kept on the PC | virtual pad removed, Controllers screen shown |
| Controller type | reported as unknown | reported per type |
| Stick dead zones, rumble strength, button remapping | settings | none (Steam Input can do these on the PC) |
| Applet (Album) mode | runs, reduced | refused with a message |

Taken from it: socket setup with a probed UDP buffer, Wi-Fi priority mode, motion axes, stopping rumble on pause.
Same in both: not suspended in background, exit guarded, media playback state while streaming, stereo audio,
BT.709 limited video, positional A/B/X/Y by default.

## Lifecycle, input and system events
From reading libmain (function names are present), the app's dex, devkitPro's SDL Switch backend (c329016),
libnx (34f912a) and Moonlight-Switch (1a64439). Only the order of calls and HOME pausing (seen in the log) have been seen on the console.

### What Steam Link already does
- Registers `CStreamPlayer::HandleLifeCycleEvent` as an SDL event watch. `SDL_EVENT_WILL_ENTER_BACKGROUND` ->
  `CStreamClient::Pause()` (sends `CPauseMsg`); `SDL_EVENT_DID_ENTER_FOREGROUND` -> `Resume()` (sends
  `CResumeMsg` and reports video/audio data lost, so fresh frames are sent).
- Android `onPause`/`onResume` also call `freezeRendering`/`thawRendering` (and a Wi-Fi lock).
- `CSystemSuspendMsg` is PC -> client ("put this device to sleep"); `CPowerManager::Sleep()` is empty here.
- `SDL_DisableScreenSaver` in `CStreamPlayer::Init`, `SDL_EnableScreenSaver` in `Quit`.
- Touch: native finger messages or mouse emulation, depending on the touch mode.
- Keyboard: the PC can send `CShowOnScreenKeyboardMsg`; the overlay and a three-finger tap toggle it. All use
  `SDL_StartTextInput`, which on Switch is the Horizon inline keyboard. Text input is only started on demand.
- Gyro: `CHIDDeviceSDLGamepad::OnSensorEvent` forwards gamepad sensor events to the PC.

Keep-awake uses `appletSetMediaPlaybackState`, as Moonlight-Switch does; one homebrew report says that alone did not
stop dimming (may need `appletReportUserIsActive`).

### HOME / sleep behaviour (`source/app/lifecycle.c`, `tools/sdl-patches/0002`)
Android does not freeze the process: Steam Link pauses the stream and its network threads stay alive. So the app
asks Horizon not to suspend it (`NoSuspend`, while SDL video is up) and stops itself instead. When the focus
state becomes Background (HOME or sleep; a system applet on top does not count): `freezeRendering`, SDL
will/did-enter-background (libmain sends `CPauseMsg`), audio output paused, keep-awake dropped, and the event
pump blocks. On return the reverse, with `thawRendering` before did-enter-foreground (libmain sends
`CResumeMsg` and requests fresh data). Closing from HOME sends terminating + quit.

Unverified: that the focus message arrives before the console actually sleeps; that the session survives; what
the PC does with the running game on `CPauseMsg`. Video decode does not exist yet, so only the order of calls
is tested (`test/lifecycle_test.c`).

## What's left

1. What is still only "built" on a Switch: the Switch keyboard (touch controls' keyboard button), Wi-Fi dropping
   mid-stream, the Settings panel with the L+R+Minus+Plus combo, rest of the language and keyboard rows above.
2. Sleep and network loss: end the stream at once on waking, maybe reconnect; see "Where things stand".
3. Video performance: measured numbers; try a 30 Mbit/s default limit for headroom.
4. The home screen's connection label (see "Where things stand").
5. HOME menu entry, once it all works.

Open risks: Switch-shim differences the PC harness cannot show. A crash can lose up to the last second of the log.

## Touch controls (PC test, 2026-12)

- Off by default. A four-finger tap during a stream opens Valve's menu with **Enable Touch Controls** (Valve's own tip
  text says the same). Turning it on draws a D-pad, A/B/X/Y, Steam button and bumper arrows over the picture, and
  Steam on the PC announces "Remote Play Touch Controller" as an extra controller. The physical Pro Controller kept
  working at the same time, so touch and Joy-Cons are separate controllers rather than one replacing the other.
- Not verified: pressing the drawn buttons. Injected finger and mouse events did not press them in the harness (they did
  open and operate the four-finger menu), so this could be the test or the app; a real touch is the check.
- While a stream runs, controller input goes to the PC, not to Valve's menus; hold Minus (Back) to reach them.
