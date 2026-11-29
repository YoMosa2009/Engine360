# AGENTS.md: Engine360 for AI coding agents

Read this first. It is the operating manual for AI models and agents (Claude Code, Codex, Antigravity/Gemini, Cursor,
Copilot and others) working in this folder. `CLAUDE.md` and `GEMINI.md` point here.

## What Engine360 is

Engine360 is a small C++ game engine for **Xbox 360 homebrew**. One game source builds for:

| Target | Command | Backend | Status |
|---|---|---|---|
| Windows PC | `sh tools/build.sh pc <game>` | real Direct3D 9 | built and tested |
| Xbox 360 (modded console, Aurora) | `sh tools/build.sh xbox360 <game>` | xsdk + Xenos (`default.xex`) | built, tested in Xenia; real-console run pending |
| Browser | `sh tools/build.sh browser <game>` | Emscripten, WebGL2 | builds; not yet run in a page |
| Xbox Series X\|S (Developer Mode) | `sh tools/build.sh xbox-series <game>` | UWP + Direct3D 11 | renderer tested on PC (`pc-d3d11`); UWP package not yet built |
| PC, Series renderer test | `sh tools/build.sh pc-d3d11 <game>` | Direct3D 11 | built and tested |

The current state of every item is in `docs/ROADMAP.md`. Update it when you change something.

Games are plain C++17: a class that implements `e360::Game` (`init`, `update`, `render`), registered with
`E360_GAME(MyGame)`. `e360/draw.h` adds textures and models loaded from files, 2D sprites, shapes and text
(`docs/ASSETS.md`); art goes in `<game>/assets/` and the build converts it. Rendering goes through a **Direct3D 9 subset** (`IDirect3DDevice9`). It is real D3D9 on PC.
The other backends implement exactly the methods declared in `engine/platform/xbox360/include/d3d9.h`. Shaders are
written twice, in HLSL (PC and D3D11) and GLSL (Xbox 360 and browser), and loaded by name.

## Quick start (copy these)

```sh
# from the Engine360 folder, in Git Bash on Windows
python tools/new_game.py mygame                  # creates games/mygame from samples/hello360
sh tools/build.sh pc games/mygame --smoke 120    # build, then run the game with --smokeframes 120; prints e360_log.txt
build/mygame/pc/mygame.exe --smokeframes 90 --screenshot 60 build/mygame/pc/shot.bmp   # game flags: save frame 60
sh tools/build.sh xbox360 games/mygame           # Xbox 360 default.xex (needs WSL Debian + xsdk)
powershell -NoProfile -ExecutionPolicy Bypass -File tools/xenia_smoke.ps1 -Game mygame -Capture   # run it in Xenia
sh tools/build.sh pc samples/gallery --smoke 60  # the sample that uses every drawing helper
sh tools/test_all.sh                             # the engine self-test; must stay all PASS/SKIP
```

To check what a build draws, take a screenshot and look at it (convert BMP/PPM to PNG with Python PIL if your viewer
needs it). On PC use `--screenshot <frame> <file.bmp>`. On Xbox 360 use `tools/xenia_smoke.ps1 -Capture`, which writes
`build/<game>/xenia/<time>/emulator_storage/cache/e360_frame.ppm` (quarter size, frame 12).

## Folder map

