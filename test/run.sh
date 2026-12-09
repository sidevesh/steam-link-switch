#!/usr/bin/env bash
# Host-side tests (no Switch needed): ABI layout/constant checks and the ELF loader under qemu.
# usage: test/run.sh [libdir]   (libdir defaults to sdcard/switch/steamlink/lib, from tools/extract-libs.sh)
set -euo pipefail
cd "$(dirname "$0")/.."
LIBS="${1:-$PWD/sdcard/switch/steamlink/lib}"
docker build -q -t slink-host-test test >/dev/null
docker run --rm -v "$PWD":/src:ro -v "$LIBS":/libs:ro slink-host-test bash -c '
  set -eo pipefail; mkdir -p /out && cd /out
  echo "== ABI layout + constants vs aarch64 Linux headers"
  aarch64-linux-gnu-gcc -std=gnu11 -Wall -Wextra -Wno-enum-compare -I/src/source -o layout_test /src/test/layout_test.c && echo "layout: OK"
  echo; echo "== fake JVM (JNI) driven like libmain/libshell"
  aarch64-linux-gnu-gcc -O1 -g -std=gnu11 -Wall -Wextra -Wno-unused-parameter -I/src/source -o jni_test /src/test/jni_test.c /src/source/shim/shim_jni.c /src/source/shim/shim_jni_gen.c
  qemu-aarch64 -L /usr/aarch64-linux-gnu ./jni_test 2>&1 | grep -vE "^ok "
  echo; echo "== controller mapping, Steam button and controller changes"
  aarch64-linux-gnu-gcc -O1 -g -std=gnu11 -Wall -Wextra -I/src/source -o pad_test /src/test/pad_test.c /src/source/input/pad_logic.c
  qemu-aarch64 -L /usr/aarch64-linux-gnu ./pad_test | grep -vE "^ok "
  echo; echo "== settings panel"
  gcc -O1 -g -std=gnu11 -Wall -Wextra -fsanitize=address,undefined -I/src/source -o settings_test /src/test/settings_test.c /src/source/ui/settings.c
  ./settings_test | grep -vE "^ok "
  echo; echo "== video decoder (AMediaCodec on FFmpeg) with real H.264 and HEVC"
  gcc -O1 -g -std=gnu11 -Wall -Wextra -I/src/source -o media_test /src/test/media_test.c /src/source/media/media_codec.c /src/source/media/window.c $(pkg-config --cflags --libs libavcodec libavutil) -pthread
  for c in "libx264 -tune zerolatency -f h264 t.h264" "libx265 -x265-params bframes=0:frame-threads=1:log-level=none -f hevc t.hevc"; do
    ffmpeg -loglevel error -y -f lavfi -i testsrc2=size=640x360:rate=60 -frames:v 30 -pix_fmt yuv420p -c:v $c
  done
  ./media_test | grep -vE "^ok "
  echo; echo "== menu <-> stream hand-off"
  gcc -O1 -g -std=gnu11 -Wall -Wextra -I/src/source -o handoff_test /src/test/handoff_test.c /src/source/app/handoff.c -pthread
  ./handoff_test | grep -vE "^ok "
  echo; echo "== pipe, socketpair, eventfd and epoll replacements"
  gcc -O1 -g -std=gnu11 -Wall -Wextra -fsanitize=address,undefined -I/src/source -o vfd_test /src/test/vfd_test.c /src/source/shim/vfd.c -pthread
  ./vfd_test | grep -vE "^ok "
  echo; echo "== HOME/sleep pause and resume order"
  aarch64-linux-gnu-gcc -O1 -g -std=gnu11 -Wall -Wextra -I/src/test/stubs/lifecycle -I/src/source -o lifecycle_test /src/test/lifecycle_test.c /src/source/app/lifecycle.c
  qemu-aarch64 -L /usr/aarch64-linux-gnu ./lifecycle_test | grep -vE "^ok "
  if [ -f /src/deps/src/SDL/src/video/switch/SDL_switchtouch.c ]; then
    echo; echo "== patched SDL touch driver"
    mkdir -p t/video/switch && cp -r /src/test/stubs/touch/events t/ && cp /src/test/stubs/touch/video/SDL_sysvideo.h t/video/ && cp /src/deps/src/SDL/src/video/switch/SDL_switchtouch.c t/video/switch/
    aarch64-linux-gnu-gcc -O1 -g -std=gnu11 -Wall -I/src/test/stubs/touch -c -o touch_sdl.o t/video/switch/SDL_switchtouch.c
    aarch64-linux-gnu-gcc -O1 -g -std=gnu11 -Wall -I/src/test/stubs/touch -c -o touch_test.o /src/test/touch_test.c
    aarch64-linux-gnu-gcc -o touch_test touch_test.o touch_sdl.o
    qemu-aarch64 -L /usr/aarch64-linux-gnu ./touch_test | grep -vE "^ok "
  else
    echo; echo "== patched SDL touch driver: SKIPPED (run tools/build-sdl3.sh first)"
  fi
  echo; echo "== ELF loader against the real Steam Link libraries (qemu-aarch64)"
  aarch64-linux-gnu-gcc -O1 -g -std=gnu11 -Wall -Wextra -Wno-unused-parameter -I/src/source -o host_test /src/test/host_test.c /src/source/loader/elfload.c -ldl
  qemu-aarch64 -L /usr/aarch64-linux-gnu ./host_test /libs 2>&1 | grep -vE "^ok " '
