#!/bin/sh
# Engine360 self-test: builds and runs everything this machine can, then prints a PASS/FAIL/SKIP table.
#   sh tools/test_all.sh            (from the Engine360 folder, in Git Bash)
# Run it before and after changing anything under engine/ or tools/. Exit code 0 = no FAIL.
cd "$(dirname "$0")/.." || exit 2
ROOT=$(pwd)
. tools/env.sh
W64=$E360_W64DEVKIT
command -v cygpath >/dev/null && W64=$(cygpath -u "$W64")
# w64devkit is put on PATH only for the step that calls g++ directly: its sh.exe is a native Windows program, and
# Git Bash rewrites /paths in the environment it passes to those (build.sh adds w64devkit itself).
LOG="$ROOT/build/test_all.log"
mkdir -p build && : > "$LOG"
RESULTS=""
FAILED=0
record() { RESULTS="$RESULTS$(printf '%-34s %s' "$1" "$2")\n"; [ "$2" = FAIL ] && FAILED=1; }
step() {  # step <name> <command...>
  name=$1; shift
  echo "=== $name" >> "$LOG"
  if "$@" >> "$LOG" 2>&1; then record "$name" PASS; else record "$name" FAIL; fi
}
shot_ok() {  # the screenshot exists and is not a single flat colour
  python -c "
from PIL import Image; import sys
im=Image.open(sys.argv[1]).convert('RGB'); lo,hi=zip(*im.getextrema())
sys.exit(0 if max(h-l for l,h in zip(lo,hi))>40 else 1)" "$1"
}

step "utility headers compile" env PATH="$W64/bin:$PATH" sh -c 'for h in engine/include/e360/util/*.h; do echo "#include <e360/util/$(basename $h)>" | g++ -std=c++17 -fsyntax-only -Iengine/include -x c++ - || exit 1; done'
step "pc: build hello360" sh tools/build.sh pc samples/hello360
step "pc: run 120 frames + screenshot" sh -c 'build/hello360/pc/hello360.exe --smokeframes 120 --screenshot 100 build/hello360/pc/test.bmp && grep -q "clean exit" build/hello360/pc/e360_log.txt'
step "pc: screenshot has content" shot_ok build/hello360/pc/test.bmp
step "pc: docs/API.md example builds" sh -c 'sh tools/build.sh pc tests/api_example --smoke 10'
step "pc: README example builds + runs" sh -c 'sh tools/build.sh pc tests/readme_example --smoke 10 | grep -q "clean exit"'
step "pc: docs/ASSETS.md example builds" sh tools/build.sh pc tests/assets_example
step "assets: DDS encoder round-trip" python -c "
import sys; sys.path.insert(0, 'tools'); import e360_assets as t, io, numpy as np
from PIL import Image
src = Image.open('samples/gallery/assets/textures/glass.png').convert('RGBA')
for fmt, need in (('dxt1', 30), ('dxt5', 30), ('argb', 99)):
    data, _ = t.dds_bytes(src, fmt, True)
    back = np.asarray(Image.open(io.BytesIO(data)).convert('RGBA'), float)
    ch = 3 if fmt == 'dxt1' else 4
    mse = ((np.asarray(src, float)[..., :ch] - back[..., :ch]) ** 2).mean()
    psnr = 99 if mse == 0 else 10 * np.log10(255 ** 2 / mse)
    print(fmt, round(psnr, 1), 'dB'); assert psnr >= need, fmt"
