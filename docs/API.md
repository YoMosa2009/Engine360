# Engine360 API reference

Engine360 is a small C++ game engine targeting Windows PC (real Direct3D 9), Xbox 360 (xsdk/Xenos backend) and the browser (WebGL2 backend). The same game source builds for all three platforms. Games implement the `e360::Game` interface and register themselves with `E360_GAME(MyGame)`. One header, `e360/e360.h`, is the public API; `e360/math.h` adds small vectors and 4x4 matrices. "PC" refers to Windows, Xbox 360 to the Xbox 360 backend, and browser to the WebGL2 backend.

## Platform

- `e360::Platform platform()` — returns the build target (`Platform::PC`, `Platform::Xbox360`, `Platform::Browser`). Header notes: the same source builds for all three.
- `const char* platformName()` — returns the platform name (PC / Xbox 360 / browser).

## Game lifecycle and Config

- `struct Config` — filled in by `Game::configure` before the window/device exist. Fields: `title` (default `"Engine360 Game"`), `width`/`height` (default 1280x720), `vsync` (default `true`), and `smokeFrames` (default 0; >0 quits after this many frames for automated tests, also `--smokeframes N`). Platform note (from the header): The Xbox 360 always renders 1280x720.
- `struct Game` — the interface a game implements. Virtual `~Game()`, virtual `void configure(Config&)` (no-op default), pure virtual `bool init()` (device and input exist; load resources; return false to stop with a logged error), pure virtual `void update(float dt)` (fixed order: input polled, then update, then render), pure virtual `void render()` (between BeginScene/EndScene; the engine clears nothing and presents after), and virtual `void shutdown()` (no-op default).
- `e360::Game* createGame()` — implemented by `E360_GAME(Type)`, which expands to a function returning `new Type()`.
- `int run(int argc, char** argv)` — the engine's main loop, called by each platform's entry point. Command-line options: `--smokeframes N` (quit after N frames) and `--screenshot <frame> <file.bmp>` (PC/browser: save that frame; Xbox 360 in Xenia: `tools/xenia_smoke.ps1 -Capture`).
- `#define E360_GAME(Type)` — registers a game of type `Type` as the engine's `createGame()`.

## Input

- `e360::Pad` — a pad struct: `connected` (bool), `lx, ly, rx, ry` (sticks, -1..1 after a radial dead zone, up = +y), `lt, rt` (triggers, 0..1), and `down`/`pressed`/`released` uint16_t Button masks (held now / went down / went up this frame). Methods: `bool held(Button b) const`, `bool hit(Button b) const`.
- `e360::Button` — Xbox 360 controller buttons, XInput values, plain enum values (use `e360::A`, `e360::Start`, ...): DPadUp 0x0001, DPadDown 0x0002, DPadLeft 0x0004, DPadRight 0x0008, Start 0x0010, Back 0x0020, LeftThumb 0x0040, RightThumb 0x0080, LB 0x0100, RB 0x0200, A 0x1000, B 0x2000, X 0x4000, Y 0x8000.
- `const Pad& pad(int index = 0)` — access the pad. Platform note (from the header): Pad 0 on PC/browser also reflects the keyboard when no controller is connected: WASD = left stick, arrows = right stick, Space = A, E = X, Q = Y, Shift = B, Enter = Start, Esc = Back.
- `void rumble(int index, float low, float high)` — 0..1 motors.
- `bool keyDown(int vk)` — PC/browser keyboard (VK_* / 'A'..'Z'); always false on Xbox 360.
- `bool keyPressed(int vk)` — PC/browser keyboard (VK_* / 'A'..'Z'); always false on Xbox 360. (Same platform note as `keyDown`; both are keyboard queries.)

## Graphics device and helpers

- `IDirect3DDevice9* device()` — the Direct3D 9 device. Platform note (from the header): Only the subset in `engine/platform/xbox360/include/d3d9.h` works on every platform.
- `int width()` / `int height()` — device/window pixel dimensions.
- `IDirect3DTexture9* createTexture(int w, int h, const uint32_t* argb)` — simple texture helper; 0xAARRGGBB texels, one mip level.
- `IDirect3DVertexBuffer9* createVertexBuffer(const void* data, unsigned bytes)` — simple vertex-buffer helper.
- `IDirect3DIndexBuffer9* createIndexBuffer(const uint16_t* indices, unsigned count)` — simple index-buffer helper.
- `void setVertexConstants(unsigned reg, const float* data, unsigned float4Count)` — upload a row-major 4x4 matrix (or count float4 registers) to vertex constant registers.
- `void setPixelConstants(unsigned reg, const float* data, unsigned float4Count)` — upload a row-major 4x4 matrix (or count float4 registers) to pixel constant registers.

Textures and models from files, 2D sprites, rectangles, lines and text are in `e360/draw.h`: see
[ASSETS.md](ASSETS.md).

