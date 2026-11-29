// Engine360 core: window/device, frame loop, input, shaders by name, files, logging, helpers. Platform-neutral: it is
// written against Win32 + Direct3D 9 + XInput, which are real on PC and provided by engine/platform/<name> elsewhere.
#include "e360/e360.h"
#include <d3dcompiler.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <map>
#include <memory>
#include "e360_shaders.gen.h"  // generated per game by tools/build_shaders.py
#include "internal.h"

#if defined(E360_XBOX360)
extern "C" void xenonEngineLogWrite(FILE* file, const char* bytes, size_t size);  // platform/xbox360/async_log.cpp
extern "C" void xenonLogStop();
#endif

#if defined(E360_UWP)
// engine/platform/xbox_series/main_uwp.cpp: the CoreWindow side of a UWP app (Xbox Series X|S Developer Mode).
namespace e360 {
bool uwpPumpEvents();              // process CoreWindow events; false once the app is closing
void uwpWindowSize(int& w, int& h);
std::string uwpInstallDir();       // the package's install folder (read-only: data/ lives here)
std::string uwpLocalDir();         // the app's LocalState folder (writable: logs, saves)
void uwpKeyEvent(int vk, bool down);
}
#endif

namespace e360 {
void audioInit();      // audio.cpp
void audioShutdown();

namespace {
Config g_config;
std::unique_ptr<Game> g_game;
HWND g_wnd = nullptr;
IDirect3D9* g_d3d = nullptr;
IDirect3DDevice9* g_dev = nullptr;
D3DPRESENT_PARAMETERS g_pp{};
FILE* g_log = nullptr;
bool g_quit = false;
bool g_keys[256]{}, g_prevKeys[256]{};
Pad g_pads[4];
double g_start = 0, g_now = 0;
float g_dt = 0;
uint64_t g_frame = 0;
std::string g_dataRoot;

typedef HRESULT(WINAPI* CompileFn)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR, LPCSTR, UINT,
                                   UINT, ID3DBlob**, ID3DBlob**);
CompileFn g_compile = nullptr;
std::map<std::string, IDirect3DVertexShader9*> g_vs;
std::map<std::string, IDirect3DPixelShader9*> g_ps;

double clockSeconds() {
    static LARGE_INTEGER f{};
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return double(c.QuadPart) / double(f.QuadPart);
}

void writeLog(const char* prefix, const char* format, va_list args) {
    char line[2048];
    int n = snprintf(line, sizeof line, "%s", prefix);
    vsnprintf(line + n, sizeof line - n, format, args);
    size_t len = strlen(line);
    if (len && line[len - 1] != '\n' && len + 1 < sizeof line) line[len] = '\n', line[len + 1] = 0;
#if defined(E360_XBOX360)
    if (g_log) xenonEngineLogWrite(g_log, line, strlen(line));  // queued: USB writes never stall the frame
#else
    if (g_log) fputs(line, g_log), fflush(g_log);
#endif
    OutputDebugStringA(line);
#if !defined(E360_XBOX360)
    fputs(line, stderr);
#endif
}

#if !defined(E360_UWP)
LRESULT CALLBACK wndProc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
        case WM_KEYDOWN: case WM_SYSKEYDOWN: if (wp < 256) g_keys[wp] = true; return 0;
        case WM_KEYUP: if (wp < 256) g_keys[wp] = false; return 0;
        case WM_KILLFOCUS: memset(g_keys, 0, sizeof g_keys); return 0;
        case WM_DESTROY: g_quit = true; PostQuitMessage(0); return 0;
    }
    return DefWindowProcA(w, m, wp, lp);
}
#endif

float stick(SHORT x, SHORT y, float& outY) {  // radial dead zone, then rescale to 0..1
    float fx = x / 32767.0f, fy = y / 32767.0f, len = sqrtf(fx * fx + fy * fy);
    const float dead = 0.24f;
    if (len < dead) { outY = 0; return 0; }
    float scale = (len > 1 ? 1 : len - dead) / (1 - dead) / len;
    if (len > 1) scale = 1 / len;
    outY = fy * scale;
    return fx * scale;
}

