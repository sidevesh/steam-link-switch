# Steam Link Switch

Play your PC games on a Nintendo Switch with **Steam Link**, without rebooting into Android.

Steam Link Switch is a homebrew app for a Switch running custom firmware (Atmosphère). It runs Valve's own Steam Link
app, so it looks and works like the Android version: find your PC, pair once with a 4-digit code, and stream any game
from Steam to the Switch screen or your TV.

> **Status: not yet tested on a real Switch.** On a PC, using an emulated Switch-like processor, it found a real gaming
> PC, paired, streamed Steam with sound, took controller input and stopped cleanly. Everything that depends on the
> console itself (hardware video decoding, speed, the on-screen keyboard) is untested. Please report what you see.

## Screenshots

These come from the PC test, not from a Switch.

| | |
|---|---|
| ![Welcome](docs/screenshots/01-welcome.png) | ![Ready to play](docs/screenshots/02-ready.png) |
| ![Settings](docs/screenshots/03-settings.png) | ![Controllers](docs/screenshots/04-controllers.png) |
| ![Streaming settings](docs/screenshots/05-streaming-settings.png) | ![Stream menu](docs/screenshots/06-stream-menu.png) |
| ![Touch controls](docs/screenshots/07-touch-controls.png) | |

## Features

- **Stream from Steam** on your PC over your home network (Remote Play), including Big Picture and your games.
- **Easy pairing:** the app finds your PC; type the 4-digit code into Steam on the PC once.
- **Controllers:** Pro Controller, a pair of Joy-Cons, handheld mode, or a single Joy-Con held sideways. Several
  players at once. If a controller disconnects, the Switch's own Controllers screen appears.
- **Touch controls:** tap with four fingers during a stream and choose *Enable Touch Controls* to draw a D-pad and
  buttons on the screen. Steam sees them as an extra controller next to your physical ones. (Pressing the drawn
  buttons has not been checked yet.)
- **Motion controls and rumble** when the game asks for them, each with an on/off switch.
- **Typing:** the Switch keyboard opens when a game or Steam needs text; number boxes get a number pad.
- **Your Switch's name in Steam:** the console nickname shows up in Steam's list of paired devices.
- **Docked or handheld:** menus are drawn at 1080p on a TV, and follow the console's language.
- **Sleep and HOME:** the PC stream pauses when you press HOME or the Switch sleeps, like the Android app, and the
  screen stays on while you stream.
- **Steam's own menu** by holding Minus: keyboard, mouse control, volume, performance graph, stop streaming.
- **Log files** (`log.txt`) to help work out what went wrong.

## What you need

- A Switch with Atmosphère custom firmware, and the Homebrew Menu.
- A PC running Steam on the same network.
- The Steam Link app file (APK) from **your own copy**. Valve's app is not included here.

## Install

1. Download Steam Link (version 1.4.9 was used) as an `.apkm` file from APKMirror.
2. Build the app and unpack the Steam Link libraries from your APK. This needs Docker; see
   [docs/DEVELOPING.md](docs/DEVELOPING.md):
   ```sh
   ./build.sh
   tools/extract-libs.sh ~/Downloads/com.valvesoftware.steamlink_*.apkm
   cp steamlink.nro sdcard/switch/steamlink/
   ```
3. Copy the contents of the `sdcard/` folder to the root of your Switch's SD card.

## Use

Start **Steam Link** from the Homebrew Menu. Hold **R** while opening a game, then pick the app, so it gets enough
memory (don't use the Album shortcut).

| Press | What happens |
|---|---|
| **Hold Minus** | Steam Link's stream menu |
| **Minus + Plus** | Steam button |
| **L + R + Minus + Plus** | Settings: motion, rumble, button layout, Steam button combo |
| **Four fingers on the screen** | Menu with *Enable Touch Controls* and *Stop Streaming* |

(With a single Joy-Con, use its Plus or Minus button and SL/SR instead.)

Closing the app closes everything. If something goes wrong, send `log.txt` and `log.prev.txt` from
`/switch/steamlink/` (and `log.failed.txt` if it exists).

## Not done yet

- Testing on a real Switch. This is the big one.
- Reconnecting after a network drop is left to Steam Link's own behaviour.
- No HOME-menu icon yet; that comes after it is proven to work.
- PyroWave (a low-latency video mode) is not supported.

## More

- [docs/STATUS.md](docs/STATUS.md): what works, what was found, open risks.
- [docs/DEVELOPING.md](docs/DEVELOPING.md): building and testing.

## Notice

For personal use. This is an unofficial fan project; it is not made, endorsed or supported by Valve or Nintendo.
Steam and Steam Link are trademarks of Valve Corporation; Nintendo Switch is a trademark of Nintendo. No Valve
code or artwork is included in this repository, so you supply the Steam Link app yourself.
