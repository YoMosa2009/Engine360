// Engine360 public API. One header for games: window/device, frame loop, gamepad + keyboard input, shaders by name,
// files, logging, simple audio and texture helpers. The same game source builds for Windows PC (real Direct3D 9),
// Xbox 360 (xsdk/Xenos backend) and the browser (WebGL2 backend). See AGENTS.md and docs/API.md.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string>
#include <vector>
#include <windows.h>
#include <d3d9.h>
#include <xinput.h>

// Exactly one platform macro is defined: E360_PC, E360_XBOX360, E360_BROWSER or E360_XBOX_SERIES.
// E360_D3D11 is also defined when the Direct3D 11 backend is used (Xbox Series X|S, or the pc-d3d11 test target).
#if defined(FN_XBOX360)
#define E360_XBOX360 1
#elif defined(FN_BROWSER)
#define E360_BROWSER 1
#elif defined(E360_UWP)
#define E360_XBOX_SERIES 1
#else
#define E360_PC 1
#endif

namespace e360 {

#define E360_VERSION "0.2.0"

enum class Platform { PC, Xbox360, Browser, XboxSeries };
Platform platform();
const char* platformName();  // "pc", "xbox360", "browser", "xbox-series"
const char* backendName();   // "d3d9", "xenos (xsdk)", "webgl2", "d3d11"

// Filled in by Game::configure before the window/device exist. The Xbox 360 always renders 1280x720; Xbox Series
// renders at the size of its CoreWindow.
struct Config {
    std::string title = "Engine360 Game";
    int width = 1280, height = 720;
    bool vsync = true;
    unsigned smokeFrames = 0;  // >0: quit after this many frames (automated tests; also --smokeframes N)
};

// Xbox 360 controller buttons (XInput values).
enum Button : uint16_t {
    DPadUp = 0x0001, DPadDown = 0x0002, DPadLeft = 0x0004, DPadRight = 0x0008, Start = 0x0010, Back = 0x0020,
    LeftThumb = 0x0040, RightThumb = 0x0080, LB = 0x0100, RB = 0x0200, A = 0x1000, B = 0x2000, X = 0x4000, Y = 0x8000,
};
struct Pad {
    bool connected = false;
    float lx = 0, ly = 0, rx = 0, ry = 0;  // sticks, -1..1 after a radial dead zone (up = +y)
    float lt = 0, rt = 0;                  // triggers, 0..1
    uint16_t down = 0, pressed = 0, released = 0;  // Button masks: held now, went down / up this frame
    bool held(Button b) const { return (down & b) != 0; }
    bool hit(Button b) const { return (pressed & b) != 0; }
};
// Pad 0 on PC/browser also reflects the keyboard when no controller is connected:
// WASD = left stick, arrows = right stick, Space = A, E = X, Q = Y, Shift = B, Enter = Start, Esc = Back.
const Pad& pad(int index = 0);
void rumble(int index, float low, float high);  // 0..1 motors
bool keyDown(int vk);      // PC/browser keyboard (VK_* / 'A'..'Z'); always false on Xbox 360
bool keyPressed(int vk);

// Graphics: the Direct3D 9 device. Only the subset in engine/platform/xbox360/include/d3d9.h works on every platform.
IDirect3DDevice9* device();
int width();
int height();

// Shaders by name, from the game's shaders/ folder (<name>.hlsl for PC + <name>.vert/.frag GLSL for Xbox 360 and
// browser; tools/build_shaders.py bundles them). Cached; nullptr (and a log line) when missing.
IDirect3DVertexShader9* vertexShader(const char* name);
IDirect3DPixelShader9* pixelShader(const char* name);

// Simple helpers.
IDirect3DTexture9* createTexture(int w, int h, const uint32_t* argb);  // 0xAARRGGBB texels, one mip level
IDirect3DVertexBuffer9* createVertexBuffer(const void* data, unsigned bytes);
IDirect3DIndexBuffer9* createIndexBuffer(const uint16_t* indices, unsigned count);
// Upload a row-major 4x4 matrix (or count float4 registers) to vertex/pixel constant registers.
void setVertexConstants(unsigned reg, const float* data, unsigned float4Count);
void setPixelConstants(unsigned reg, const float* data, unsigned float4Count);

// Time.
double time();          // seconds since start
float frameDelta();     // seconds, clamped to 0.1
uint64_t frameIndex();

// Files: paths relative to the game's data/ folder (PC: next to the .exe; Xbox 360: game:\data; browser: /game/data).
std::string dataPath(const char* relative);
bool readFile(const char* relative, std::vector<uint8_t>& out);

// Logging to e360_log.txt (beside the executable) and the debugger / Xbox default.log / browser console.
void log(const char* format, ...);
[[noreturn]] void fatal(const char* format, ...);

// Audio: 16-bit PCM, mono or stereo. WAV files must be PCM 16-bit.
struct Sound;
Sound* loadWav(const char* relative);
Sound* makeSound(const int16_t* samples, size_t frames, int channels, int sampleRate);
void play(Sound* sound, float volume = 1.0f, float pitch = 1.0f);
void setMasterVolume(float volume);

void quit();  // leave the loop after this frame (Xbox 360: returns to the dashboard)

// A game: implement these and register it with E360_GAME(MyGame).
struct Game {
    virtual ~Game() {}
    virtual void configure(Config&) {}
    virtual bool init() = 0;              // device and input exist; load resources
    virtual void update(float dt) = 0;    // fixed order: input polled, then update, then render
    virtual void render() = 0;            // between BeginScene/EndScene; the engine clears nothing and presents after
    virtual void shutdown() {}
};
Game* createGame();
// The engine's main loop (called by each platform's entry point). Command-line flags every game accepts:
//   --smokeframes N                quit cleanly after N frames (automated tests)
//   --screenshot <frame> <f.bmp>   save that frame as a BMP (PC, pc-d3d11; on Xbox 360 use tools/xenia_smoke.ps1 -Capture)
int run(int argc, char** argv);

}  // namespace e360

#define E360_GAME(Type) \
    e360::Game* e360::createGame() { return new Type(); }