void pollInput() {
    memcpy(g_prevKeys, g_keys, sizeof g_keys);
#if defined(E360_UWP)
    if (!uwpPumpEvents()) g_quit = true;
#else
    MSG msg;
    while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) g_quit = true;
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
#endif
    for (int i = 0; i < 4; i++) {
        Pad& p = g_pads[i];
        uint16_t before = p.down;
        XINPUT_STATE s{};
        p.connected = XInputGetState(DWORD(i), &s) == ERROR_SUCCESS;
        if (p.connected) {
            const XINPUT_GAMEPAD& g = s.Gamepad;
            p.lx = stick(g.sThumbLX, g.sThumbLY, p.ly);
            p.rx = stick(g.sThumbRX, g.sThumbRY, p.ry);
            p.lt = g.bLeftTrigger > 30 ? (g.bLeftTrigger - 30) / 225.0f : 0;
            p.rt = g.bRightTrigger > 30 ? (g.bRightTrigger - 30) / 225.0f : 0;
            p.down = g.wButtons;
        } else {
            p = Pad{};
        }
#if !defined(E360_XBOX360)
        if (i == 0 && !p.connected) {  // keyboard stands in for pad 0
            auto k = [](int vk) { return g_keys[vk & 255]; };
            p.lx = float(k('D') - k('A')), p.ly = float(k('W') - k('S'));
            p.rx = float(k(VK_RIGHT) - k(VK_LEFT)), p.ry = float(k(VK_UP) - k(VK_DOWN));
            uint16_t b = 0;
            if (k(VK_SPACE)) b |= A;
            if (k(VK_SHIFT)) b |= B;
            if (k('E')) b |= X;
            if (k('Q')) b |= Y;
            if (k(VK_RETURN)) b |= Start;
            if (k(VK_ESCAPE)) b |= Back;
            p.down = b;
        }
#endif
        p.pressed = uint16_t(p.down & ~before);
        p.released = uint16_t(~p.down & before);
    }
}

// Compiles a bundled shader: real HLSL on PC; on Xbox 360/browser the platform's D3DCompile finds the precompiled
// GLSL twin by the "@shader:<name>;" tag the bundler puts in every HLSL source.
ID3DBlob* compileShader(const char* name, bool vertex) {
    const ShaderEntry* entry = nullptr;
    for (const ShaderEntry& s : kShaders)
        if (s.vertex == vertex && !strcmp(s.name, name)) entry = &s;
    if (!entry) {
        log("shader '%s' (%s) is not in shaders/ (rebuild after adding it)", name, vertex ? "vertex" : "pixel");
        return nullptr;
    }
    ID3DBlob *code = nullptr, *errors = nullptr;
    HRESULT hr = g_compile(entry->hlsl, strlen(entry->hlsl), name, nullptr, nullptr, "main", vertex ? "vs_3_0" : "ps_3_0",
                           D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors);
    if (FAILED(hr)) log("shader '%s' failed to compile: %s", name, errors ? (const char*)errors->GetBufferPointer() : "?");
    if (errors) errors->Release();
    return SUCCEEDED(hr) ? code : nullptr;
}

// --screenshot <frame> <file.bmp>: save the back buffer as a 24-bit BMP (PC and pc-d3d11; on Xbox 360 use the
// backend's --gpucapture PPM files instead). Lets people and AI agents check what a build actually draws.
bool saveScreenshot(const std::string& path) {
    IDirect3DSurface9 *back = nullptr, *copy = nullptr;
    bool ok = false;
    if (SUCCEEDED(g_dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back)) &&
        SUCCEEDED(g_dev->CreateOffscreenPlainSurface(g_pp.BackBufferWidth, g_pp.BackBufferHeight, D3DFMT_X8R8G8B8,
                                                     D3DPOOL_SYSTEMMEM, &copy, nullptr)) &&
        SUCCEEDED(g_dev->GetRenderTargetData(back, copy))) {
        D3DLOCKED_RECT r;
        if (SUCCEEDED(copy->LockRect(&r, nullptr, D3DLOCK_READONLY))) {
            int w = int(g_pp.BackBufferWidth), h = int(g_pp.BackBufferHeight), row = (w * 3 + 3) & ~3;
            std::vector<uint8_t> file(54 + size_t(row) * h, 0);
            auto put32 = [&](size_t at, uint32_t v) { for (int i = 0; i < 4; i++) file[at + i] = uint8_t(v >> (8 * i)); };
            file[0] = 'B', file[1] = 'M';
            put32(2, uint32_t(file.size())), put32(10, 54), put32(14, 40), put32(18, uint32_t(w)), put32(22, uint32_t(h));
            file[26] = 1, file[28] = 24, put32(34, uint32_t(row * h));
            for (int y = 0; y < h; y++) {
                const uint8_t* src = (const uint8_t*)r.pBits + size_t(y) * r.Pitch;
                uint8_t* dst = &file[54 + size_t(h - 1 - y) * row];
                for (int x = 0; x < w; x++) {
                    uint32_t p;
                    memcpy(&p, src + x * 4, 4);  // 0x00RRGGBB in native order
                    dst[x * 3] = uint8_t(p), dst[x * 3 + 1] = uint8_t(p >> 8), dst[x * 3 + 2] = uint8_t(p >> 16);
                }
            }
            copy->UnlockRect();
            if (FILE* f = fopen(path.c_str(), "wb")) ok = fwrite(file.data(), 1, file.size(), f) == file.size(), fclose(f);
        }
    }
    if (copy) copy->Release();
    if (back) back->Release();
    log(ok ? "screenshot saved: %s" : "screenshot failed: %s", path.c_str());
    return ok;
}

