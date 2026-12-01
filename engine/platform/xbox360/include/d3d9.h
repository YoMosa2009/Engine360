// Engine360 Xbox 360 backend (origin: Fortnite360, see docs/PROVENANCE.md): the slice of Direct3D 9 the engine uses, implemented on xsdk's Xenos GPU layer
// (xbox360/d3d9.cpp). Values match the real D3D9 headers so the engine's code is unchanged. Not COM: plain classes.
#pragma once
#include <windows.h>

typedef DWORD D3DCOLOR;
#define D3DCOLOR_ARGB(a, r, g, b) ((D3DCOLOR)((((a) & 0xff) << 24) | (((r) & 0xff) << 16) | (((g) & 0xff) << 8) | ((b) & 0xff)))
#define D3D_SDK_VERSION 32
#define D3DADAPTER_DEFAULT 0
#define D3DERR_DEVICELOST ((HRESULT)0x88760868L)
#define D3DERR_INVALIDCALL ((HRESULT)0x8876086CL)

enum D3DFORMAT : DWORD {
    D3DFMT_UNKNOWN = 0, D3DFMT_A8R8G8B8 = 21, D3DFMT_X8R8G8B8 = 22, D3DFMT_A2R10G10B10 = 35, D3DFMT_L8 = 50,
    D3DFMT_A8L8 = 51, D3DFMT_D24S8 = 75, D3DFMT_INDEX16 = 101, D3DFMT_INDEX32 = 102, D3DFMT_R32F = 114,
    D3DFMT_DXT1 = MAKEFOURCC('D', 'X', 'T', '1'), D3DFMT_DXT5 = MAKEFOURCC('D', 'X', 'T', '5'),
    D3DFMT_ATI2 = MAKEFOURCC('A', 'T', 'I', '2'),
};
enum D3DPOOL { D3DPOOL_DEFAULT = 0, D3DPOOL_MANAGED = 1, D3DPOOL_SYSTEMMEM = 2 };
enum D3DDEVTYPE { D3DDEVTYPE_HAL = 1 };
enum D3DMULTISAMPLE_TYPE { D3DMULTISAMPLE_NONE = 0 };
enum D3DSWAPEFFECT { D3DSWAPEFFECT_DISCARD = 1 };
enum D3DBACKBUFFER_TYPE { D3DBACKBUFFER_TYPE_MONO = 0 };
#define D3DCREATE_HARDWARE_VERTEXPROCESSING 0x40
#define D3DPRESENT_INTERVAL_IMMEDIATE 0x80000000L
#define D3DPRESENT_INTERVAL_ONE 1
#define D3DUSAGE_RENDERTARGET 0x1
#define D3DUSAGE_DEPTHSTENCIL 0x2
#define D3DUSAGE_WRITEONLY 0x8
#define D3DUSAGE_DYNAMIC 0x200
#define D3DLOCK_READONLY 0x10
#define D3DLOCK_DISCARD 0x2000
#define D3DLOCK_NOOVERWRITE 0x1000
#define D3DCLEAR_TARGET 0x1
#define D3DCLEAR_ZBUFFER 0x2
#define D3DCLEAR_STENCIL 0x4
#define D3DSTREAMSOURCE_INDEXEDDATA (1u << 30)
#define D3DSTREAMSOURCE_INSTANCEDATA (2u << 30)
#define D3DFVF_XYZW 0x4002
#define D3DFVF_TEX1 0x100
#define D3DFVF_DIFFUSE 0x40

enum D3DPRIMITIVETYPE { D3DPT_POINTLIST = 1, D3DPT_LINELIST = 2, D3DPT_LINESTRIP = 3, D3DPT_TRIANGLELIST = 4,
                        D3DPT_TRIANGLESTRIP = 5, D3DPT_TRIANGLEFAN = 6 };
