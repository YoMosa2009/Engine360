# Engine360 roadmap and progress tracker

Status: `[x]` done and verified (how) · `[~]` written, not fully verified · `[ ]` not started.
Agents: tick items when they are verified, say how, and add new findings at the bottom of the right section.

## v0.1: split from Fortnite360 (2026-11-29, Claude Opus 5.5)

- [x] Standalone folder `G:\Engine360` with its own git repository. No Fortnite code or assets.
- [x] Public API `e360.h` + `math.h`: game loop, input (4 pads + keyboard), D3D9 device, shaders by name, files,
      log, sounds, screenshots, smoke frames. Verified: hello360 + docs/API.md example build and run.
- [x] Xbox 360 backend extracted and decoupled (D3D9-on-Xenos, shaders, audio mixer, async log, platform, watchdog
      entry). Verified: `default.xex` builds; Xenia runs 120 frames, clean exit, captured frame matches PC.
- [x] Browser backend extracted (WebGL2 / Web Audio). Verified: builds and links. **Not yet run in a page.**
- [x] Windows D3D9 target. Verified: 120 frames, screenshot.
- [x] Direct3D 11 backend (for Xbox Series X|S), with build-time SM 4.0 shaders, texture-slot mapping and
      VS/PS linkage fix-up. Verified on PC (`pc-d3d11`): frame matches D3D9 (`test_all.sh`).
- [~] Xbox Series X|S UWP app (CoreWindow, Windows.Gaming.Input, manifest, tiles, CMake, signing script).
      Written; **not compiled** (no VS UWP C++ tools / Windows SDK on this PC).
- [x] Shader tool for all platforms; `new_game.py`; `build.sh`; `test_all.sh`; `xenia_smoke.ps1` with capture.
- [x] Docs: README, AGENTS.md (+ CLAUDE.md, GEMINI.md), API, ARCHITECTURE, SHADERS, PLATFORMS, TOOLCHAIN,
      XBOX_SERIES, PROVENANCE, this tracker.

## Next: verification on real targets

- [ ] Run hello360 and gallery on a real Xbox 360 (Aurora, USB): picture, text sharpness, controller, rumble, sound,
      exit to dashboard, log.
- [ ] Run the browser build in a page served with COOP/COEP headers: picture, gamepad, keyboard, audio.
- [ ] Install Visual Studio UWP C++ tools + Windows SDK, compile the `xbox-series` target, fix compile errors.
- [ ] Install on a Developer Mode Xbox Series X|S, switch the app type to Game, test picture/gamepad/sound/log.

## v0.2: drawing and assets (2026-11-29, Claude Opus 5.5)

- [x] Text: built-in 5x7 pixel font (no files needed), `.e3f` fonts from TTF/OTF (`e360_assets.py font`),
      `drawText`, `drawTextf`, `measureText`, `lineHeight`. Verified: gallery + hello360 HUD on PC D3D9, PC D3D11 and
      Xenia (frame captures); Arial-converted font loads on all three.
- [x] 2D sprite batcher (`draw.h`): sprites with source rectangles, rotation and tint, sprite sheets, rectangles,
      outlines, lines; alpha/additive/opaque blending; linear/point filtering; one draw per run of the same texture.
      Verified as above.
- [x] Texture loading: `.dds` DXT1, DXT5, 32/24-bit, L8, A8L8 with mipmaps; build-time PNG/JPG/TGA conversion with
      a DXT1/DXT5 encoder (round-trip PSNR checked by `test_all.sh`). Verified on PC D3D9, D3D11 and Xenia.
- [x] Models: `.e3m` format, converter for OBJ (+MTL), glTF 2.0 and GLB (node transforms, embedded or external
      buffers and images, base colour, alpha mode), `loadModel`, `drawModel` with the built-in lit shader, bounds.
      Verified: crate.obj, pyramid.gltf (nested transforms, embedded PNG), gem.glb on PC D3D9, D3D11 and Xenia.
- [x] Build integration: `<game>/assets/` converted incrementally into `data/` for every target; engine built-in
      shaders (`engine/shaders/e360_*`) bundled for all platforms.
- [x] Public-ready toolchain setup: `tools/env.sh` + git-ignored `tools/local.env`, `setup_xbox360_wsl.sh` (xsdk
      pinned at 608c29f; pin and patch checked against a clean clone), `setup_browser_wsl.sh`. The full setup scripts
      have not been run on a fresh machine.
- [ ] Browser: gallery builds (`game.data` preloaded); not run in a page yet (see above).

## v0.3: things most games need next

- [ ] Simple scene helpers: camera, transforms, frustum culling (`sphere_cull_tree.h`).
- [ ] Streaming music (`stream_wave_reader.h`) and a looping-sound API.
- [ ] Save data API (USB `game:\` on 360, LocalState on Series, IndexedDB in the browser).
- [ ] Fixed-timestep option for physics/gameplay.
- [ ] Text beyond Latin-1 (UTF-8, larger atlases); scissor/clipping rectangles for UI.

## v0.4: bigger systems (bring generic versions over from Fortnite360)

- [ ] Skinned animation (Fortnite360 `anim.inc` has a 360-tuned skinning path).
- [ ] Collision: triangle-mesh queries and a character controller (Fortnite360 `player.inc`).
- [ ] Networking: UDP transport + HTTPS on the Xbox 360 via Mbed TLS (Fortnite360 `net.inc`, `xbox360/https.cpp`).
- [ ] Signed over-the-air updates (Fortnite360 `engine/update/`, Monocypher Ed25519).
- [ ] Dedicated/headless Linux target for servers and CI (Fortnite360 `engine/dedicated/`).
- [ ] Profiling overlay: frame/GPU phase timings (Fortnite360's per-pass GPU marks).

## Possible: move Fortnite360 onto Engine360

Fortnite360 still builds from its own copy of these backends. Moving it means pointing its builds at
`engine/platform/*` and keeping its shader-variant selection as a game-side hook. Do this only after Engine360's
backends are verified on the console, and as its own reviewed change in that project.

## Findings log

- 2026-11-29: GLSL vertex inputs must use the D3D9 usage locations (0 POSITION, 1 COLOR0, 2+n TEXCOORDn, 10 NORMAL).
  Location 1 for a normal made xsdk reject the layout ("lacks an input the shader fetches") and draw nothing.
- 2026-11-29: Xenia needs `--readback_resolve=full` for CPU readback of resolves (captures were all black without it),
  and `game:\` is read-only in Xenia (captures and logs fall back to `cache:`).
- 2026-11-29: Direct3D 11 links VS outputs to PS inputs by register. SM3-style POSITION-first structs shifted
  every TEXCOORD; `build_shaders.py` now moves POSITION last and records linkage, and the backend checks each pair.
- 2026-11-29: SM 4.0 numbers textures (t#) separately from samplers (s#); the tool maps each texture to its sampler's
  D3D9 stage.
- 2026-11-29 (v0.2): the first Xenia run after new shaders captured only the clear colour (draws skipped while Xenia
  compiled host shaders); later runs were correct. `test_all.sh` now retries a blank capture once.
- 2026-11-29 (v0.2): real Direct3D 9 needs a half-pixel shift for 1:1 texel mapping in 2D; `begin2D` applies it on the
  PC D3D9 target only (D3D11 and WebGL2 don't need it). Xenia captures are quarter size, so 1:1 text sharpness on
  the Xbox 360 is still to be checked on the console.