std::string exeDirectory() {
#if defined(E360_XBOX360)
    return "game:";
#elif defined(E360_BROWSER)
    return "/game";
#elif defined(E360_UWP)
    return uwpInstallDir();
#else
    char path[MAX_PATH]{};
    DWORD n = GetModuleFileNameA(nullptr, path, MAX_PATH);
    while (n && path[n - 1] != '\\' && path[n - 1] != '/') n--;
    path[n ? n - 1 : 0] = 0;
    return n ? path : ".";
#endif
}
}  // namespace

Platform platform() {
#if defined(E360_XBOX360)
    return Platform::Xbox360;
#elif defined(E360_BROWSER)
    return Platform::Browser;
#elif defined(E360_XBOX_SERIES)
    return Platform::XboxSeries;
#else
    return Platform::PC;
#endif
}
const char* platformName() {
    switch (platform()) {
        case Platform::Xbox360: return "xbox360";
        case Platform::Browser: return "browser";
        case Platform::XboxSeries: return "xbox-series";
        default: return "pc";
    }
}
const char* backendName() {
#if defined(E360_XBOX360)
    return "xenos (xsdk)";
#elif defined(E360_BROWSER)
    return "webgl2";
#elif defined(E360_D3D11)
    return "d3d11";
#else
    return "d3d9";
#endif
}

const Pad& pad(int index) { return g_pads[index < 0 || index > 3 ? 0 : index]; }
void rumble(int index, float low, float high) {
    auto unit = [](float v) { return v < 0 ? 0.0f : v > 1 ? 1.0f : v; };
    XINPUT_VIBRATION v{WORD(unit(low) * 65535), WORD(unit(high) * 65535)};
    XInputSetState(DWORD(index), &v);
}
bool keyDown(int vk) { return g_keys[vk & 255]; }
bool keyPressed(int vk) { return g_keys[vk & 255] && !g_prevKeys[vk & 255]; }

IDirect3DDevice9* device() { return g_dev; }
int width() { return int(g_pp.BackBufferWidth); }
int height() { return int(g_pp.BackBufferHeight); }

IDirect3DVertexShader9* vertexShader(const char* name) {
    auto it = g_vs.find(name);
    if (it != g_vs.end()) return it->second;
    IDirect3DVertexShader9* shader = nullptr;
    if (ID3DBlob* code = compileShader(name, true)) {
        if (FAILED(g_dev->CreateVertexShader((const DWORD*)code->GetBufferPointer(), &shader))) shader = nullptr;
        code->Release();
    }
    return g_vs[name] = shader;
}
IDirect3DPixelShader9* pixelShader(const char* name) {
    auto it = g_ps.find(name);
    if (it != g_ps.end()) return it->second;
    IDirect3DPixelShader9* shader = nullptr;
    if (ID3DBlob* code = compileShader(name, false)) {
        if (FAILED(g_dev->CreatePixelShader((const DWORD*)code->GetBufferPointer(), &shader))) shader = nullptr;
        code->Release();
    }
    return g_ps[name] = shader;
}

