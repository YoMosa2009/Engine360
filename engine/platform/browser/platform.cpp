#include <windows.h>
#include <xinput.h>
#include <xaudio2.h>
#include <d3dcompiler.h>
#include <emscripten/emscripten.h>
#include <emscripten/html5.h>
#include <sys/stat.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
extern "C" HRESULT BrowserD3DCompile(LPCVOID,SIZE_T,LPCSTR,const void*,void*,LPCSTR,LPCSTR,UINT,UINT,void**,void**);
namespace {
WNDPROC procedure=nullptr;std::mutex eventsLock;std::deque<MSG> events;
int width=1280,height=720,mouseX=640,mouseY=360;
XINPUT_STATE gamepads[4]{};unsigned gamepadMask=0;bool gamepadSampled=false;
void enqueue(UINT type,WPARAM key=0,LPARAM value=0){std::lock_guard<std::mutex> lock(eventsLock);if(events.size()<512)events.push_back({nullptr,type,key,value,0,{0,0}});}
EM_BOOL keyEvent(int type,const EmscriptenKeyboardEvent* event,void*){
    int key=int(event->keyCode);enqueue(type==EMSCRIPTEN_EVENT_KEYUP?WM_KEYUP:WM_KEYDOWN,key);
    if(type==EMSCRIPTEN_EVENT_KEYDOWN&&!event->ctrlKey&&!event->metaKey){size_t size=strlen(event->key);if(size==1)enqueue(WM_CHAR,uint8_t(event->key[0]));}
    return EM_TRUE;
}
EM_BOOL mouseEvent(int type,const EmscriptenMouseEvent* event,void*){
    if(type==EMSCRIPTEN_EVENT_MOUSEMOVE){mouseX+=event->movementX;mouseY+=event->movementY;}
    else if(event->button==0)enqueue(type==EMSCRIPTEN_EVENT_MOUSEDOWN?WM_LBUTTONDOWN:WM_LBUTTONUP);
    else if(event->button==2)enqueue(type==EMSCRIPTEN_EVENT_MOUSEDOWN?WM_RBUTTONDOWN:WM_RBUTTONUP);
    return EM_TRUE;
}
EM_BOOL wheelEvent(int,const EmscriptenWheelEvent* event,void*){enqueue(WM_MOUSEWHEEL,WPARAM(uint16_t(int16_t(event->deltaY<0?120:-120)))<<16);return EM_TRUE;}
EM_BOOL focusEvent(int,const EmscriptenFocusEvent*,void*){enqueue(WM_KILLFOCUS);return EM_FALSE;}
}
EM_JS(int,browserFillRandom,(void* pointer,unsigned size),{try{if(size>65536)return 0;const bytes=new Uint8Array(size);crypto.getRandomValues(bytes);HEAPU8.set(bytes,pointer);return 1;}catch{return 0;}});
namespace fnnet { bool browserSecureRandom(void* pointer,size_t size){return size<=65536&&browserFillRandom(pointer,unsigned(size));} }
extern "C" {
void browserGamepadFrame(){gamepadSampled=false;}
BOOL QueryPerformanceCounter(LARGE_INTEGER* c){c->QuadPart=LONGLONG(emscripten_get_now()*1000000.0);return TRUE;}
BOOL QueryPerformanceFrequency(LARGE_INTEGER* f){f->QuadPart=1000000000ll;return TRUE;}
DWORD GetTickCount(){return DWORD(emscripten_get_now());}
void Sleep(DWORD milliseconds){emscripten_sleep(milliseconds);}
DWORD GetModuleFileNameA(HMODULE,LPSTR name,DWORD size){const char* image="/game/game.wasm";if(!size)return 0;size_t n=std::min(size_t(size-1),strlen(image));memcpy(name,image,n);name[n]=0;return DWORD(n);}
DWORD GetFileAttributesA(LPCSTR path){struct stat value{};return stat(path,&value)?INVALID_FILE_ATTRIBUTES:S_ISDIR(value.st_mode)?0x10:0x80;}
HANDLE GetCurrentProcess(){return 1;}
BOOL TerminateProcess(HANDLE,UINT code){emscripten_force_exit(code);return TRUE;}
void ExitProcess(UINT code){emscripten_force_exit(code);}
void OutputDebugStringA(LPCSTR text){fputs(text,stderr);}
int MessageBoxA(HWND,LPCSTR text,LPCSTR caption,UINT){fprintf(stderr,"%s: %s\n",caption?caption:"",text?text:"");return 1;}
HMODULE LoadLibraryA(LPCSTR){return reinterpret_cast<HMODULE>(1);}
FARPROC GetProcAddress(HMODULE,LPCSTR name){return !strcmp(name,"D3DCompile")?reinterpret_cast<FARPROC>(&BrowserD3DCompile):nullptr;}
HMODULE GetModuleHandleA(LPCSTR){return reinterpret_cast<HMODULE>(1);}
HCURSOR LoadCursorA(HINSTANCE,LPCSTR){return nullptr;}
WORD RegisterClassA(const WNDCLASSA* cls){procedure=cls->lpfnWndProc;return 1;}
BOOL AdjustWindowRect(RECT*,DWORD,BOOL){return TRUE;}
HWND CreateWindowA(LPCSTR,LPCSTR,DWORD,int,int,int w,int h,HWND,HMENU,HINSTANCE,LPVOID){
    width=w;height=h;mouseX=w/2;mouseY=h/2;
    emscripten_set_keydown_callback(EMSCRIPTEN_EVENT_TARGET_WINDOW,nullptr,EM_TRUE,keyEvent);
    emscripten_set_keyup_callback(EMSCRIPTEN_EVENT_TARGET_WINDOW,nullptr,EM_TRUE,keyEvent);
    // The canvas is transferred to this worker as an OffscreenCanvas, so "#canvas" listeners never fire here;
    // mouse buttons and wheel are taken from the window (pointer lock keeps them on the game).
    emscripten_set_mousedown_callback(EMSCRIPTEN_EVENT_TARGET_WINDOW,nullptr,EM_TRUE,mouseEvent);
    emscripten_set_mouseup_callback(EMSCRIPTEN_EVENT_TARGET_WINDOW,nullptr,EM_TRUE,mouseEvent);
    emscripten_set_mousemove_callback(EMSCRIPTEN_EVENT_TARGET_WINDOW,nullptr,EM_TRUE,mouseEvent);
    emscripten_set_wheel_callback(EMSCRIPTEN_EVENT_TARGET_WINDOW,nullptr,EM_TRUE,wheelEvent);
    emscripten_set_blur_callback(EMSCRIPTEN_EVENT_TARGET_WINDOW,nullptr,EM_TRUE,focusEvent);
    return reinterpret_cast<HWND>(1);
}
BOOL PeekMessageA(MSG* message,HWND,UINT,UINT,UINT){std::lock_guard<std::mutex> lock(eventsLock);if(events.empty())return FALSE;*message=events.front();events.pop_front();return TRUE;}
BOOL TranslateMessage(const MSG*){return TRUE;}
LRESULT DispatchMessageA(const MSG* message){return procedure?procedure(reinterpret_cast<HWND>(1),message->message,message->wParam,message->lParam):0;}
LRESULT DefWindowProcA(HWND,UINT,WPARAM,LPARAM){return 0;}
void PostQuitMessage(int){enqueue(WM_QUIT);}
BOOL SetWindowTextA(HWND,LPCSTR){return TRUE;}
int ShowCursor(BOOL show){return show?0:-1;}
BOOL SetCursorPos(int x,int y){mouseX=x;mouseY=y;return TRUE;}
BOOL GetCursorPos(POINT* p){p->x=mouseX;p->y=mouseY;return TRUE;}
BOOL ClientToScreen(HWND,POINT*){return TRUE;}BOOL ScreenToClient(HWND,POINT*){return TRUE;}
BOOL GetClientRect(HWND,RECT* rectangle){*rectangle={0,0,width,height};return TRUE;}
HWND GetForegroundWindow(){return reinterpret_cast<HWND>(1);}BOOL SetForegroundWindow(HWND){return TRUE;}BOOL ShowWindow(HWND,int){return TRUE;}
DWORD XInputGetState(DWORD user,XINPUT_STATE* output){
    memset(output,0,sizeof *output);if(user>=4)return ERROR_DEVICE_NOT_CONNECTED;
    if(!gamepadSampled){
        memset(gamepads,0,sizeof gamepads);
        gamepadMask=MAIN_THREAD_EM_ASM_INT({
            return (function(){
            const pads=navigator.getGamepads?.()||[],mapping=[4096,8192,16384,32768,256,512,0,0,32,16,64,128,1,2,4,8];let connected=0;
            for(let i=0;i<4;i++){
                const pad=pads[i];if(!pad?.connected||pad.mapping!=='standard')continue;connected|=1<<i;
                const pointer=$0+i*16;HEAPU32[pointer>>2]=pad.timestamp>>>0;let buttons=0;
                for(let b=0;b<16;b++)if(pad.buttons[b]?.pressed)buttons|=mapping[b];
                HEAPU16[(pointer+4)>>1]=buttons;HEAPU8[pointer+6]=Math.round((pad.buttons[6]?.value||0)*255);HEAPU8[pointer+7]=Math.round((pad.buttons[7]?.value||0)*255);
                for(let axis=0;axis<4;axis++)HEAP16[(pointer+8+axis*2)>>1]=Math.round(Math.max(-1,Math.min(1,pad.axes[axis]||0))*(axis%2?-32767:32767));
            }
            return connected;
            })();
        },gamepads);
        gamepadSampled=true;
    }
    if(!(gamepadMask&(1u<<user)))return ERROR_DEVICE_NOT_CONNECTED;
    *output=gamepads[user];return ERROR_SUCCESS;
}
DWORD XInputSetState(DWORD,XINPUT_VIBRATION*){return ERROR_DEVICE_NOT_CONNECTED;}
}
// XAudio2Create: engine/browser/audio.cpp (Web Audio on the page thread).