enum D3DRENDERSTATETYPE { D3DRS_ZENABLE = 7, D3DRS_FILLMODE = 8, D3DRS_ZWRITEENABLE = 14, D3DRS_SRCBLEND = 19,
                          D3DRS_DESTBLEND = 20, D3DRS_CULLMODE = 22, D3DRS_ZFUNC = 23, D3DRS_ALPHABLENDENABLE = 27,
                          D3DRS_COLORWRITEENABLE = 168, D3DRS_BLENDOP = 171 };
enum D3DSAMPLERSTATETYPE { D3DSAMP_ADDRESSU = 1, D3DSAMP_ADDRESSV = 2, D3DSAMP_ADDRESSW = 3, D3DSAMP_MAGFILTER = 5,
                           D3DSAMP_MINFILTER = 6, D3DSAMP_MIPFILTER = 7, D3DSAMP_MAXANISOTROPY = 10,
                           D3DSAMP_SRGBTEXTURE = 11 };
enum D3DTEXTUREFILTERTYPE { D3DTEXF_NONE = 0, D3DTEXF_POINT = 1, D3DTEXF_LINEAR = 2, D3DTEXF_ANISOTROPIC = 3 };
enum D3DTEXTUREADDRESS { D3DTADDRESS_WRAP = 1, D3DTADDRESS_MIRROR = 2, D3DTADDRESS_CLAMP = 3 };
enum D3DCULL { D3DCULL_NONE = 1, D3DCULL_CW = 2, D3DCULL_CCW = 3 };
enum D3DFILLMODE { D3DFILL_POINT = 1, D3DFILL_WIREFRAME = 2, D3DFILL_SOLID = 3 };
enum D3DBLEND { D3DBLEND_ZERO = 1, D3DBLEND_ONE = 2, D3DBLEND_SRCCOLOR = 3, D3DBLEND_INVSRCCOLOR = 4,
                D3DBLEND_SRCALPHA = 5, D3DBLEND_INVSRCALPHA = 6, D3DBLEND_DESTALPHA = 7, D3DBLEND_INVDESTALPHA = 8,
                D3DBLEND_DESTCOLOR = 9, D3DBLEND_INVDESTCOLOR = 10 };
enum D3DDECLTYPE { D3DDECLTYPE_FLOAT1 = 0, D3DDECLTYPE_FLOAT2 = 1, D3DDECLTYPE_FLOAT3 = 2, D3DDECLTYPE_FLOAT4 = 3,
                   D3DDECLTYPE_D3DCOLOR = 4, D3DDECLTYPE_UBYTE4 = 5, D3DDECLTYPE_SHORT2 = 6, D3DDECLTYPE_SHORT4 = 7,
                   D3DDECLTYPE_UBYTE4N = 8, D3DDECLTYPE_SHORT2N = 9, D3DDECLTYPE_SHORT4N = 10, D3DDECLTYPE_UNUSED = 17 };
enum D3DDECLUSAGE { D3DDECLUSAGE_POSITION = 0, D3DDECLUSAGE_NORMAL = 3, D3DDECLUSAGE_TEXCOORD = 5,
                    D3DDECLUSAGE_COLOR = 10 };
struct D3DVERTEXELEMENT9 { WORD Stream, Offset; BYTE Type, Method, Usage, UsageIndex; };
#define D3DDECL_END() {0xFF, 0, D3DDECLTYPE_UNUSED, 0, 0, 0}

struct D3DLOCKED_RECT { INT Pitch; void* pBits; };
struct D3DSURFACE_DESC { D3DFORMAT Format; DWORD Type, Usage; D3DPOOL Pool; D3DMULTISAMPLE_TYPE MultiSampleType;
                         DWORD MultiSampleQuality; UINT Width, Height; };