IDirect3DTexture9* createTexture(int w, int h, const uint32_t* argb) {
    IDirect3DTexture9* t = nullptr;
    if (FAILED(g_dev->CreateTexture(UINT(w), UINT(h), 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &t, nullptr))) return nullptr;
    D3DLOCKED_RECT r;
    if (SUCCEEDED(t->LockRect(0, &r, nullptr, 0))) {
        for (int y = 0; y < h; y++) memcpy((uint8_t*)r.pBits + size_t(y) * r.Pitch, argb + size_t(y) * w, size_t(w) * 4);
        t->UnlockRect(0);
    }
    return t;
}
IDirect3DVertexBuffer9* createVertexBuffer(const void* data, unsigned bytes) {
    IDirect3DVertexBuffer9* vb = nullptr;
    if (FAILED(g_dev->CreateVertexBuffer(bytes, D3DUSAGE_WRITEONLY, 0, D3DPOOL_MANAGED, &vb, nullptr))) return nullptr;
    void* p;
    if (SUCCEEDED(vb->Lock(0, bytes, &p, 0))) memcpy(p, data, bytes), vb->Unlock();
    return vb;
}
IDirect3DIndexBuffer9* createIndexBuffer(const uint16_t* indices, unsigned count) {
    IDirect3DIndexBuffer9* ib = nullptr;
    unsigned bytes = count * 2;
    if (FAILED(g_dev->CreateIndexBuffer(bytes, D3DUSAGE_WRITEONLY, D3DFMT_INDEX16, D3DPOOL_MANAGED, &ib, nullptr))) return nullptr;
    void* p;
    if (SUCCEEDED(ib->Lock(0, bytes, &p, 0))) memcpy(p, indices, bytes), ib->Unlock();
    return ib;
}
void setVertexConstants(unsigned reg, const float* data, unsigned n) { g_dev->SetVertexShaderConstantF(reg, data, n); }
void setPixelConstants(unsigned reg, const float* data, unsigned n) { g_dev->SetPixelShaderConstantF(reg, data, n); }

double time() { return g_now - g_start; }
float frameDelta() { return g_dt; }
uint64_t frameIndex() { return g_frame; }

std::string dataPath(const char* relative) {
    std::string p = g_dataRoot + "/" + (relative ? relative : "");
#if defined(E360_XBOX360)
    for (char& c : p) if (c == '/') c = '\\';
#endif
    return p;
}
bool readFile(const char* relative, std::vector<uint8_t>& out) {
    FILE* f = fopen(dataPath(relative).c_str(), "rb");
    if (!f) return false;
    out.clear();
    uint8_t buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) out.insert(out.end(), buf, buf + n);
    fclose(f);
    return true;
}

void log(const char* format, ...) {
    va_list a;
    va_start(a, format);
    writeLog("", format, a);
    va_end(a);
}
void fatal(const char* format, ...) {
    va_list a;
    va_start(a, format);
    writeLog("FATAL: ", format, a);
    va_end(a);
#if defined(E360_PC)
    if (!g_config.smokeFrames)  // no dialog in automated runs
        MessageBoxA(nullptr, "Engine360 stopped; see e360_log.txt", "Engine360", MB_OK | MB_ICONERROR);
#endif
    ExitProcess(1);
    abort();
}

void quit() { g_quit = true; }

int run(int argc, char** argv) {
    std::string root = exeDirectory();
    g_dataRoot = root + "/data";
#if defined(E360_XBOX360)
    g_dataRoot = "game:\\data";
    g_log = fopen("game:\\e360_log.txt", "w");
#elif defined(E360_UWP)
    g_log = fopen((uwpLocalDir() + "/e360_log.txt").c_str(), "w");  // the install folder is read-only
#else
    g_log = fopen((root + "/e360_log.txt").c_str(), "w");
#endif
    g_game.reset(createGame());
    g_game->configure(g_config);
    uint64_t shotFrame = 0;
    std::string shotPath;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--smokeframes") && i + 1 < argc) g_config.smokeFrames = unsigned(atoi(argv[++i]));
        else if (!strcmp(argv[i], "--screenshot") && i + 2 < argc) shotFrame = uint64_t(atoll(argv[i + 1])), shotPath = argv[i + 2], i += 2;
    }
    if (platform() == Platform::Xbox360) g_config.width = 1280, g_config.height = 720;
#if defined(E360_UWP)
    uwpWindowSize(g_config.width, g_config.height);  // the swap chain covers the whole CoreWindow
#endif
    log("Engine360 %s on %s (%s): %s %dx%d", E360_VERSION, platformName(), backendName(), g_config.title.c_str(), g_config.width, g_config.height);

