# Architecture

## The seam: one Direct3D 9-shaped API, four implementations

Engine360 games and the engine core (`engine/src/`) are written against Win32-style windowing, **Direct3D 9**, XInput
and XAudio2. Every target gets those APIs from somewhere:

| Target | Win32 / XInput / XAudio2 | Direct3D 9 | Shader compiler (`D3DCompile`) |
|---|---|---|---|
| PC | real Windows | real `d3d9.dll` | real `d3dcompiler_47.dll` (HLSL at start-up) |
| Xbox 360 | `platform/xbox360/platform.cpp`, `audio.cpp` on xsdk | `platform/xbox360/d3d9.cpp` on xsdk's Xenos layer | `platform/xbox360/shaders.cpp`: looks up precompiled Xenos microcode |
| Browser | `platform/browser/platform.cpp`, `audio.cpp` on Emscripten | `platform/browser/webgl.cpp` on WebGL2 | `webgl.cpp`: looks up converted GLSL ES |
| Xbox Series X\|S | `platform/xbox_series/main_uwp.cpp` (CoreWindow, Windows.Gaming.Input) + real XAudio2 | `platform/d3d11/d3d11.cpp` on Direct3D 11 | `platform/d3d11/d3d11_compile.cpp`: looks up precompiled SM 4.0 bytecode |
| PC, Series renderer test (`pc-d3d11`) | real Windows | `platform/d3d11/d3d11.cpp` | `d3d11_compile.cpp` |

The non-PC backends declare the subset they implement in stand-in headers (`platform/xbox360/include/*.h`, reused by
the browser and D3D11 backends). That header is the contract: a D3D9 call works everywhere only if it is declared
there.

This design came from Fortnite360, which ran a large game on all of these unchanged. Its benefit is that a game
can be written and debugged on a PC with normal tools, then rebuilt for the console without code changes.

## Shaders by name

A shader is a pair of files: HLSL (Shader Model 3) for PC and Direct3D 11, GLSL 4.50 for Xbox 360 and the browser.
`tools/build_shaders.py` writes, per game and platform:

- `e360_shaders.gen.h`: every HLSL source, tagged with `// @shader:<name>.<vs|ps>;`;
- `shader_bundle.inc`: the platform's compiled or converted form, keyed by the same tag.

`e360::vertexShader("lit")` passes the tagged HLSL to `D3DCompile`. On PC the real compiler compiles it. Elsewhere the
backend's `D3DCompile` finds the entry whose tag appears in the source and returns a blob that names it. Then
`CreateVertexShader` uses that entry. See [SHADERS.md](SHADERS.md).

## The frame loop (`engine/src/app.cpp`)

```
run(argc, argv)
  createGame(); game->configure(config); parse --smokeframes / --screenshot
  window (inert on Xbox 360; CoreWindow on Series) -> Direct3DCreate9 -> CreateDevice (+ D24S8 depth)
  D3DCompile = real compiler or the backend's lookup; audioInit()
  game->init()
  loop: pollInput (messages / CoreWindow events, XInput x4, keyboard -> pad 0)
        game->update(dt)        dt clamped to 0.1 s
        BeginScene; game->render(); EndScene; [screenshot]; Present
  game->shutdown(); audioShutdown()
```

Xbox 360 start-up (`platform/xbox360/xbox_main.cpp`): starts the async log writer and a 5-second watchdog that writes
GPU and frame state to `default.log`, so a hang shows where it stopped. It reads optional `launch_args.txt`, calls
`e360::run`, drains the GPU and returns to the dashboard.

## What the Xbox 360 backend does for you (from Fortnite360)

- **GPU layer** (`d3d9.cpp`, ~1,200 lines): render targets in eDRAM with resolves, tiled textures, DXT/BC uploads in
  the GPU's byte order, vertex fetch patching per declaration, constant caching, fence-tracked buffer renaming so the
  CPU and GPU overlap, a watchdog trace of the last GPU commands, and diagnostic frame captures.
- **Shaders**: GLSL -> SPIR-V (glslang) -> Xenos microcode (xsdk's xost, with this project's math repair in
  `tools/patch_xost_math.py`).
- **Audio** (`audio.cpp`): a software mixer thread feeding 48 kHz 5.1 frames to the console's audio driver.
- **Log** (`async_log.cpp`): a bounded background writer so USB writes never stall a frame.
- **Platform** (`platform.cpp`): time, files, controllers and rumble (XAM), thread placement and dashboard exit.

## Optional utilities (`engine/include/e360/util/`)

Header-only pieces proven in Fortnite360 that games can use: `stable_lod_budget.h` (triangle budget search),
`world_lod.h` (LOD hysteresis), `sphere_cull_tree.h` (static broad-phase culling), `frame_buckets.h` (per-frame
draw bucketing), `frame_pressure.h` (detect a console missing 30 FPS), `asset_pack.h` (one-file asset container with
a little-endian index for big-endian reads), `stream_wave_reader.h` / `async_wave_reader.h` (PCM streaming),
`sha256_stream.h`, `controller_look.h` (stick-to-camera response), `normal_pixel.h`.

## Drawing helpers (`engine/include/e360/draw.h`, v0.2)

Built on the same D3D9 subset, so they work on every backend without backend changes:

- `engine/src/assets.cpp`: `.dds` texture loading (DXT1/DXT5/32-bit/L8/A8L8 with mipmaps; texels are converted to the
  CPU's byte order, and the Xbox 360 backend converts DXT blocks), `.e3m` static models, and `drawModel` with the
  built-in `e360_model` shader.
- `engine/src/draw2d.cpp`: a sprite batcher (one dynamic vertex buffer appended with `D3DLOCK_NOOVERWRITE` and
  restarted with `D3DLOCK_DISCARD`, a static quad index buffer, one draw per run of the same texture/blend/filter),
  the built-in 5x7 pixel font and `.e3f` fonts, with the `e360_sprite` shader.
- Built-in shaders live in `engine/shaders/` (names start with `e360_`) and are bundled with every game's shaders.
- `tools/e360_assets.py` converts PNG/JPG/TGA, TTF/OTF and OBJ/glTF/GLB into those formats at build time, so the
  console never decodes PNG or parses text formats. See [ASSETS.md](ASSETS.md).

## What is not in the engine (yet)

Scene graph, physics, skinned animation, UI widgets, networking and an editor. Fortnite360
has game-specific versions of several of these. The plan for bringing generic versions across is in
[ROADMAP.md](ROADMAP.md).