struct D3DVIEWPORT9 { DWORD X, Y, Width, Height; float MinZ, MaxZ; };
struct D3DPRESENT_PARAMETERS {
    UINT BackBufferWidth, BackBufferHeight; D3DFORMAT BackBufferFormat; UINT BackBufferCount;
    D3DMULTISAMPLE_TYPE MultiSampleType; DWORD MultiSampleQuality; D3DSWAPEFFECT SwapEffect; HWND hDeviceWindow;
    BOOL Windowed, EnableAutoDepthStencil; D3DFORMAT AutoDepthStencilFormat; DWORD Flags;
    UINT FullScreen_RefreshRateInHz, PresentationInterval;
};
struct D3DADAPTER_IDENTIFIER9 { char Driver[512]; char Description[512]; char DeviceName[32]; };

struct IUnknownLite {
    ULONG refs = 1;
    ULONG AddRef() { return ++refs; }
    ULONG Release();
    virtual ~IUnknownLite() {}
};
struct XenonBuffer;  // GPU memory backing (d3d9.cpp)
struct IDirect3DVertexBuffer9 : IUnknownLite {
    XenonBuffer* mem = nullptr;
    UINT length = 0;
    HRESULT Lock(UINT offset, UINT size, void** data, DWORD flags);
    HRESULT Unlock();
    ~IDirect3DVertexBuffer9();
};
struct IDirect3DIndexBuffer9 : IUnknownLite {
    XenonBuffer* mem = nullptr;
    UINT length = 0;
    bool is32 = false;
    HRESULT Lock(UINT offset, UINT size, void** data, DWORD flags);
    HRESULT Unlock();
    ~IDirect3DIndexBuffer9();
};
struct XenonTexture;  // xsdk texture + CPU staging (d3d9.cpp)
struct IDirect3DTexture9;
struct IDirect3DSurface9 : IUnknownLite {
    IDirect3DTexture9* owner = nullptr;  // a texture's level, a render target or the back buffer
    UINT level = 0, width = 0, height = 0;
    D3DFORMAT format = D3DFMT_UNKNOWN;
    bool depth = false, backbuffer = false;
    void* cpu = nullptr;  // offscreen plain surfaces (screenshots): CPU memory
    HRESULT GetDesc(D3DSURFACE_DESC* d);
    HRESULT LockRect(D3DLOCKED_RECT* r, const RECT* rect, DWORD flags);
    HRESULT UnlockRect();
    ~IDirect3DSurface9();
};
struct IDirect3DTexture9 : IUnknownLite {
    XenonTexture* tex = nullptr;
    UINT width = 0, height = 0, levels = 1;
    D3DFORMAT format = D3DFMT_UNKNOWN;
    DWORD usage = 0;
    HRESULT LockRect(UINT level, D3DLOCKED_RECT* r, const RECT* rect, DWORD flags);
    HRESULT UnlockRect(UINT level);
    HRESULT GetSurfaceLevel(UINT level, IDirect3DSurface9** s);
    HRESULT GetLevelDesc(UINT level, D3DSURFACE_DESC* d);
    ~IDirect3DTexture9();
};
struct IDirect3DVertexDeclaration9 : IUnknownLite { D3DVERTEXELEMENT9 el[16]; UINT count = 0; uint32_t identity=0; };
struct XenonShader;  // precompiled xost shader (shaders.cpp)
struct IDirect3DVertexShader9 : IUnknownLite { XenonShader* sh = nullptr; };
struct IDirect3DPixelShader9 : IUnknownLite { XenonShader* sh = nullptr; };

