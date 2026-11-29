# Assets, 2D drawing, text and models

The API is in `engine/include/e360/draw.h` (`#include <e360/draw.h>` also includes `e360.h` and `math.h`). The
`samples/gallery` game uses every function on this page.

## How assets get into a game

Put source art in `<game>/assets/`. `tools/build.sh` converts it with `tools/e360_assets.py` into the `data/` folder
beside the built game, keeping the folder layout. Files in `<game>/data/` are copied unchanged. Load converted files
by their path inside `data/`, for example `loadTexture("textures/bricks.dds")`.

| Source in `assets/` | Becomes | Notes |
|---|---|---|
| `.png .jpg .jpeg .tga .bmp` | `.dds` | DXT1 (opaque) or DXT5 (has alpha), with mipmaps. In a `ui/`, `sprites/` or `fonts/` folder: uncompressed 32-bit, no mipmaps. |
| `.ttf .otf` | `.e3f` | 32 px. `name@48.ttf` makes `name_48.e3f` at 48 px. `name.pixel.ttf` makes an unsmoothed, point-sampled font. |
| `.obj .gltf .glb` | `.e3m` | plus the model's textures as `.dds` beside it (`.mtl` and `.bin` files are read by the converter). |
| anything else (`.wav`, ...) | copied | |

Per-file override of the texture format: `name.argb.png`, `name.dxt1.png` or `name.dxt5.png` (the suffix is
dropped: they become `name.dds`). Conversion is incremental: only changed files are converted again, and outputs
whose source was deleted are removed. The cache is `build/<game>/assets/`.

The tool needs Python 3.8+ with Pillow and NumPy (`pip install pillow numpy`).

## Textures

```cpp
IDirect3DTexture9* bricks = e360::loadTexture("textures/bricks.dds");   // cached by path; nullptr + log line on error
e360::TextureInfo info;
e360::textureInfo(bricks, info);   // width, height, levels, format
```

- `.dds` formats read: DXT1, DXT5, 32-bit A8R8G8B8 / X8R8G8B8 (and A8B8G8R8), 24-bit RGB, L8, A8L8, with mipmaps.
- `loadTextureFromMemory(bytes, size)` loads a `.dds` already in memory (not cached).
- `whiteTexture()` is a 4x4 white texture.
- The engine owns loaded textures and releases them when the game exits. Don't `Release()` them yourself.
- Xbox 360 budget: 512 MB shared by everything. Prefer DXT1 (4 bits per texel) for opaque art, DXT5 (8 bits) when
  alpha matters, uncompressed (32 bits) only for small UI art. Power-of-two sizes are safest.

## 2D drawing

Coordinates are pixels, `(0, 0)` is the top-left of the screen. Draw 2D after the 3D scene:

```cpp
e360::begin2D();     // no depth test, no culling, alpha blending, linear filtering; states are not restored
e360::drawSprite(logo, 40, 40, 256, 128);                          // texture into a rectangle
e360::drawSprite(logo, 40, 200, 256, 128, e360::rgba(255, 255, 255, 128));  // tinted, half transparent
e360::drawRect(0, 0, 400, 60, e360::rgba(0, 0, 0, 160));
e360::drawRectOutline(10, 10, 100, 50, 2, e360::White);
e360::drawLine(0, 0, 200, 100, 3, e360::rgba(255, 0, 0));
e360::end2D();       // draws what is still batched (the engine also does this after render())
```

- `rgba(r, g, b, a = 255)` builds a colour (`0xAARRGGBB`). `White` and `Black` are defined.
- `Sprite` gives full control: destination `x, y, w, h`; source rectangle `u0, v0, u1, v1` (for atlases);
  `color`; `rotation` in radians (clockwise on screen) about `originX, originY` (fractions of `w, h`, default
  centre). Draw it with `drawSprite(texture, sprite)`.
