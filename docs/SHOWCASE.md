# Showcase

Frames captured by Engine360's own tools (`--screenshot` on PC, `tools/xenia_smoke.ps1 -Capture` for the Xbox 360)
during `tools/test_all.sh` runs on 2026-11-29. Same game code on every target.

| | Windows PC, Direct3D 9 | Windows PC, Direct3D 11 (Xbox Series renderer) | Xbox 360 build in Xenia |
|---|---|---|---|
| **gallery** | ![](images/gallery.png) | ![](images/gallery_d3d11.png) | ![](images/gallery_xbox360_xenia.png) |
| **hello360** | ![](images/hello360_pc.png) | ![](images/hello360_d3d11.png) | ![](images/hello360_xbox360_xenia.png) |

- **gallery** (`samples/gallery`): models converted from OBJ (crate), glTF with nested transforms and an embedded
  texture (pyramid) and GLB (gem); DXT1 bricks under a DXT5 alpha gradient; a pixel-art sprite sheet and rotated,
  tinted sprites; additive lines; the built-in pixel font and a TrueType font converted by `tools/e360_assets.py`.
  Animation is time-based, so the frames differ slightly between captures.
- **hello360** (`samples/hello360`): the starter game, a lit 3D scene with a HUD.
- Xbox 360 frames are the emulator's quarter-size capture (320x180), shown at 2x. Xenia proves the `default.xex` runs
  and draws; real-console results are tracked in [ROADMAP.md](ROADMAP.md).
