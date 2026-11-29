// Engine360 Xbox 360 backend (origin: Fortnite360, see docs/PROVENANCE.md): the slice of <windows.h> the engine uses, on xsdk. Window and mouse calls are inert (the
// console has no desktop); time, files and process calls map to xsdk/newlib. Implemented in xbox360/platform.cpp.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "xsdk/kernel.h"  // HANDLE, NTSTATUS, ERROR_SUCCESS, XAM input

typedef int BOOL;
typedef uint8_t BYTE;
typedef uint16_t WORD;
typedef uint32_t DWORD, UINT, ULONG;
typedef int32_t LONG, INT;
typedef int64_t LONGLONG;
typedef uint64_t ULONGLONG;
typedef int16_t SHORT;
typedef float FLOAT;
typedef int32_t HRESULT;  // 32 bits on every target (the 360 and the 64-bit Linux server), so FAILED() sees the sign
typedef void* HWND;
typedef void* HINSTANCE;
typedef void* HMODULE;
typedef void* HCURSOR;
typedef void* HICON;
typedef void* HBRUSH;
typedef void* HMENU;
typedef void* LPVOID;
typedef const void* LPCVOID;
typedef const char* LPCSTR;
typedef char* LPSTR;
typedef uintptr_t WPARAM;
typedef intptr_t LPARAM, LRESULT;
typedef size_t SIZE_T;
typedef intptr_t (*FARPROC)();
#define WINAPI
#define CALLBACK
#define APIENTRY
#define TRUE 1
#define FALSE 0
#define MAX_PATH 260
#define S_OK ((HRESULT)0)
#define S_FALSE ((HRESULT)1)
#define E_FAIL ((HRESULT)0x80004005L)
#define E_OUTOFMEMORY ((HRESULT)0x8007000EL)
#define E_INVALIDARG ((HRESULT)0x80070057L)
#define E_NOTIMPL ((HRESULT)0x80004001L)
#define SUCCEEDED(hr) (((HRESULT)(hr)) >= 0)
#define FAILED(hr) (((HRESULT)(hr)) < 0)
#define INVALID_FILE_ATTRIBUTES ((DWORD)-1)
#define MAKEFOURCC(a, b, c, d) ((DWORD)(BYTE)(a) | ((DWORD)(BYTE)(b) << 8) | ((DWORD)(BYTE)(c) << 16) | ((DWORD)(BYTE)(d) << 24))
#define GET_WHEEL_DELTA_WPARAM(w) ((short)(((w) >> 16) & 0xFFFF))
#define LOWORD(l) ((WORD)((l) & 0xFFFF))
#define HIWORD(l) ((WORD)(((l) >> 16) & 0xFFFF))
#define MAKEINTRESOURCEA(i) ((LPCSTR)(uintptr_t)(i))
#define IDC_ARROW MAKEINTRESOURCEA(32512)
#define CW_USEDEFAULT ((int)0x80000000)
#define WS_OVERLAPPEDWINDOW 0x00CF0000L
#define WS_VISIBLE 0x10000000L
#define PM_REMOVE 1
#define MB_OK 0
#define MB_ICONERROR 0x10
#define CS_OWNDC 0x20
#define WM_DESTROY 0x0002
#define WM_QUIT 0x0012
#define WM_KILLFOCUS 0x0008
#define WM_KEYDOWN 0x0100
#define WM_KEYUP 0x0101
#define WM_CHAR 0x0102
#define WM_SYSKEYDOWN 0x0104
#define WM_LBUTTONDOWN 0x0201
#define WM_LBUTTONUP 0x0202
#define WM_RBUTTONDOWN 0x0204
#define WM_RBUTTONUP 0x0205
#define WM_MOUSEWHEEL 0x020A
#define VK_LBUTTON 0x01
#define VK_RBUTTON 0x02
#define VK_BACK 0x08
#define VK_TAB 0x09
#define VK_RETURN 0x0D
#define VK_SHIFT 0x10
#define VK_CONTROL 0x11
#define VK_MENU 0x12
#define VK_ESCAPE 0x1B
#define VK_SPACE 0x20
#define VK_PRIOR 0x21
#define VK_NEXT 0x22
#define VK_LEFT 0x25
#define VK_UP 0x26
#define VK_RIGHT 0x27
#define VK_DOWN 0x28
#define VK_F1 0x70
#define VK_F9 0x78
#define VK_F10 0x79

