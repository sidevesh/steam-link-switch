# Building and testing

Notes for people who want to build Steam Link Switch themselves or work on it.

## Build

Needs Docker (uses the official `devkitpro/devkita64` image; nothing else to install).

```sh
./build.sh            # -> steamlink.nro (first run also builds the SDL3 Switch port into deps/)
```

## Install

1. Download Steam Link from APKMirror (the `.apkm` bundle, version 1.4.9 was used for analysis).
2. Extract its arm64 libraries and stage the SD card tree:
   ```sh
   tools/extract-libs.sh ~/Downloads/com.valvesoftware.steamlink_*.apkm
   cp steamlink.nro sdcard/switch/steamlink/
   ```
3. Copy the contents of `sdcard/` onto the root of your Switch SD card
   (result: `/switch/steamlink/steamlink.nro` and `/switch/steamlink/lib/*.so`).

## Tests

Host-side tests need no Switch (Docker only; the ELF loader test runs Valve's real libraries under qemu):

```sh
test/run.sh        # needs tools/extract-libs.sh to have been run
```

1. **ABI layout + constants** (`test/layout_test.c`): every struct and constant in `source/shim/guest_abi.h`
   is compile-time checked against real aarch64 Linux headers (stat, dirent, tm, sockaddr, msghdr,
   addrinfo, errno numbers, socket options, ...). A wrong offset fails the build instead of corrupting memory.
2. **ELF loader** (`test/host_test.c`): loads libc++, the H.264/AV1 parsers, runs their constructors and
   calls into them.
3. **Fake JVM**, **controllers**, **settings**, **video decoder** (real H.264/HEVC), **menu/stream hand-off**,
   **pipe/epoll replacements**, **pause/resume order** and the **patched SDL touch driver**.

`test/qtboot/run.sh <outdir>` boots Valve's menus on the PC and saves a picture of them (see `docs/STATUS.md`).

`tools/sdl-patches/` holds our changes to devkitPro's SDL (touch, background and dock handling, controllers, audio, keyboard);
`tools/build-sdl3.sh` applies them. `build.sh` only builds SDL when it is missing, so run `tools/build-sdl3.sh` after changing a patch.

`tools/coverage.py` reports which of the libraries' imports the shim provides.

## Test helpers

`test/qtboot/run.sh` takes a few options for the PC test: `LIVE=<folder>` to find, pair with and stream from a real PC;
`PAD=pro|dual|handheld|left|right` for the controller; `DOCKED=1`; `QEMU_CPU=cortex-a57` to run on the Switch's CPU model;
`NICKNAME=<name>` to pretend the console has that nickname. In `LIVE` mode, commands go into `<outdir>/cmd`:
`tap X Y`, `fingers N X Y [seconds]`, `press NAME [seconds]`, `wait SECONDS`, `quit`.