step "pc: build gallery (assets, 2D, text)" sh tools/build.sh pc samples/gallery
FONT=${E360_TEST_FONT:-C:/Windows/Fonts/arial.ttf}
[ -f "$FONT" ] && python tools/e360_assets.py font "$FONT" build/gallery/title.e3f --size 36 >> "$LOG" 2>&1
add_font() { [ -f build/gallery/title.e3f ] && mkdir -p "$1/fonts" && cp build/gallery/title.e3f "$1/fonts/"; return 0; }
add_font build/gallery/pc/data
step "pc: gallery run + screenshot" sh -c 'build/gallery/pc/gallery.exe --smokeframes 90 --screenshot 80 build/gallery/pc/test.bmp && grep -q "gallery: assets ok" build/gallery/pc/e360_log.txt && grep -q "clean exit" build/gallery/pc/e360_log.txt'
step "pc: gallery screenshot has content" shot_ok build/gallery/pc/test.bmp
step "pc-d3d11: build hello360" sh tools/build.sh pc-d3d11 samples/hello360
step "pc-d3d11: run 120 frames" sh -c 'build/hello360/pc-d3d11/hello360.exe --smokeframes 120 --screenshot 100 build/hello360/pc-d3d11/test.bmp && grep -q "clean exit" build/hello360/pc-d3d11/e360_log.txt'
step "pc-d3d11: matches the D3D9 frame" python -c "
from PIL import Image, ImageChops
a=Image.open('build/hello360/pc/test.bmp').convert('L'); b=Image.open('build/hello360/pc-d3d11/test.bmp').convert('L')
h=ImageChops.difference(a,b).histogram(); share=sum(h[48:])/sum(h); print('pixels differing by >48:',round(share*100,2),'%')
raise SystemExit(0 if share<0.25 else 1)"
step "pc-d3d11: build + run gallery" sh -c 'sh tools/build.sh pc-d3d11 samples/gallery && { [ ! -f build/gallery/title.e3f ] || { mkdir -p build/gallery/pc-d3d11/data/fonts && cp build/gallery/title.e3f build/gallery/pc-d3d11/data/fonts/; }; } && build/gallery/pc-d3d11/gallery.exe --smokeframes 90 --screenshot 80 build/gallery/pc-d3d11/test.bmp && grep -q "gallery: assets ok" build/gallery/pc-d3d11/e360_log.txt'
step "pc-d3d11: gallery matches D3D9" python -c "
from PIL import Image, ImageChops
a=Image.open('build/gallery/pc/test.bmp').convert('L'); b=Image.open('build/gallery/pc-d3d11/test.bmp').convert('L')
h=ImageChops.difference(a,b).histogram(); share=sum(h[48:])/sum(h); print('pixels differing by >48:',round(share*100,2),'%')
raise SystemExit(0 if share<0.05 else 1)"

if wsl.exe -l -q 2>/dev/null | tr -d '\0\r' | grep -qx "$E360_WSL_DISTRO"; then
  step "xbox360: build default.xex" sh tools/build.sh xbox360 samples/hello360
  XENIA=$E360_XENIA
  if [ -f "$XENIA" ]; then
    # Xenia skips draws while it compiles host shaders for the first time (cold pipeline cache), so a capture can
    # show only the clear colour on the first run after a shader change: xenia_frame retries once.
    xenia_frame() {  # xenia_frame <game>: run 120 frames with a capture; succeed when the frame has content
      for try in 1 2; do
        powershell.exe -NoProfile -ExecutionPolicy Bypass -File tools/xenia_smoke.ps1 -Game "$1" -Frames 120 -Capture || return 1
        CAP=$(ls -d build/$1/xenia/*/ 2>/dev/null | tail -1)
        grep -aq "clean exit" "${CAP}emulator_storage/cache/default.log" || return 1
        shot_ok "${CAP}emulator_storage/cache/e360_frame.ppm" && return 0
        echo "capture empty on try $try (cold Xenia shader cache?)"
      done
      return 1
    }
    step "xbox360: Xenia hello360 frame" xenia_frame hello360
    step "xbox360: build gallery" sh -c 'sh tools/build.sh xbox360 samples/gallery && { [ ! -f build/gallery/title.e3f ] || { mkdir -p build/gallery/xbox360/usb/gallery/data/fonts && cp build/gallery/title.e3f build/gallery/xbox360/usb/gallery/data/fonts/; }; }'
    xenia_gallery() { xenia_frame gallery && grep -aq "gallery: assets ok" "$(ls -d build/gallery/xenia/*/ | tail -1)emulator_storage/cache/default.log"; }
    step "xbox360: Xenia gallery frame" xenia_gallery
  else record "xbox360: Xenia run" "SKIP (no Xenia; set E360_XENIA)"; fi
  if MSYS_NO_PATHCONV=1 wsl.exe -d "$E360_WSL_DISTRO" -u root --exec test -f "$E360_EMSDK/emsdk_env.sh"; then
    step "browser: build (WebGL2)" sh tools/build.sh browser samples/hello360
    step "browser: build gallery (WebGL2)" sh tools/build.sh browser samples/gallery
  else record "browser: build" "SKIP (no emsdk in WSL)"; fi
else
  record "xbox360 / browser" "SKIP (no WSL $E360_WSL_DISTRO)"
fi
if command -v cmake >/dev/null && [ -d "/c/Program Files (x86)/Windows Kits/10/Include" ]; then
  step "xbox-series: UWP package build" sh tools/build.sh xbox-series samples/hello360
else
  record "xbox-series: UWP package build" "SKIP (needs Visual Studio UWP C++ tools + Windows SDK)"
fi

printf "\nEngine360 self-test (details: build/test_all.log)\n"
printf "$RESULTS"
exit $FAILED