## Shaders

- `IDirect3DVertexShader9* vertexShader(const char* name)` — shader by name; cached; nullptr (and a log line) when missing.
- `IDirect3DPixelShader9* pixelShader(const char* name)` — same rules as the vertex shader.
- Platform note (from the header): shaders come from the game's `shaders/` folder (`<name>.vs.hlsl` / `<name>.ps.hlsl` for PC, `<name>.vert` / `<name>.frag` GLSL for Xbox 360 and browser; `tools/build_shaders.py` bundles them). See [SHADERS.md](SHADERS.md).

## Math

 Convention: row vectors, `v' = v * M`, matrices stored row-major (`m[row*4+col]`); upload with `setVertexConstants(reg, m.m, 4)`. HLSL declares `row_major float4x4 M : register(cN);` and writes `mul(float4(p,1), M)`; GLSL declares `layout(location=N) uniform mat4 M;` and writes `vec4(p,1) * M`. Projections are left-handed with depth 0..1 (D3D); the backends map that for Xenos and WebGL.

- `e360::Vec2`, `e360::Vec3`, `e360::Vec4` — vector structs (`Vec3` has `+`, `-`, `*float`, unary `-`, `+=`).
- `dot(Vec3, Vec3)`, `cross(Vec3, Vec3)`, `length(Vec3)`, `normalize(Vec3)` — basic vector math (normalize returns zero vector if length ≤ 1e-8).
- `clampf(float, float lo, float hi)`, `lerpf(float a, float b, float t)`, `kPi` — scalar helpers.
- `struct Mat4 { float m[16]; static identity(); float& at(int row, int col); float at(int row, int col) const; }` — 4x4 row-major matrix.
- `operator*(const Mat4&, const Mat4&)` — matrix multiply.
- `transformPoint(Vec3, const Mat4&)` — transform a point.
- `translation(Vec3)`, `scaling(Vec3)`, `rotationX(float)`, `rotationY(float)`, `rotationZ(float)` — build matrices.
- `lookAtLH(Vec3 eye, Vec3 target, Vec3 up)` — left-handed view matrix (D3DXMatrixLookAtLH).
- `perspectiveLH(float fovY, float aspect, float zn, float zf)` — left-handed perspective, vertical field of view in radians, depth 0..1 (D3DXMatrixPerspectiveFovLH).
- `orthoPixels(float w, float h)` — pixel-space orthographic projection: (0,0) top-left, (w,h) bottom-right, depth 0..1.

## Time

- `double time()` — seconds since start.
- `float frameDelta()` — seconds, clamped to 0.1.
- `uint64_t frameIndex()` — frame counter.

## Files

- `std::string dataPath(const char* relative)` — the full path of a file in the game's data folder. Platform note (from the header): paths relative to the game's `data/` folder (PC: next to the .exe; Xbox 360: `game:\data`; browser: `/game/data`).
- `bool readFile(const char* relative, std::vector<uint8_t>& out)` — read a relative file into `out` (over the same `data/` root).

## Logging

- `void log(const char* format, ...)` — logs to `e360_log.txt` (beside the executable) and the debugger / Xbox default.log / browser console.
- `[[noreturn]] void fatal(const char* format, ...)` — same logging targets; terminates.

## Audio

- `struct Sound` — opaque sound handle.
- `Sound* loadWav(const char* relative)` — load a WAV file relative to the data folder. Platform note (from the header): WAV files must be PCM 16-bit.
- `Sound* makeSound(const int16_t* samples, size_t frames, int channels, int sampleRate)` — build a sound from 16-bit PCM samples (mono or stereo).
- `void play(Sound* sound, float volume = 1.0f, float pitch = 1.0f)` — play a sound.
- `void setMasterVolume(float volume)` — set master volume.

## Quitting

- `void quit()` — leave the loop after this frame. Platform note (from the header): on Xbox 360 returns to the dashboard.

## Minimal example

```cpp
#include "e360/e360.h"   // Engine360 public API

class ColorGame : public e360::Game {
    uint32_t color = 0xFF204080;  // 0xAARRGGBB
public:
    bool init() override { return true; }

    void update(float dt) override {
        if (e360::pad().hit(e360::A)) {
            color = (color == 0xFF204080) ? 0xFFFF4040 : 0xFF204080;
        }
    }

    void render() override {
        // Engine presents after render(); clear the target manually.
        e360::device()->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, color, 1.0f, 0);
    }
};

E360_GAME(ColorGame)
```

The game registers via `E360_GAME(ColorGame)`, which `createGame()` resolves to; the platform entry point calls `e360::run(argc, argv)`. The screen starts blue and toggles red whenever A is pressed.

The example compiles as-is: put it in `games/<name>/game.cpp` (or run `python tools/new_game.py <name>`) and build with `tools/build.sh pc games/<name> --smoke 60`.
