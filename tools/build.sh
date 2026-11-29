#!/bin/sh
# Engine360 build driver (Git Bash on Windows).
#   tools/build.sh pc      <game-folder> [--run] [--smoke N]
#   tools/build.sh pc-d3d11 <game-folder> [--run] [--smoke N]   (the Xbox Series X|S graphics backend, on a PC)
#   tools/build.sh xbox360 <game-folder>          (needs WSL Debian with xsdk; see docs/TOOLCHAIN.md)
#   tools/build.sh browser <game-folder>          (needs WSL with emsdk)
#   tools/build.sh xbox-series <game-folder>      (needs Visual Studio UWP C++ tools + Windows SDK; docs/XBOX_SERIES.md)
# Output: build/<game>/<platform>/ inside the Engine360 folder. data/ beside the binary = the game's data/ folder plus
# its assets/ folder converted by tools/e360_assets.py (PNG/JPG/TGA -> .dds, TTF/OTF -> .e3f, OBJ/glTF -> .e3m).
set -eu
ENGINE_ROOT=$(cd "$(dirname "$0")/.." && pwd)
. "$ENGINE_ROOT/tools/env.sh"
PLATFORM=${1:?usage: build.sh pc|pc-d3d11|xbox360|browser|xbox-series <game-folder>}
GAME=$(cd "${2:?missing game folder}" && pwd)
shift 2
NAME=$(basename "$GAME")
OUT="$ENGINE_ROOT/build/$NAME/$PLATFORM"
mkdir -p "$OUT"
RUN=0 SMOKE=0
while [ $# -gt 0 ]; do
  case "$1" in
    --run) RUN=1 ;;
    --smoke) SMOKE=$2; shift ;;
    *) echo "unknown option $1" >&2; exit 2 ;;
  esac
  shift