```
engine/include/e360/e360.h      the core public API (read it; it is short)
engine/include/e360/draw.h      textures/models from files, 2D sprites, rectangles, lines, text (docs/ASSETS.md)
engine/include/e360/math.h      Vec3, Mat4, lookAtLH, perspectiveLH, ... (row vectors, v * M)
engine/include/e360/util/       optional proven helpers (LOD budget, cull tree, asset pack, PCM streaming, SHA-256)
engine/src/app.cpp              main loop, window/device, input, shaders by name, files, log, screenshots
engine/src/audio.cpp            PCM sounds on XAudio2 (real on PC; backends elsewhere)
engine/src/draw2d.cpp           2D batcher + fonts;  engine/src/assets.cpp: .dds / .e3m loaders, drawModel
engine/shaders/                 the engine's built-in shader pairs (e360_sprite, e360_model); names e360_* are reserved
engine/platform/xbox360/        D3D9/Win32/XInput/XAudio2 on xsdk (d3d9.cpp is the GPU layer), Makefile, entry point
engine/platform/browser/        the same API on WebGL2 / Web Audio (Emscripten), Makefile, shell.html
engine/platform/d3d11/          the same D3D9 API on Direct3D 11 (Xbox Series X|S and the pc-d3d11 test target)
engine/platform/xbox_series/    UWP CoreWindow app for Xbox Developer Mode (CMake + manifest + tiles)
samples/hello360/               the starter game (copy it; tools/new_game.py does)
samples/gallery/                every drawing helper; assets/ holds source art (PNG, OBJ, glTF, GLB)
tests/api_example/              the docs/API.md example; must keep compiling (tests/assets_example: docs/ASSETS.md)
tools/                          build.sh, build_shaders.py, e360_assets.py, new_game.py, test_all.sh, xenia_smoke.ps1,
                                env.sh (tool paths; tools/local.env overrides), setup_xbox360_wsl.sh, setup_browser_wsl.sh
docs/                           API, architecture, shaders, platforms, toolchain, Xbox Series, roadmap, provenance
build/                          all outputs (ignored by git; safe to delete)
```

## Rules for agents

1. **Run `sh tools/test_all.sh` before and after engine or tool changes.** Report its table honestly: PASS, FAIL or
   SKIP, and why. Never call something "works on Xbox 360" from a PC or Xenia result alone; say which it was.
2. **Game code uses only the D3D9 subset** in `engine/platform/xbox360/include/d3d9.h`. If you need a D3D9 call that
   is not declared there, add it to that header and implement it in all three non-PC backends
   (`xbox360/d3d9.cpp`, `browser/webgl.cpp`, `d3d11/d3d11.cpp`), or don't use it.
3. **Every shader is a pair** with the same name: `shaders/<name>.vs.hlsl` + `shaders/<name>.vert`, or
   `<name>.ps.hlsl` + `<name>.frag`. Change both together. Rules are in `docs/SHADERS.md`. In short:
   - constant register N: HLSL `register(cN)`, GLSL `layout(location = N) uniform vec4|mat4`;
   - sampler stage N: HLSL `sampler2D X : register(sN)`, GLSL `layout(binding = N) uniform sampler2D X`;
   - vertex input locations: 0 POSITION, 1 COLOR0, 2+n TEXCOORDn, 10 NORMAL;
   - matrices: row_major in HLSL with `mul(v, M)`, `v * M` in GLSL;
   - pixel shader inputs must be declared in the same order as the vertex shader's outputs (Direct3D 11 needs this).
4. **Prefer FLOAT vertex attributes.** Packed byte attributes (D3DCOLOR, UBYTE4N) are byte-swapped on the big-endian
   Xbox 360 and need `.zyxw`/`.wzyx` swizzles in GLSL. See `docs/PLATFORMS.md`.
5. **Xbox 360 limits matter**: 512 MB shared RAM, 10 MB eDRAM render target, 1280x720 output, a slow in-order PowerPC
   CPU and a slow USB drive. Budget memory, keep draw calls low (hundreds, not thousands), load data in large reads.