struct IDirect3DDevice9 : IUnknownLite {
    HRESULT CreateTexture(UINT w, UINT h, UINT levels, DWORD usage, D3DFORMAT fmt, D3DPOOL pool, IDirect3DTexture9** t, HANDLE* sh);
    HRESULT CreateVertexBuffer(UINT len, DWORD usage, DWORD fvf, D3DPOOL pool, IDirect3DVertexBuffer9** vb, HANDLE* sh);
    HRESULT CreateIndexBuffer(UINT len, DWORD usage, D3DFORMAT fmt, D3DPOOL pool, IDirect3DIndexBuffer9** ib, HANDLE* sh);
    HRESULT CreateVertexDeclaration(const D3DVERTEXELEMENT9* el, IDirect3DVertexDeclaration9** decl);
    HRESULT CreateVertexShader(const DWORD* code, IDirect3DVertexShader9** vs);
    HRESULT CreatePixelShader(const DWORD* code, IDirect3DPixelShader9** ps);
    HRESULT CreateDepthStencilSurface(UINT w, UINT h, D3DFORMAT fmt, D3DMULTISAMPLE_TYPE ms, DWORD q, BOOL discard,
                                      IDirect3DSurface9** s, HANDLE* sh);
    HRESULT CreateOffscreenPlainSurface(UINT w, UINT h, D3DFORMAT fmt, D3DPOOL pool, IDirect3DSurface9** s, HANDLE* sh);
    HRESULT SetRenderTarget(DWORD index, IDirect3DSurface9* s);
    HRESULT GetRenderTarget(DWORD index, IDirect3DSurface9** s);
    HRESULT SetDepthStencilSurface(IDirect3DSurface9* s);
    HRESULT GetDepthStencilSurface(IDirect3DSurface9** s);
    HRESULT GetBackBuffer(UINT chain, UINT index, D3DBACKBUFFER_TYPE type, IDirect3DSurface9** s);
    HRESULT GetRenderTargetData(IDirect3DSurface9* rt, IDirect3DSurface9* dst);
    HRESULT SetViewport(const D3DVIEWPORT9* vp);
    HRESULT Clear(DWORD count, const void* rects, DWORD flags, D3DCOLOR color, float z, DWORD stencil);
    HRESULT BeginScene();
    HRESULT EndScene();
    HRESULT Present(const RECT* src, const RECT* dst, HWND w, const void* dirty);
    HRESULT SetRenderState(D3DRENDERSTATETYPE state, DWORD value);
    HRESULT SetSamplerState(DWORD sampler, D3DSAMPLERSTATETYPE type, DWORD value);
#if defined(FN_BROWSER) || defined(E360_D3D11)
    HRESULT GetSamplerState(DWORD sampler, D3DSAMPLERSTATETYPE type, DWORD* value);
#endif
    HRESULT SetTexture(DWORD stage, IDirect3DTexture9* t);
    HRESULT SetVertexShader(IDirect3DVertexShader9* vs);
    HRESULT SetPixelShader(IDirect3DPixelShader9* ps);
    HRESULT SetVertexShaderConstantF(UINT reg, const float* data, UINT count);
    HRESULT SetPixelShaderConstantF(UINT reg, const float* data, UINT count);
    HRESULT SetVertexDeclaration(IDirect3DVertexDeclaration9* decl);
    HRESULT SetFVF(DWORD fvf);
    HRESULT SetStreamSource(UINT stream, IDirect3DVertexBuffer9* vb, UINT offset, UINT stride);
    HRESULT SetStreamSourceFreq(UINT stream, UINT setting);
    HRESULT SetIndices(IDirect3DIndexBuffer9* ib);
    HRESULT DrawPrimitive(D3DPRIMITIVETYPE type, UINT start, UINT count);
    HRESULT DrawIndexedPrimitive(D3DPRIMITIVETYPE type, INT baseVertex, UINT minIndex, UINT numVertices, UINT startIndex, UINT primCount);
    HRESULT DrawPrimitiveUP(D3DPRIMITIVETYPE type, UINT primCount, const void* data, UINT stride);
};
struct IDirect3D9 : IUnknownLite {
    HRESULT CreateDevice(UINT adapter, D3DDEVTYPE type, HWND w, DWORD flags, D3DPRESENT_PARAMETERS* pp, IDirect3DDevice9** dev);
    HRESULT GetAdapterIdentifier(UINT adapter, DWORD flags, D3DADAPTER_IDENTIFIER9* id);
};
IDirect3D9* Direct3DCreate9(UINT sdk);