done
# Windows path -> WSL path (G:/x, G:\x or /g/x -> /mnt/g/x)
wslpath_of() {
  p=$(cygpath -m "$1" 2>/dev/null || echo "$1")
  d=$(echo "$p" | cut -c1 | tr 'A-Z' 'a-z')
  echo "/mnt/$d$(echo "$p" | cut -c3-)"
}
ENGINE_SOURCES=$(ls "$ENGINE_ROOT"/engine/src/*.cpp)
# data/ beside the binary = <game>/data copied + <game>/assets converted (textures .dds, fonts .e3f, models .e3m)
copy_data() {
  rm -rf "$1/data"
  if [ -d "$GAME/data" ]; then cp -r "$GAME/data" "$1/data"; fi
  if [ -d "$GAME/assets" ]; then  # converted once into a cache (only changed files are redone), then copied
    python "$ENGINE_ROOT/tools/e360_assets.py" game "$GAME" "$ENGINE_ROOT/build/$NAME/assets"
    mkdir -p "$1/data" && cp -r "$ENGINE_ROOT/build/$NAME/assets"/* "$1/data/"
  fi
}

case "$PLATFORM" in
pc)
  W64=$E360_W64DEVKIT
  command -v cygpath >/dev/null && W64=$(cygpath -u "$W64")
  [ -d "$W64/bin" ] && export PATH="$W64/bin:$PATH"
  command -v g++ >/dev/null || { echo "g++ not found: install w64devkit (docs/TOOLCHAIN.md) or set E360_W64DEVKIT" >&2; exit 1; }
  python "$ENGINE_ROOT/tools/build_shaders.py" --platform pc --game "$GAME" --out "$OUT"
  SOURCES=$(ls "$GAME"/*.cpp "$GAME"/src/*.cpp 2>/dev/null || true)
  g++ -O2 -std=c++17 -Wall -Wno-unused-function -DE360_PC -I"$ENGINE_ROOT/engine/include" -I"$OUT" \
    $ENGINE_SOURCES $SOURCES \
    -o "$OUT/$NAME.exe" -ld3d9 -lxinput9_1_0 -luser32 -lgdi32 -lxaudio2_9 -lole32 ${GAME_LIBS:-}
  copy_data "$OUT"
  echo "built $OUT/$NAME.exe"
  if [ "$RUN" = 1 ] || [ "$SMOKE" != 0 ]; then
    if [ "$SMOKE" != 0 ]; then "$OUT/$NAME.exe" --smokeframes "$SMOKE"; else "$OUT/$NAME.exe"; fi
    echo "--- e360_log.txt"; cat "$OUT/e360_log.txt"
  fi
  ;;
pc-d3d11)
  W64=$E360_W64DEVKIT
  command -v cygpath >/dev/null && W64=$(cygpath -u "$W64")
  [ -d "$W64/bin" ] && export PATH="$W64/bin:$PATH"
  command -v g++ >/dev/null || { echo "g++ not found: install w64devkit (docs/TOOLCHAIN.md) or set E360_W64DEVKIT" >&2; exit 1; }
  python "$ENGINE_ROOT/tools/build_shaders.py" --platform d3d11 --game "$GAME" --out "$OUT"
  SOURCES=$(ls "$GAME"/*.cpp "$GAME"/src/*.cpp 2>/dev/null || true)
  D11="$ENGINE_ROOT/engine/platform/d3d11"
  g++ -O2 -std=c++17 -Wall -Wno-unused-function -DE360_D3D11 -I"$D11/include" -I"$D11" -I"$ENGINE_ROOT/engine/include" -I"$OUT"     $ENGINE_SOURCES "$D11/d3d11.cpp" "$D11/d3d11_compile.cpp" $SOURCES     -o "$OUT/$NAME.exe" -ld3d11 -ldxgi -lxinput9_1_0 -luser32 -lgdi32 -lxaudio2_9 -lole32 ${GAME_LIBS:-}
  copy_data "$OUT"
  echo "built $OUT/$NAME.exe (Direct3D 11 backend)"
  if [ "$RUN" = 1 ] || [ "$SMOKE" != 0 ]; then
    if [ "$SMOKE" != 0 ]; then "$OUT/$NAME.exe" --smokeframes "$SMOKE"; else "$OUT/$NAME.exe"; fi
    echo "--- e360_log.txt"; cat "$OUT/e360_log.txt"
  fi
  ;;
xbox360)
  WG=$(wslpath_of "$GAME"); WO=$(wslpath_of "$OUT"); WE=$(wslpath_of "$ENGINE_ROOT")
  wsl.exe -d "$E360_WSL_DISTRO" -u root --exec bash -lc \
    "make -j8 -f '$WE/engine/platform/xbox360/Makefile' GAME='$WG' OUT='$WO'"
  copy_data "$OUT"
  rm -rf "$OUT/usb" && mkdir -p "$OUT/usb/$NAME" && cp "$OUT/default.xex" "$OUT/usb/$NAME/"
  [ -d "$OUT/data" ] && cp -r "$OUT/data" "$OUT/usb/$NAME/data"
  echo "built $OUT/default.xex; copy $OUT/usb/$NAME to the USB drive (FAT32) and launch default.xex from Aurora"
  ;;
browser)
  copy_data "$OUT"
  WG=$(wslpath_of "$GAME"); WO=$(wslpath_of "$OUT"); WE=$(wslpath_of "$ENGINE_ROOT")
  wsl.exe -d "$E360_WSL_DISTRO" -u root --exec bash -lc \
    "export EMSDK_QUIET=1; . '$E360_EMSDK/emsdk_env.sh' && make -j8 -f '$WE/engine/platform/browser/Makefile' GAME='$WG' OUT='$WO'"
  echo "built $OUT/index.html + game.js/game.wasm (serve with COOP/COEP headers)"
  ;;
xbox-series)
  python "$ENGINE_ROOT/tools/build_shaders.py" --platform d3d11 --game "$GAME" --out "$OUT/shaders"
  copy_data "$OUT"
  command -v cmake >/dev/null || { echo "cmake not found (install CMake 3.21+ or Visual Studio's CMake)" >&2; exit 3; }
  CERT="$ENGINE_ROOT/build/xbox-series-cert/Engine360Developer.pfx"
  [ -f "$CERT" ] || powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$(cygpath -w "$ENGINE_ROOT/tools/xbox_series_cert.ps1")"
  GEN=${E360_VS_GENERATOR:-Visual Studio 18 2026}
  PKG=$(echo "$NAME" | tr -cd 'A-Za-z0-9')
  cmake -S "$ENGINE_ROOT/engine/platform/xbox_series" -B "$OUT/vs" -G "$GEN" -A x64 -DCMAKE_SYSTEM_NAME=WindowsStore     -DCMAKE_SYSTEM_VERSION=10.0 -DE360_GAME_DIR="$GAME" -DE360_SHADER_DIR="$OUT/shaders" -DE360_DATA_DIR="$OUT/data" -DE360_GAME_NAME="$PKG"     -DE360_CERT="$(cygpath -w "$CERT")"
  cmake --build "$OUT/vs" --config Release
  echo "built: the .appx/.msix package is under $OUT/vs (AppPackages). Install it on the console with Xbox Device Portal."
  ;;
*) echo "unknown platform $PLATFORM (pc, pc-d3d11, xbox360, browser, xbox-series)" >&2; exit 2 ;;
esac