- `drawSpriteFrame(sheet, cols, rows, frame, x, y, w, h)` draws one cell of a sprite sheet (cells numbered
  left-to-right, top-to-bottom; the frame number wraps).
- `setBlend(Blend::Alpha | Blend::Additive | Blend::Opaque)` and `setSpriteFilter(false)` (point sampling for pixel
  art) apply to the following draws; `begin2D()` resets both.
- Batching: consecutive draws with the same texture, blend mode and filter become one draw call (up to 1024 quads).
  Rectangles, lines and the built-in font share one texture, so mixing them costs nothing. Group sprites by texture
  (or put them in one atlas) to keep draw calls low.
- Draws outside `begin2D()`/`end2D()` are ignored (one log line).

## Text

```cpp
e360::drawText(20, 20, "SCORE 1200", e360::rgba(255, 220, 0));         // built-in font, scale 1
e360::drawText(20, 60, "BIG", e360::White, 3);                          // scale 3
e360::drawTextf(20, 120, e360::White, "HP %d / %d", hp, maxHp);         // printf style
e360::Font* title = e360::loadFont("fonts/title.e3f");                  // a converted TrueType font
e360::drawText(title, 20, 200, "Game Over", e360::White);
e360::Vec2 size = e360::measureText(title, "Game Over");               // width, height in pixels
```

- `defaultFont()` is built in: ASCII 32-126, 5x7 pixels in a 6x8 cell, drawn 2x (12x16 pixels at scale 1),
  point-sampled so it stays sharp. It needs no files.
- `loadFont` reads `.e3f` files (cached by path). Fonts converted from `.ttf`/`.otf` include ASCII and Latin-1
  (160-255). Check the font's license before shipping it with a game.
- Text is single-byte (ASCII / Latin-1). `\n` starts a new line, `\t` is four spaces, missing characters draw as `?`.
  `x, y` is the top-left of the first line. `lineHeight(font, scale)` gives the line spacing.

## Models

```cpp
e360::Model* crate = e360::loadModel("models/crate.e3m");   // cached by path; nullptr + log line on error

// in render():
e360::Light light;                    // direction (towards the light), color, ambient
light.direction = {-0.4f, 0.9f, -0.5f};
e360::setLight(light);
e360::Mat4 view = e360::lookAtLH({0, 2, -5}, {0, 0, 0}, {0, 1, 0});
e360::Mat4 viewProj = view * e360::perspectiveLH(60 * e360::kPi / 180, 16.0f / 9.0f, 0.1f, 100.0f);
e360::drawModel(crate, e360::rotationY(angle) * e360::translation({0, 1, 0}), viewProj);
```

- `drawModel(model, world, viewProj, tint = {1,1,1,1})` uses the built-in lit shader (one directional light plus
  ambient, base-colour texture times material colour times `tint`). It turns on depth test/write and back-face
  culling, turns off blending, and leaves its shaders and vertex declaration set.
- A `Model` has one vertex buffer and one index buffer (`index32` when it has more than 65535 vertices) and a list
  of `ModelPart`s, one draw each: `firstIndex`, `indexCount`, `texture` (white if the material has none), `color`,
  `alphaTest` (texture alpha below 0.5 is cut out; set for glTF `MASK`/`BLEND` materials and OBJ materials with
  `map_d`). `boundsMin`/`boundsMax` and the bounding sphere `center`/`radius` are in model space, for culling.
- To draw models with your own shaders: the vertex layout is `ModelVertex` (`px, py, pz, nx, ny, nz, u, v`, 32 bytes:
  POSITION float3, NORMAL float3, TEXCOORD0 float2), and `modelVertexDeclaration()` returns the matching declaration.
  In GLSL the inputs are `location = 0` (position), `10` (normal), `2` (uv); see [SHADERS.md](SHADERS.md).
- Converting from Blender: export OBJ (with normals and UVs) or glTF 2.0 (`.glb` or `.gltf`) with the default
  "+Y up". The converter turns right-handed coordinates into Engine360's left-handed ones by negating Z and keeps
  front faces clockwise, the Direct3D default. `--no-flip` skips that.
