#!/usr/bin/env bash
# Build devkitPro's SDL3 Switch port (static) into deps/switch, inside the devkitA64 container.
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p deps/src deps/switch
# Pinned so that the patches in tools/sdl-patches keep applying (branch switch-sdl-3.4).
SDL_COMMIT=c329016c0e338ab4397ad930f83330c9fe058348
if [ ! -d deps/src/SDL ]; then
  git init -q deps/src/SDL
  git -C deps/src/SDL fetch -q --depth 1 https://github.com/devkitPro/SDL "$SDL_COMMIT"
  git -C deps/src/SDL checkout -q FETCH_HEAD
fi
for p in "$PWD"/tools/sdl-patches/*.patch; do
  # skip patches that are already in the tree
  git -C deps/src/SDL apply --reverse --check "$p" 2>/dev/null || git -C deps/src/SDL apply "$p"
done
docker run --rm --user "$(id -u):$(id -g)" -v "$PWD":/work -w /work -e DEVKITPRO=/opt/devkitpro devkitpro/devkita64 bash -c '
  export PATH=$DEVKITPRO/devkitA64/bin:$DEVKITPRO/tools/bin:$PATH
  cmake -S deps/src/SDL -B deps/build-sdl -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/Switch.cmake \
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/work/deps/switch \
        -DSDL_STATIC=ON -DSDL_SHARED=OFF -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF -DSDL_INSTALL_TESTS=OFF \
        -DCMAKE_POSITION_INDEPENDENT_CODE=ON >/dev/null
  cmake --build deps/build-sdl -j"$(nproc)" 2>&1 | tail -5
  cmake --install deps/build-sdl >/dev/null'
ls -la deps/switch/lib
