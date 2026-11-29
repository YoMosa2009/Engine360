#include <atomic>
// Engine360 Xbox 360 backend (origin: Fortnite360, see docs/PROVENANCE.md): the Win32 and XInput functions the engine calls, on xsdk (newlib, POSIX time and files,
// XAM controller state). There's no desktop: window, cursor and message calls do nothing.
#include <windows.h>
#include <xinput.h>
#include <sys/stat.h>
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include "xsdk/kernel.h"
#include "xsdk/log.h"
#include "xsdk/thread.h"
#include "xsdk/display.h"
#include "xsdk/gpu.h"
#include "xsdk/present.h"

extern std::atomic<bool> g_xSameCore;
extern "C" void xenonAssignThread(uint32_t target,const char* role){
    uint32_t before=xsdk_thread_hardware_thread();
    uint32_t requested=g_xSameCore.load(std::memory_order_relaxed)?0:target;
    NTSTATUS result=xsdk_thread_move(requested);
    xsdk_log_write("CPU placement: %s %u -> %u (requested %u, status 0x%08X)",role,before,xsdk_thread_hardware_thread(),requested,unsigned(result));
}

static uint64_t nowNs() {
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec;
}

extern "C" {
BOOL QueryPerformanceCounter(LARGE_INTEGER* c) { c->QuadPart = (LONGLONG)nowNs(); return TRUE; }
BOOL QueryPerformanceFrequency(LARGE_INTEGER* f) { f->QuadPart = 1000000000ll; return TRUE; }
DWORD GetTickCount(void) { return (DWORD)(nowNs() / 1000000ull); }
void Sleep(DWORD ms) {
    timespec t{(time_t)(ms / 1000), (long)(ms % 1000) * 1000000L};
    nanosleep(&t, nullptr);
}
DWORD GetModuleFileNameA(HMODULE, LPSTR name, DWORD size) {
    const char* p = "game:\\default.xex";  // Engine360: the title is default.xex; its data folder sits beside it.
    DWORD n = (DWORD)strlen(p);
    if (n >= size) n = size - 1;
    memcpy(name, p, n);
    name[n] = 0;
    return n;
}
DWORD GetFileAttributesA(LPCSTR path) {
    struct stat st;
    return stat(path, &st) == 0 ? 0x80 : INVALID_FILE_ATTRIBUTES;
}
HANDLE GetCurrentProcess(void) { return 1; }
void xenonLogStop(void);
// XAM launch ordinal documented by xsdk SCOPE.md and Xenia's xam_info.cc.
// A NULL path requests the dashboard; an empty string would relaunch default.xex.
[[noreturn]] static void xenonLaunchTitle(const char* path) {
    HANDLE xam = 0;
    void* procedure = nullptr;
    bool found = XexGetModuleHandle("xam.xex", &xam) == 0 &&
                 XexGetProcedureAddress(xam, 0x1A4, &procedure) == 0 && procedure;
    xsdk_log_write("dashboard exit: XamLoaderLaunchTitle %s", found ? "resolved" : "unavailable, terminate fallback");
    xenonLogStop();
    // Match xsdk's _exit ordering; hand display/GPU ownership back to XAM before launching the dashboard.
    xsdk_present_close();
    xsdk_display_close();
    (void)xsdk_gpu_close();
    xsdk_log_close();
    if (found){reinterpret_cast<void (*)(const char*, uint32_t)>(procedure)(path, 0);if(path)reinterpret_cast<void (*)(const char*, uint32_t)>(procedure)(nullptr, 0);}
    XamLoaderTerminateTitle();
    for (;;) xsdk_thread_sleep(1000); // title termination should never return
}
[[noreturn]] void xenonExitToDashboard(void){xenonLaunchTitle(nullptr);}
[[noreturn]] void xenonRestartLauncher(void){xenonLaunchTitle("game:\\default.xex");}
BOOL TerminateProcess(HANDLE, UINT code) {
    xsdk_log_write("exit %u", code);
    xenonLogStop();
    exit((int)code);
}
void ExitProcess(UINT code) {
    xsdk_log_write("exit %u", code);
    xenonLogStop();
    exit((int)code);
}
void OutputDebugStringA(LPCSTR s) { xsdk_log_write("%s", s); }
int MessageBoxA(HWND, LPCSTR text, LPCSTR caption, UINT) {
    xsdk_log_write("%s: %s", caption ? caption : "", text ? text : "");
    return 1;
}

// D3DCompile is resolved through LoadLibrary/GetProcAddress by the engine; the 360 build answers with its lookup of
// precompiled shaders (shaders.cpp).
HRESULT XenonD3DCompile(LPCVOID src, SIZE_T len, LPCSTR name, const void* defines, void* include, LPCSTR entry,
                        LPCSTR profile, UINT f1, UINT f2, void** code, void** errors);
HMODULE LoadLibraryA(LPCSTR) { return (HMODULE)1; }
FARPROC GetProcAddress(HMODULE, LPCSTR name) {
    if (!strcmp(name, "D3DCompile")) return (FARPROC)&XenonD3DCompile;
    return nullptr;
}

// windows: inert
HMODULE GetModuleHandleA(LPCSTR) { return (HMODULE)1; }
HCURSOR LoadCursorA(HINSTANCE, LPCSTR) { return nullptr; }
WORD RegisterClassA(const WNDCLASSA*) { return 1; }
BOOL AdjustWindowRect(RECT*, DWORD, BOOL) { return TRUE; }
HWND CreateWindowA(LPCSTR, LPCSTR, DWORD, int, int, int, int, HWND, HMENU, HINSTANCE, LPVOID) { return (HWND)1; }
BOOL PeekMessageA(MSG*, HWND, UINT, UINT, UINT) { return FALSE; }
BOOL TranslateMessage(const MSG*) { return TRUE; }
LRESULT DispatchMessageA(const MSG*) { return 0; }
LRESULT DefWindowProcA(HWND, UINT, WPARAM, LPARAM) { return 0; }
void PostQuitMessage(int) {}
BOOL SetWindowTextA(HWND, LPCSTR) { return TRUE; }
int ShowCursor(BOOL show) {  // Windows' display counter: the engine loops until it crosses 0
    static int count = 0;
    return show ? ++count : --count;
}
// The PC input loop subtracts the window centre, then recentres each frame.
// With no console mouse, remember that virtual position instead of returning
// the screen origin (which injected -640/-360 pixels every frame).
static POINT g_virtualCursor{640, 360};
BOOL SetCursorPos(int x, int y) { g_virtualCursor = POINT{x, y}; return TRUE; }
BOOL GetCursorPos(POINT* p) {
    if (!p) return FALSE;
    *p = g_virtualCursor;
    return TRUE;
}
BOOL ClientToScreen(HWND, POINT*) { return TRUE; }
BOOL ScreenToClient(HWND, POINT*) { return TRUE; }
BOOL GetClientRect(HWND, RECT* r) { r->left = r->top = 0, r->right = 1280, r->bottom = 720; return TRUE; }
HWND GetForegroundWindow(void) { return (HWND)1; }
BOOL SetForegroundWindow(HWND) { return TRUE; }
BOOL ShowWindow(HWND, int) { return TRUE; }

// Controllers: XAM's input state has XInput's layout.
DWORD XInputGetState(DWORD user, XINPUT_STATE* state) {
    INPUT_STATE s;
    memset(&s, 0, sizeof s);
    uint32_t r = XamInputGetState(user, 0, &s);
    static_assert(sizeof(INPUT_STATE) == sizeof(XINPUT_STATE), "XAM input state layout");
    memcpy(state, &s, sizeof *state);
    return r == 0 ? ERROR_SUCCESS : ERROR_DEVICE_NOT_CONNECTED;
}
// Live23 (Made by Claude): controller rumble through XAM (xsdk SCOPE.md: XamInputSetState, ordinal 0x192).
DWORD XInputSetState(DWORD user, XINPUT_VIBRATION* vibration) {
    INPUT_VIBRATION v;
    v.left_motor_speed = vibration ? vibration->wLeftMotorSpeed : 0;
    v.right_motor_speed = vibration ? vibration->wRightMotorSpeed : 0;
    return XamInputSetState(user, 0, &v) == 0 ? ERROR_SUCCESS : ERROR_DEVICE_NOT_CONNECTED;
}
}