#if !defined(E360_UWP)
    WNDCLASSA wc{};
    wc.style = CS_OWNDC;
    wc.lpfnWndProc = wndProc;
    wc.hInstance = GetModuleHandleA(nullptr);
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszClassName = "Engine360";
    RegisterClassA(&wc);
    RECT rc{0, 0, g_config.width, g_config.height};
    AdjustWindowRect(&rc, WS_OVERLAPPEDWINDOW, FALSE);
    g_wnd = CreateWindowA("Engine360", g_config.title.c_str(), WS_OVERLAPPEDWINDOW | WS_VISIBLE, CW_USEDEFAULT, CW_USEDEFAULT,
                          rc.right - rc.left, rc.bottom - rc.top, nullptr, nullptr, wc.hInstance, nullptr);
#endif

    g_d3d = Direct3DCreate9(D3D_SDK_VERSION);
    if (!g_d3d) fatal("Direct3D 9 is not available");
    g_pp.Windowed = TRUE;
    g_pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    g_pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    g_pp.BackBufferWidth = UINT(g_config.width);
    g_pp.BackBufferHeight = UINT(g_config.height);
    g_pp.EnableAutoDepthStencil = TRUE;
    g_pp.AutoDepthStencilFormat = D3DFMT_D24S8;
    g_pp.PresentationInterval = g_config.vsync ? D3DPRESENT_INTERVAL_ONE : D3DPRESENT_INTERVAL_IMMEDIATE;
    g_pp.hDeviceWindow = g_wnd;
    HRESULT hr = g_d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, g_wnd, D3DCREATE_HARDWARE_VERTEXPROCESSING, &g_pp, &g_dev);
    if (FAILED(hr)) fatal("CreateDevice failed (0x%08lx)", (unsigned long)hr);
    D3DADAPTER_IDENTIFIER9 id{};
    g_d3d->GetAdapterIdentifier(D3DADAPTER_DEFAULT, 0, &id);
    log("GPU: %s", id.Description);

#if defined(E360_D3D11)
    g_compile = (CompileFn)&E360D3D11Compile;  // shaders precompiled at build time (platform/d3d11/d3d11_compile.cpp)
#else
    HMODULE compiler = LoadLibraryA("d3dcompiler_47.dll");  // PC: Windows' compiler; Xbox 360/browser: the backend's lookup
    g_compile = compiler ? (CompileFn)GetProcAddress(compiler, "D3DCompile") : nullptr;
#endif
    if (!g_compile) fatal("no shader compiler (PC: d3dcompiler_47.dll)");

    audioInit();
    g_start = g_now = clockSeconds();
    if (!g_game->init()) fatal("game init failed");
    log("game initialised");
    while (!g_quit) {
        double t = clockSeconds();
        g_dt = float(t - g_now);
        if (g_dt > 0.1f) g_dt = 0.1f;
        g_now = t;
        pollInput();
        if (g_quit) break;
        g_game->update(g_dt);
        g_dev->BeginScene();
        g_game->render();
        detail::drawFrameEnd();
        g_dev->EndScene();
        if (shotFrame && g_frame + 1 == shotFrame) saveScreenshot(shotPath);
        HRESULT pr = g_dev->Present(nullptr, nullptr, nullptr, nullptr);
        if (pr == D3DERR_DEVICELOST) fatal("the Direct3D device was lost");
        g_frame++;
        if (g_frame == 1 || g_frame % 600 == 0) log("frame %llu, %.1f s", (unsigned long long)g_frame, time());
        if (g_config.smokeFrames && g_frame >= g_config.smokeFrames) {
            log("smoke test: %u frames rendered", g_config.smokeFrames);
            break;
        }
    }
    g_game->shutdown();
    g_game.reset();
    detail::drawShutdown();
    audioShutdown();
    log("Engine360: clean exit after %llu frames", (unsigned long long)g_frame);
#if defined(E360_XBOX360)
    xenonLogStop();  // drain queued lines before the file closes (later lines are written directly)
#endif
    if (g_log) fclose(g_log), g_log = nullptr;
    return 0;
}

}  // namespace e360

#if !defined(E360_XBOX360) && !defined(E360_UWP)
// PC and browser entry point. The Xbox 360 entry is engine/platform/xbox360/xbox_main.cpp.
int main(int argc, char** argv) { return e360::run(argc, argv); }
#endif

#if defined(E360_UWP)
void e360::uwpKeyEvent(int vk, bool down) {
    if (vk >= 0 && vk < 256) g_keys[vk] = down;
}
#endif