6. **Files**: put source art (PNG, TTF, OBJ/glTF) in `<game>/assets/`; the build converts it into `data/`
   (`.dds`, `.e3f`, `.e3m`). Put ready-made files (WAV, your own binaries) in `<game>/data/`. Load by path inside
   `data/`: `loadTexture("textures/x.dds")`, `loadModel("models/x.e3m")`, `readFile("levels/1.bin")`. Never
   hard-code drive letters; `game:\` exists only on the Xbox 360. Your own binary formats must be read as
   little-endian with explicit byte reads (the Xbox 360 CPU is big-endian).
7. **Do not edit generated files** (`build/**`, `e360_shaders.gen.h`, `shader_bundle.inc`). Change the sources and rebuild.
8. **Keep `docs/ROADMAP.md` current**: tick items you finish (with what verified them) and add what you find.
9. **Keep attribution**: files from the Fortnite360 project keep their origin notes (`docs/PROVENANCE.md`). Add your
   own short "(Made by <agent/model>)" note to substantial new code if the owner asks for tags.
10. Never commit secrets, signing keys or certificates (`build/xbox-series-cert/` is ignored).

## How a frame runs

`e360::run` (engine/src/app.cpp): create window + device, `Game::init()`, then every frame:
poll input (keyboard via window messages, pads via XInput), `Game::update(dt)`, `BeginScene`, `Game::render()`,
`EndScene`, `Present`. The engine never clears for you. `--smokeframes N` quits after N frames (automated runs).

## Common tasks

- **Draw something new**: create vertex/index buffers (`e360::createVertexBuffer`/`createIndexBuffer`), a vertex
  declaration (`device()->CreateVertexDeclaration`), load shaders with `e360::vertexShader("name")`, set constants with
  `e360::setVertexConstants`, then `DrawIndexedPrimitive`. `samples/hello360/game.cpp` does all of this in ~200 lines.
- **2D/UI and text**: `#include <e360/draw.h>`; in `render()` after the 3D scene: `begin2D()`, `drawSprite`,
  `drawRect`, `drawText(x, y, "text", rgba(...))`, `drawTextf`, `end2D()`. Sprite sheets: `drawSpriteFrame`.
- **Textures and models from files**: add `assets/textures/x.png` or `assets/models/x.glb` to the game, then
  `loadTexture("textures/x.dds")` / `loadModel("models/x.e3m")` and `drawModel(model, world, viewProj)`.
- **Sound**: `e360::loadWav("sounds/jump.wav")` (16-bit PCM WAV) or `e360::makeSound(...)`, then `e360::play(sound)`.
- **Input**: `const e360::Pad& p = e360::pad(0);` sticks `p.lx/ly/rx/ry`, triggers `p.lt/rt`, buttons
  `p.held(e360::A)` / `p.hit(e360::A)`. On PC the keyboard drives pad 0 when no controller is connected.
- **Platform-specific code**: `#if defined(E360_XBOX360)` (also E360_PC, E360_BROWSER, E360_XBOX_SERIES, E360_D3D11).

## Toolchains

`tools/env.sh` sets where the tools are (`E360_W64DEVKIT`, `E360_XENIA`, `E360_WSL_DISTRO`, `E360_EMSDK`); defaults
are `toolchain/` inside this folder and the WSL paths the setup scripts install to. A git-ignored `tools/local.env`
overrides them per machine. Setup from scratch: `docs/TOOLCHAIN.md` (w64devkit for PC; `tools/setup_xbox360_wsl.sh`
for xsdk + PowerPC GCC in WSL Debian; `tools/setup_browser_wsl.sh` for Emscripten; Visual Studio UWP tools for Xbox
Series). If a target's toolchain is missing, `test_all.sh` reports SKIP for it; say so rather than guessing.

## Running on real hardware

- **Xbox 360**: copy `build/<game>/xbox360/usb/<game>/` (default.xex + data) to the FAT32 USB drive, then on the
  console add the folder in Aurora (Settings > Content > Manage Paths > Add, depth 1, Scan) or launch `default.xex`
  from Aurora's file manager. The log is written to `e360_log.txt` beside the xex (and `default.log`).
- **Xbox Series X|S**: Developer Mode console, install the `.msix`/`.appx` through Xbox Device Portal. Details in
  `docs/XBOX_SERIES.md`. This is Microsoft's supported homebrew route: no console modification.
