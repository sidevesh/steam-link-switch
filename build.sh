#!/usr/bin/env bash
# Build the Switch NRO inside the official devkitA64 container (no local toolchain needed).
set -euo pipefail
cd "$(dirname "$0")"
[ -f deps/switch/lib/libSDL3.a ] || tools/build-sdl3.sh   # first run: build devkitPro's SDL3 port
docker run --rm --user "$(id -u):$(id -g)" -v "$PWD":/work -w /work -e DEVKITPRO=/opt/devkitpro devkitpro/devkita64 \
    bash -c 'export PATH=$DEVKITPRO/devkitA64/bin:$DEVKITPRO/tools/bin:$PATH; make -j"$(nproc)" "$@"' _ "$@"