typedef struct { LONG x, y; } POINT;
typedef struct { LONG left, top, right, bottom; } RECT;
typedef union { struct { DWORD LowPart; LONG HighPart; } u; LONGLONG QuadPart; } LARGE_INTEGER;
typedef struct { HWND hwnd; UINT message; WPARAM wParam; LPARAM lParam; DWORD time; POINT pt; } MSG;
typedef LRESULT (*WNDPROC)(HWND, UINT, WPARAM, LPARAM);
typedef struct {
    UINT style; WNDPROC lpfnWndProc; int cbClsExtra, cbWndExtra; HINSTANCE hInstance; HICON hIcon; HCURSOR hCursor;
    HBRUSH hbrBackground; LPCSTR lpszMenuName; LPCSTR lpszClassName;
} WNDCLASSA;
typedef struct _GUID { DWORD Data1; WORD Data2, Data3; BYTE Data4[8]; } GUID;
#define REFIID const GUID&

#define LoadCursor LoadCursorA
#define MessageBox MessageBoxA

#ifdef __cplusplus
extern "C" {
#endif
BOOL QueryPerformanceCounter(LARGE_INTEGER* c);
BOOL QueryPerformanceFrequency(LARGE_INTEGER* f);
DWORD GetTickCount(void);
void Sleep(DWORD ms);
DWORD GetModuleFileNameA(HMODULE m, LPSTR name, DWORD size);
DWORD GetFileAttributesA(LPCSTR path);
HMODULE LoadLibraryA(LPCSTR name);
FARPROC GetProcAddress(HMODULE m, LPCSTR name);
HANDLE GetCurrentProcess(void);
BOOL TerminateProcess(HANDLE p, UINT code);
#ifdef FN_BROWSER
[[noreturn]] void ExitProcess(UINT code);
#else
void ExitProcess(UINT code);
#endif
void OutputDebugStringA(LPCSTR s);
int MessageBoxA(HWND w, LPCSTR text, LPCSTR caption, UINT type);
// windows: inert on the console
HMODULE GetModuleHandleA(LPCSTR name);
HCURSOR LoadCursorA(HINSTANCE i, LPCSTR name);
WORD RegisterClassA(const WNDCLASSA* wc);
BOOL AdjustWindowRect(RECT* r, DWORD style, BOOL menu);
HWND CreateWindowA(LPCSTR cls, LPCSTR title, DWORD style, int x, int y, int w, int h, HWND parent, HMENU menu, HINSTANCE i, LPVOID p);
BOOL PeekMessageA(MSG* m, HWND w, UINT a, UINT b, UINT remove);
BOOL TranslateMessage(const MSG* m);
LRESULT DispatchMessageA(const MSG* m);
LRESULT DefWindowProcA(HWND w, UINT m, WPARAM wp, LPARAM lp);
void PostQuitMessage(int code);
BOOL SetWindowTextA(HWND w, LPCSTR s);
int ShowCursor(BOOL show);
BOOL SetCursorPos(int x, int y);
BOOL GetCursorPos(POINT* p);
BOOL ClientToScreen(HWND w, POINT* p);
BOOL ScreenToClient(HWND w, POINT* p);
BOOL GetClientRect(HWND w, RECT* r);
HWND GetForegroundWindow(void);
BOOL SetForegroundWindow(HWND w);
BOOL ShowWindow(HWND w, int cmd);
#ifdef __cplusplus
}
#endif
