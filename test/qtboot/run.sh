#!/usr/bin/env bash
# Run Valve's Qt menus under qemu on the PC and save a picture of what they paint.
# usage: test/qtboot/run.sh <output-dir> [seconds]
# QEMU_CPU=cortex-a57 runs on the Switch's CPU model (no SHA-512 instructions).
# NICKNAME=<name> pretends the console has that nickname.
# LIVE=<data-dir> joins the network (to find, pair with and stream from a real PC), keeps its settings in
# that folder and takes commands from <output-dir>/cmd (see live.c).
set -euo pipefail
cd "$(dirname "$0")/../.."
out="$(realpath "${1:?output directory}")"
docker build -q -t slink-qtboot test/qtboot >/dev/null
net=(--network none)
if [ -n "${LIVE:-}" ]; then
  net=(--init --name slink-live --network host -v "$(realpath "$LIVE")":/switch/steamlink/data -e LIVE=1 -e DATA_DIR=/switch/steamlink/data
       -e SDL_VIDEO_DRIVER=dummy -e SDL_RENDER_DRIVER=software -e SDL_AUDIO_DRIVER=dummy)
fi
docker run --rm ${QEMU_CPU:+-e "QEMU_CPU=$QEMU_CPU"} ${NICKNAME:+-e "NICKNAME=$NICKNAME"} -e TAPS="${TAPS:-}" ${DOCKED:+-e DOCKED=1} -e RESIZE="${RESIZE:-}" ${TYPE:+-e "TYPE=$TYPE"} -e PAD="${PAD:-}" -e PADSWAP="${PADSWAP:-}" -e PRESS="${PRESS:-}" -e STREAM="${STREAM:-}" -v "$PWD":/src:ro -v "$PWD/sdcard/switch/steamlink/lib":/libs:ro "${net[@]}" -v "$out":/out slink-qtboot bash -c '
  set -e; cd /tmp
  aarch64-linux-gnu-gcc -O1 -g -std=gnu11 -w -I/src/source -I/src/test/qtboot -o boot -rdynamic -no-pie \
    /src/test/qtboot/boot.c /src/test/qtboot/host_shim.c /src/source/loader/elfload.c /src/source/qt/qt_boot.c \
    /src/source/media/window.c /src/source/qt/qt_stubs.c /src/source/shim/path_map.c /src/source/shim/shim_dl.c /src/source/shim/shim_jni.c /src/source/shim/shim_jni_gen.c \
    /src/source/shim/shim_asm.s \
    /src/test/qtboot/pad_host.c /src/source/input/pads.c /src/source/input/pad_logic.c /src/source/ui/settings.c /src/source/app/menu_watch.c \
    /src/test/qtboot/live.c /src/source/app/stream.c /src/source/app/handoff.c /src/source/media/presenter.c \
    /src/source/media/media_codec.c /src/source/media/media_shim.c /src/source/shim/shim_android.c /src/source/shim/shim_sdl.c \
    -I/src/test/qtboot/stubs -lSDL3 -lavcodec -lavutil -Wl,--no-as-needed -ldl -lpthread -lm -lz -lrt
  rm -f /out/frame.ppm
  if [ -n "'"${QT_DEBUG:-}"'" ]; then # QT_DEBUG=1: stop at the crash and print where it was
    QEMU_LD_PREFIX=/usr/aarch64-linux-gnu timeout 300 qemu-aarch64 -g 1234 -E LD_LIBRARY_PATH=/usr/lib/aarch64-linux-gnu ./boot /libs /out/frame.ppm 15 > /out/boot.log 2>&1 &
    timeout 280 gdb-multiarch -batch -q ./boot -ex "set sysroot /usr/aarch64-linux-gnu" -ex "target remote :1234" -ex continue -ex "p \$pc" -ex "x/6i \$pc-12" -ex bt -ex "info registers x0 x1 x2 x8 x30 sp" -ex "x/s \$x0" > /out/gdb.log 2>&1 || true
    exit 0
  fi
  set +e
  QEMU_LD_PREFIX=/usr/aarch64-linux-gnu timeout 1500 qemu-aarch64 ${QEMU_CPU:+-cpu $QEMU_CPU} -E LD_LIBRARY_PATH=/usr/lib/aarch64-linux-gnu ./boot /libs /out/frame.ppm '"${2:-20}"' > /out/boot.log 2>&1
  echo "exit status $?"'
if [ -f "$out/frame.ppm" ]; then
  python3 -I - "$out" <<'PY'
import struct, sys, zlib
d = open(sys.argv[1] + '/frame.ppm', 'rb').read()
head = d.split(b'\n', 3)
w, h = map(int, head[1].split()); px = head[3]
rows = b''.join(b'\0' + px[y * w * 3:(y + 1) * w * 3] for y in range(h))
chunk = lambda t, b: struct.pack('>I', len(b)) + t + b + struct.pack('>I', zlib.crc32(t + b))
open(sys.argv[1] + '/frame.png', 'wb').write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(rows)) + chunk(b'IEND', b''))
print("picture:", sys.argv[1] + '/frame.png')
PY
fi