- What the converter reads: OBJ `v`/`vt`/`vn`/`f` (polygons are triangulated as fans, negative indices work),
  `mtllib`/`usemtl`, and in `.mtl` files `Kd`, `d`/`Tr`, `map_Kd`, `map_d`. glTF 2.0: the default scene's node
  tree (TRS or matrix), triangle primitives, `POSITION`, `NORMAL`, `TEXCOORD_0`, indices, the base colour factor and
  texture, `alphaMode`; buffers and images from files, data URIs or the GLB binary chunk. Not read: skins,
  animation, morph targets, sparse accessors, other texture channels. Missing normals are computed (smooth, with
  hard edges above 60 degrees).

## Tool reference

```sh
python tools/e360_assets.py texture in.png out.dds [--format auto|dxt1|dxt5|argb] [--no-mips]
python tools/e360_assets.py font in.ttf out.e3f [--size 32] [--pixel]
python tools/e360_assets.py model in.obj|in.gltf|in.glb out.e3m [--scale 1] [--no-flip]
python tools/e360_assets.py game <game-folder> <out-folder>      # what tools/build.sh runs on <game>/assets
```

## File formats

All little-endian. Loaders: `engine/src/assets.cpp` (`.dds`, `.e3m`) and `engine/src/draw2d.cpp` (`.e3f`).

- **.dds**: standard DirectDraw Surface. The converter writes DXT1, DXT5 or A8R8G8B8 with a full mip chain (unless
  `--no-mips`); any DDS tool's output in the formats listed under Textures also loads.
- **.e3f**: `"E3F1"`, u16 lineHeight, u16 baseline, u16 glyphCount, u16 flags (1 = pixel font); glyphCount x
  {u16 code, x, y, w, h; i16 xoff, yoff; u16 advance}; u32 ddsBytes; then a `.dds` atlas (A8R8G8B8, white, coverage
  in alpha). xoff/yoff place the glyph relative to the pen at the top of the line.
- **.e3m**: `"E3M1"`, u32 vertexCount, indexCount, partCount, flags (1 = 32-bit indices); float boundsMin[3],
  boundsMax[3], center[3], radius; partCount x {u32 firstIndex, indexCount; float color[4]; u32 flags (1 = alpha
  test); char texture[64] (relative to the model's folder, empty = none)}; vertexCount x {float position[3],
  normal[3], uv[2]}; indices (u16, or u32 with flag 1).

## Example

```cpp
#include <e360/draw.h>
using namespace e360;

class MyGame : public Game {
    Model* ship = nullptr;
    IDirect3DTexture9* logo = nullptr;
    int score = 0;
public:
    bool init() override {
        ship = loadModel("models/ship.e3m");          // from assets/models/ship.glb
        logo = loadTexture("ui/logo.dds");            // from assets/ui/logo.png (uncompressed, ui/ folder)
        return ship && logo;
    }
    void update(float) override { if (pad(0).hit(A)) score += 100; }
    void render() override {
        device()->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, D3DCOLOR_ARGB(255, 20, 24, 40), 1.0f, 0);
        Mat4 viewProj = lookAtLH({0, 2, -6}, {0, 0, 0}, {0, 1, 0}) *
                        perspectiveLH(60 * kPi / 180, float(width()) / float(height()), 0.1f, 100.0f);
        drawModel(ship, rotationY(float(time())), viewProj);
        begin2D();
        drawSprite(logo, 20, 20, 256, 64);
        drawTextf(20, 100, rgba(255, 220, 0), "SCORE %d", score);
        end2D();
    }
};
E360_GAME(MyGame)
```

This page was drafted by a local model (inkling-2-mini) from `draw.h` and the tool's notes, then corrected and
checked against the code by Claude Opus 5.5. `tests/assets_example/game.cpp` compiles the example above.
