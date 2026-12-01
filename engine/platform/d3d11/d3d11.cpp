// Engine360 Direct3D 11 backend: the engine's Direct3D 9 subset (engine/platform/xbox360/include/d3d9.h) on D3D11.
// Used by the "d3d11" PC target (to test the backend on any Windows PC) and by the Xbox Series X|S Developer Mode
// (UWP) target, where Direct3D 9 does not exist. Shaders are precompiled SM 4.0 (d3d11_compile.cpp).
// Swap chain: an HWND on PC; with E360_UWP, the CoreWindow handed over by engine/platform/xbox_series/main_uwp.cpp.
#define NOMINMAX
#include <d3d9.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>
#include "d3d11_shader_entry.h"

#ifdef E360_UWP
extern "C" void* g_e360CoreWindow;  // IUnknown* of the app's CoreWindow (set by the UWP entry before e360::run)
#endif

// --------------------------------------------------------------------------- backing objects
struct XenonBuffer {
    ID3D11Buffer* buffer = nullptr;
    std::vector<uint8_t> cpu;     // shadow copy: Lock writes here, Unlock uploads the locked range
    UINT lockOffset = 0, lockSize = 0;
    bool dynamic = false;
};
struct XenonTexture {
    ID3D11Texture2D* texture = nullptr;
    ID3D11ShaderResourceView* srv = nullptr;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    bool expandLuminance = false;  // L8 / A8L8 are expanded to BGRA8 so shaders see (L,L,L,A) as on D3D9
    std::vector<uint8_t> staging;  // LockRect data in the D3D9 layout
    UINT lockLevel = 0;
    std::vector<IDirect3DSurface9*> levels;  // render-target surfaces
};
struct XenonShader {
    const D3D11ShaderEntry* entry = nullptr;
    ID3D11VertexShader* vs = nullptr;
    ID3D11PixelShader* ps = nullptr;
};

namespace {
ID3D11Device* g_device = nullptr;
ID3D11DeviceContext* g_ctx = nullptr;
IDXGISwapChain1* g_swap = nullptr;
UINT g_presentInterval = 1;

void dlog(const char* format, ...) {
    char line[512];
    va_list a;
    va_start(a, format);
    vsnprintf(line, sizeof line, format, a);
    va_end(a);
    OutputDebugStringA(line);
    OutputDebugStringA("\n");
    fprintf(stderr, "d3d11: %s\n", line);
}

// Surfaces that wrap D3D11 views.
struct SurfaceViews {
    ID3D11RenderTargetView* rtv = nullptr;
    ID3D11DepthStencilView* dsv = nullptr;
    ID3D11Texture2D* texture = nullptr;  // the texture this view belongs to (back buffer, RT texture or depth)
};
std::map<const IDirect3DSurface9*, SurfaceViews> g_views;

struct State {
    IDirect3DSurface9* backbuffer = nullptr;
    IDirect3DSurface9* autoDepth = nullptr;
    IDirect3DSurface9* rt = nullptr;
    IDirect3DSurface9* depth = nullptr;
    IDirect3DVertexShader9* vs = nullptr;
    IDirect3DPixelShader9* ps = nullptr;
    IDirect3DVertexDeclaration9* decl = nullptr;
    IDirect3DIndexBuffer9* indices = nullptr;
    struct Stream { IDirect3DVertexBuffer9* vb = nullptr; UINT offset = 0, stride = 0, freq = 1; } streams[4];
    IDirect3DTexture9* tex[16]{};
    DWORD sampler[16][16]{};
    DWORD rs[256]{};
    float vsc[256][4]{}, psc[256][4]{};
    bool vscDirty = true, pscDirty = true, rsDirty = true, samplerDirty = true;
    DWORD fvf = 0;
    D3DVIEWPORT9 viewport{};
    ID3D11Buffer* vcb = nullptr;
    ID3D11Buffer* pcb = nullptr;
    ID3D11Buffer* upVB = nullptr;  // DrawPrimitiveUP ring
    UINT upCapacity = 0, upOffset = 0;
    ID3D11Buffer* fanIB = nullptr;  // triangle fans -> lists
    UINT fanCapacity = 0;
} S;

std::map<uint64_t, ID3D11BlendState*> g_blendStates;
std::map<uint64_t, ID3D11DepthStencilState*> g_depthStates;
std::map<uint64_t, ID3D11RasterizerState*> g_rasterStates;
std::map<uint64_t, ID3D11SamplerState*> g_samplerStates;
std::map<std::pair<const void*, uint64_t>, ID3D11InputLayout*> g_layouts;
uint32_t g_declSerial = 0;

DXGI_FORMAT textureFormat(D3DFORMAT f, bool& expand) {
    expand = false;
    switch (f) {
        case D3DFMT_A8R8G8B8: return DXGI_FORMAT_B8G8R8A8_UNORM;
        case D3DFMT_X8R8G8B8: return DXGI_FORMAT_B8G8R8X8_UNORM;
        case D3DFMT_A2R10G10B10: return DXGI_FORMAT_R10G10B10A2_UNORM;
        case D3DFMT_L8: case D3DFMT_A8L8: expand = true; return DXGI_FORMAT_B8G8R8A8_UNORM;
        case D3DFMT_R32F: return DXGI_FORMAT_R32_FLOAT;
        case D3DFMT_DXT1: return DXGI_FORMAT_BC1_UNORM;
        case D3DFMT_DXT5: return DXGI_FORMAT_BC3_UNORM;
        case D3DFMT_ATI2: return DXGI_FORMAT_BC5_UNORM;
        default: return DXGI_FORMAT_UNKNOWN;
    }
}
bool blockFormat(D3DFORMAT f) { return f == D3DFMT_DXT1 || f == D3DFMT_DXT5 || f == D3DFMT_ATI2; }
UINT bytesPerTexel(D3DFORMAT f) {
    switch (f) {
        case D3DFMT_L8: return 1;
        case D3DFMT_A8L8: return 2;
        case D3DFMT_DXT1: return 8;  // per 4x4 block
        case D3DFMT_DXT5: case D3DFMT_ATI2: return 16;
        default: return 4;
    }
}
// D3D9 layout of one mip level: row pitch and row count.
void levelLayout(D3DFORMAT f, UINT w, UINT h, UINT& pitch, UINT& rows) {
    if (blockFormat(f)) pitch = std::max(1u, (w + 3) / 4) * bytesPerTexel(f), rows = std::max(1u, (h + 3) / 4);
    else pitch = w * bytesPerTexel(f), rows = h;
}

ID3D11Buffer* makeBuffer(UINT bytes, UINT bind, bool dynamic, const void* data = nullptr) {
    D3D11_BUFFER_DESC d{};
    d.ByteWidth = (bytes + 15) & ~15u;
    d.BindFlags = bind;
    d.Usage = dynamic ? D3D11_USAGE_DYNAMIC : D3D11_USAGE_DEFAULT;
    d.CPUAccessFlags = dynamic ? D3D11_CPU_ACCESS_WRITE : 0;
    D3D11_SUBRESOURCE_DATA init{data, 0, 0};
    ID3D11Buffer* b = nullptr;
    if (FAILED(g_device->CreateBuffer(&d, data ? &init : nullptr, &b))) return nullptr;
    return b;
}

void uploadRange(XenonBuffer* m, UINT offset, UINT size) {
    if (!m->buffer || !size) return;
    if (m->dynamic) {  // whole-buffer rewrite keeps DISCARD semantics simple and correct
        D3D11_MAPPED_SUBRESOURCE map;
        if (SUCCEEDED(g_ctx->Map(m->buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &map)))
            memcpy(map.pData, m->cpu.data(), m->cpu.size()), g_ctx->Unmap(m->buffer, 0);
        return;
    }
    // Default buffers: D3D11 needs 16-byte-aligned updates only for constant buffers; vertex/index ranges are fine.
    D3D11_BOX box{offset, 0, 0, offset + size, 1, 1};
    g_ctx->UpdateSubresource(m->buffer, 0, &box, m->cpu.data() + offset, 0, 0);
}

IDirect3DSurface9* makeSurface(UINT w, UINT h, D3DFORMAT f, bool depth, bool backbuffer, ID3D11Texture2D* tex) {
    IDirect3DSurface9* s = new IDirect3DSurface9();
    s->width = w, s->height = h, s->format = f, s->depth = depth, s->backbuffer = backbuffer;
    SurfaceViews v;
    v.texture = tex;
    if (depth) g_device->CreateDepthStencilView(tex, nullptr, &v.dsv);
    else if (tex) g_device->CreateRenderTargetView(tex, nullptr, &v.rtv);
    g_views[s] = v;
    return s;
}

void bindTargets() {
    SurfaceViews& rt = g_views[S.rt];
    ID3D11DepthStencilView* dsv = S.depth ? g_views[S.depth].dsv : nullptr;
    g_ctx->OMSetRenderTargets(1, &rt.rtv, dsv);
}
void applyViewport() {
    D3D11_VIEWPORT v{float(S.viewport.X), float(S.viewport.Y), float(S.viewport.Width), float(S.viewport.Height),
                     S.viewport.MinZ, S.viewport.MaxZ};
    g_ctx->RSSetViewports(1, &v);
}

D3D11_BLEND blend(DWORD b) {
    switch (b) {
        case D3DBLEND_ZERO: return D3D11_BLEND_ZERO;
        case D3DBLEND_ONE: return D3D11_BLEND_ONE;
        case D3DBLEND_SRCCOLOR: return D3D11_BLEND_SRC_COLOR;
        case D3DBLEND_INVSRCCOLOR: return D3D11_BLEND_INV_SRC_COLOR;
        case D3DBLEND_SRCALPHA: return D3D11_BLEND_SRC_ALPHA;
        case D3DBLEND_INVSRCALPHA: return D3D11_BLEND_INV_SRC_ALPHA;
        case D3DBLEND_DESTALPHA: return D3D11_BLEND_DEST_ALPHA;
        case D3DBLEND_INVDESTALPHA: return D3D11_BLEND_INV_DEST_ALPHA;
        case D3DBLEND_DESTCOLOR: return D3D11_BLEND_DEST_COLOR;
        case D3DBLEND_INVDESTCOLOR: return D3D11_BLEND_INV_DEST_COLOR;
        default: return D3D11_BLEND_ONE;
    }
}
D3D11_BLEND alphaBlend(D3D11_BLEND b) {  // colour factors are not valid for the alpha channel
    switch (b) {
        case D3D11_BLEND_SRC_COLOR: return D3D11_BLEND_SRC_ALPHA;
        case D3D11_BLEND_INV_SRC_COLOR: return D3D11_BLEND_INV_SRC_ALPHA;
        case D3D11_BLEND_DEST_COLOR: return D3D11_BLEND_DEST_ALPHA;
        case D3D11_BLEND_INV_DEST_COLOR: return D3D11_BLEND_INV_DEST_ALPHA;
        default: return b;
    }
}

void applyRenderStates() {
    if (!S.rsDirty) return;
    S.rsDirty = false;
    // Blend
    DWORD on = S.rs[D3DRS_ALPHABLENDENABLE], src = S.rs[D3DRS_SRCBLEND], dst = S.rs[D3DRS_DESTBLEND],
          op = S.rs[D3DRS_BLENDOP] ? S.rs[D3DRS_BLENDOP] : 1, mask = S.rs[D3DRS_COLORWRITEENABLE];
    uint64_t bk = uint64_t(on) | uint64_t(src) << 1 | uint64_t(dst) << 9 | uint64_t(op) << 17 | uint64_t(mask & 15) << 25;
    ID3D11BlendState*& bs = g_blendStates[bk];
    if (!bs) {
        D3D11_BLEND_DESC d{};
        auto& r = d.RenderTarget[0];
        r.BlendEnable = on ? TRUE : FALSE;
        r.SrcBlend = blend(src), r.DestBlend = blend(dst);
        r.BlendOp = op == 2 ? D3D11_BLEND_OP_SUBTRACT : op == 3 ? D3D11_BLEND_OP_REV_SUBTRACT : op == 4 ? D3D11_BLEND_OP_MIN
                    : op == 5 ? D3D11_BLEND_OP_MAX : D3D11_BLEND_OP_ADD;
        r.SrcBlendAlpha = alphaBlend(r.SrcBlend), r.DestBlendAlpha = alphaBlend(r.DestBlend), r.BlendOpAlpha = r.BlendOp;
        // D3D9 COLORWRITEENABLE bits are R=1 G=2 B=4 A=8, same as D3D11.
        r.RenderTargetWriteMask = UINT8(mask & 15);
        g_device->CreateBlendState(&d, &bs);
    }
    float factor[4]{};
    g_ctx->OMSetBlendState(bs, factor, 0xFFFFFFFF);
    // Depth
    DWORD z = S.rs[D3DRS_ZENABLE], zw = S.rs[D3DRS_ZWRITEENABLE], zf = S.rs[D3DRS_ZFUNC] ? S.rs[D3DRS_ZFUNC] : 4;
    uint64_t dk = uint64_t(z ? 1 : 0) | uint64_t(zw ? 1 : 0) << 1 | uint64_t(zf) << 2;
    ID3D11DepthStencilState*& ds = g_depthStates[dk];
    if (!ds) {
        D3D11_DEPTH_STENCIL_DESC d{};
        d.DepthEnable = z ? TRUE : FALSE;
        d.DepthWriteMask = zw ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO;
        d.DepthFunc = D3D11_COMPARISON_FUNC(std::clamp<DWORD>(zf, 1, 8));  // D3D9 and D3D11 comparison values match
        g_device->CreateDepthStencilState(&d, &ds);
    }
    g_ctx->OMSetDepthStencilState(ds, 0);
    // Rasterizer
    DWORD cull = S.rs[D3DRS_CULLMODE], fill = S.rs[D3DRS_FILLMODE];
    uint64_t rk = uint64_t(cull) | uint64_t(fill) << 4;
    ID3D11RasterizerState*& rs = g_rasterStates[rk];
    if (!rs) {
        D3D11_RASTERIZER_DESC d{};
        d.FillMode = fill == D3DFILL_WIREFRAME ? D3D11_FILL_WIREFRAME : D3D11_FILL_SOLID;
        // D3D9 front faces are clockwise; CCW mode culls counter-clockwise (back) faces.
        d.CullMode = cull == D3DCULL_CCW ? D3D11_CULL_BACK : cull == D3DCULL_CW ? D3D11_CULL_FRONT : D3D11_CULL_NONE;
        d.FrontCounterClockwise = FALSE;
        d.DepthClipEnable = TRUE;
        g_device->CreateRasterizerState(&d, &rs);
    }
    g_ctx->RSSetState(rs);
}

D3D11_TEXTURE_ADDRESS_MODE address(DWORD a) {
    return a == D3DTADDRESS_CLAMP ? D3D11_TEXTURE_ADDRESS_CLAMP : a == D3DTADDRESS_MIRROR ? D3D11_TEXTURE_ADDRESS_MIRROR
                                                                                         : D3D11_TEXTURE_ADDRESS_WRAP;
}
ID3D11SamplerState* samplerFor(DWORD stage) {
    const DWORD* s = S.sampler[stage];
    DWORD mag = s[D3DSAMP_MAGFILTER], min = s[D3DSAMP_MINFILTER], mip = s[D3DSAMP_MIPFILTER], aniso = s[D3DSAMP_MAXANISOTROPY];
    uint64_t key = uint64_t(s[D3DSAMP_ADDRESSU]) | uint64_t(s[D3DSAMP_ADDRESSV]) << 3 | uint64_t(s[D3DSAMP_ADDRESSW]) << 6 |
                   uint64_t(mag) << 9 | uint64_t(min) << 12 | uint64_t(mip) << 15 | uint64_t(aniso & 31) << 18;
    ID3D11SamplerState*& st = g_samplerStates[key];
    if (!st) {
        D3D11_SAMPLER_DESC d{};
        bool anisotropic = min == D3DTEXF_ANISOTROPIC || mag == D3DTEXF_ANISOTROPIC;
        bool linMin = min >= D3DTEXF_LINEAR, linMag = mag >= D3DTEXF_LINEAR, linMip = mip >= D3DTEXF_LINEAR;
        d.Filter = anisotropic ? D3D11_FILTER_ANISOTROPIC
                               : D3D11_FILTER((linMin ? 0x10 : 0) | (linMag ? 0x4 : 0) | (linMip ? 0x1 : 0));
        d.AddressU = address(s[D3DSAMP_ADDRESSU]), d.AddressV = address(s[D3DSAMP_ADDRESSV]), d.AddressW = address(s[D3DSAMP_ADDRESSW]);
        d.MaxAnisotropy = std::clamp<UINT>(aniso, 1, 16);
        d.ComparisonFunc = D3D11_COMPARISON_NEVER;
        d.MinLOD = 0, d.MaxLOD = mip == D3DTEXF_NONE ? 0 : D3D11_FLOAT32_MAX;
        g_device->CreateSamplerState(&d, &st);
    }
    return st;
}

// Input layout for (vertex shader, declaration or FVF, instancing). Semantics follow D3D9 usage names.
ID3D11InputLayout* layoutFor(const D3D11ShaderEntry* vs) {
    std::vector<D3D11_INPUT_ELEMENT_DESC> el;
    uint64_t key = 0;
    if (S.decl) {
        key = uint64_t(S.decl->identity) << 8;
        for (UINT i = 0; i < S.decl->count; i++) {
            const D3DVERTEXELEMENT9& e = S.decl->el[i];
            if (e.Stream >= 4) continue;
            bool inst = (S.streams[e.Stream].freq & D3DSTREAMSOURCE_INSTANCEDATA) != 0;
            key ^= uint64_t(inst) << (e.Stream + 1);
            D3D11_INPUT_ELEMENT_DESC d{};
            d.SemanticName = e.Usage == D3DDECLUSAGE_POSITION ? "POSITION" : e.Usage == D3DDECLUSAGE_NORMAL ? "NORMAL"
                             : e.Usage == D3DDECLUSAGE_COLOR ? "COLOR" : "TEXCOORD";
            d.SemanticIndex = e.Usage == D3DDECLUSAGE_POSITION ? 0 : e.UsageIndex;
            switch (e.Type) {
                case D3DDECLTYPE_FLOAT1: d.Format = DXGI_FORMAT_R32_FLOAT; break;
                case D3DDECLTYPE_FLOAT2: d.Format = DXGI_FORMAT_R32G32_FLOAT; break;
                case D3DDECLTYPE_FLOAT3: d.Format = DXGI_FORMAT_R32G32B32_FLOAT; break;
                case D3DDECLTYPE_FLOAT4: d.Format = DXGI_FORMAT_R32G32B32A32_FLOAT; break;
                case D3DDECLTYPE_D3DCOLOR: d.Format = DXGI_FORMAT_B8G8R8A8_UNORM; break;
                case D3DDECLTYPE_UBYTE4N: case D3DDECLTYPE_UBYTE4: d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; break;  // UBYTE4: 0..1, not 0..255
                case D3DDECLTYPE_SHORT2: case D3DDECLTYPE_SHORT2N: d.Format = DXGI_FORMAT_R16G16_SNORM; break;   // approximation: -1..1
                case D3DDECLTYPE_SHORT4: case D3DDECLTYPE_SHORT4N: d.Format = DXGI_FORMAT_R16G16B16A16_SNORM; break;
                default: continue;
            }
            d.InputSlot = e.Stream;
            d.AlignedByteOffset = e.Offset;
            d.InputSlotClass = inst ? D3D11_INPUT_PER_INSTANCE_DATA : D3D11_INPUT_PER_VERTEX_DATA;
            d.InstanceDataStepRate = inst ? 1 : 0;
            el.push_back(d);
        }
    } else {  // FVF (DrawPrimitiveUP): XYZW position, optional diffuse, optional one texcoord
        key = 0xF000000000000000ull | S.fvf;
        UINT offset = 0;
        el.push_back({"POSITION", 0, (S.fvf & 0x4002) == 0x4002 ? DXGI_FORMAT_R32G32B32A32_FLOAT : DXGI_FORMAT_R32G32B32_FLOAT,
                      0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0});
        offset = (S.fvf & 0x4002) == 0x4002 ? 16 : 12;
        if (S.fvf & D3DFVF_DIFFUSE) el.push_back({"COLOR", 0, DXGI_FORMAT_B8G8R8A8_UNORM, 0, offset, D3D11_INPUT_PER_VERTEX_DATA, 0}), offset += 4;
        if (S.fvf & D3DFVF_TEX1) el.push_back({"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, offset, D3D11_INPUT_PER_VERTEX_DATA, 0});
    }
    auto it = g_layouts.find({vs, key});
    if (it != g_layouts.end()) return it->second;
    ID3D11InputLayout* layout = nullptr;
    if (FAILED(g_device->CreateInputLayout(el.data(), UINT(el.size()), vs->code, vs->size, &layout))) {
        dlog("input layout for '%s' failed: the declaration lacks an input the vertex shader reads", vs->name);
        layout = nullptr;
    }
    g_layouts[{vs, key}] = layout;
    return layout;
}

void uploadConstants(ID3D11Buffer* cb, float (*regs)[4], bool& dirty) {
    if (!dirty) return;
    dirty = false;
    D3D11_MAPPED_SUBRESOURCE map;
    if (SUCCEEDED(g_ctx->Map(cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &map))) memcpy(map.pData, regs, 256 * 16), g_ctx->Unmap(cb, 0);
}

bool prepareDraw() {
    if (!S.vs || !S.ps || !S.vs->sh || !S.ps->sh) return false;
    const D3D11ShaderEntry* vs = S.vs->sh->entry;
    const D3D11ShaderEntry* ps = S.ps->sh->entry;
    ID3D11InputLayout* layout = layoutFor(vs);
    if (!layout) return false;
    // D3D11 links VS outputs to PS inputs by register: the PS inputs must be the first VS outputs, in order.
    static std::map<std::pair<const void*, const void*>, bool> linked;
    auto key = std::make_pair((const void*)vs, (const void*)ps);
    auto found = linked.find(key);
    if (found == linked.end()) {
        std::string out = vs->linkage, in = ps->linkage;
        bool ok = in.empty() || (out.compare(0, in.size(), in) == 0 && (out.size() == in.size() || out[in.size()] == ' '));
        if (!ok)
            dlog("shaders '%s' -> '%s' do not link on D3D11: vertex outputs [%s], pixel inputs [%s]. Declare the pixel "
                 "inputs in the same order as the vertex outputs (docs/SHADERS.md)", vs->name, ps->name, vs->linkage, ps->linkage);
        found = linked.emplace(key, ok).first;
    }
    if (!found->second) return false;
    bindTargets();
    applyViewport();
    applyRenderStates();
    g_ctx->IASetInputLayout(layout);
    g_ctx->VSSetShader(S.vs->sh->vs, nullptr, 0);
    g_ctx->PSSetShader(S.ps->sh->ps, nullptr, 0);
    uploadConstants(S.vcb, S.vsc, S.vscDirty);
    uploadConstants(S.pcb, S.psc, S.pscDirty);
    g_ctx->VSSetConstantBuffers(0, 1, &S.vcb);
    g_ctx->PSSetConstantBuffers(0, 1, &S.pcb);
    ID3D11ShaderResourceView* srvs[16]{};
    ID3D11SamplerState* samplers[16]{};
    for (UINT stage = 0; stage < 16; stage++) samplers[stage] = samplerFor(stage);
    for (UINT slot = 0; slot < 16; slot++) {
        UINT stage = ps->texToStage[slot];
        if (stage < 16 && S.tex[stage] && S.tex[stage]->tex) srvs[slot] = S.tex[stage]->tex->srv;
    }
    // A texture bound as the current render target must not also be read.
    ID3D11Texture2D* target = g_views[S.rt].texture;
    for (UINT slot = 0; slot < 16; slot++) {
        UINT stage = ps->texToStage[slot];
        if (srvs[slot] && stage < 16 && S.tex[stage]->tex->texture == target) srvs[slot] = nullptr;
    }
    g_ctx->PSSetShaderResources(0, 16, srvs);
    g_ctx->PSSetSamplers(0, 16, samplers);
    return true;
}

D3D11_PRIMITIVE_TOPOLOGY topology(D3DPRIMITIVETYPE t) {
    switch (t) {
        case D3DPT_POINTLIST: return D3D11_PRIMITIVE_TOPOLOGY_POINTLIST;
        case D3DPT_LINELIST: return D3D11_PRIMITIVE_TOPOLOGY_LINELIST;
        case D3DPT_LINESTRIP: return D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP;
        case D3DPT_TRIANGLESTRIP: return D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP;
        default: return D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
    }
}
UINT vertexCount(D3DPRIMITIVETYPE t, UINT n) {
    switch (t) {
        case D3DPT_POINTLIST: return n;
        case D3DPT_LINELIST: return n * 2;
        case D3DPT_LINESTRIP: return n + 1;
        case D3DPT_TRIANGLESTRIP: case D3DPT_TRIANGLEFAN: return n + 2;
        default: return n * 3;
    }
}
// Triangle fans do not exist in D3D11: draw them as indexed lists (0,i,i+1).
void bindFanIndices(UINT triangles) {
    UINT need = triangles * 3 * 2;
    if (need > S.fanCapacity) {
        if (S.fanIB) S.fanIB->Release();
        S.fanCapacity = std::max(need, 6144u);
        std::vector<uint16_t> idx(S.fanCapacity / 2);
        for (UINT i = 0; i + 2 < idx.size(); i += 3) idx[i] = 0, idx[i + 1] = uint16_t(i / 3 + 1), idx[i + 2] = uint16_t(i / 3 + 2);
        S.fanIB = makeBuffer(S.fanCapacity, D3D11_BIND_INDEX_BUFFER, false, idx.data());
    }
    g_ctx->IASetIndexBuffer(S.fanIB, DXGI_FORMAT_R16_UINT, 0);
}
void bindStreams() {
    ID3D11Buffer* buffers[4]{};
    UINT strides[4]{}, offsets[4]{};
    for (int i = 0; i < 4; i++)
        if (S.streams[i].vb && S.streams[i].vb->mem)
            buffers[i] = S.streams[i].vb->mem->buffer, strides[i] = S.streams[i].stride, offsets[i] = S.streams[i].offset;
    g_ctx->IASetVertexBuffers(0, 4, buffers, strides, offsets);
}
UINT instanceCount() {
    UINT f = S.streams[0].freq;
    return (f & D3DSTREAMSOURCE_INDEXEDDATA) ? std::max(1u, f & 0x3FFFFFFF) : 1;
}
}  // namespace

// --------------------------------------------------------------------------- reference counting
ULONG IUnknownLite::Release() {
    ULONG r = --refs;
    if (!r) delete this;
    return r;
}

// --------------------------------------------------------------------------- buffers
HRESULT IDirect3DVertexBuffer9::Lock(UINT offset, UINT size, void** data, DWORD) {
    if (!size) size = length - offset;
    if (offset + size > length) return D3DERR_INVALIDCALL;
    mem->lockOffset = offset, mem->lockSize = size;
    *data = mem->cpu.data() + offset;
    return S_OK;
}
HRESULT IDirect3DVertexBuffer9::Unlock() { uploadRange(mem, mem->lockOffset, mem->lockSize); return S_OK; }
IDirect3DVertexBuffer9::~IDirect3DVertexBuffer9() {
    if (mem) { if (mem->buffer) mem->buffer->Release(); delete mem; }
}
HRESULT IDirect3DIndexBuffer9::Lock(UINT offset, UINT size, void** data, DWORD) {
    if (!size) size = length - offset;
    if (offset + size > length) return D3DERR_INVALIDCALL;
    mem->lockOffset = offset, mem->lockSize = size;
    *data = mem->cpu.data() + offset;
    return S_OK;
}
HRESULT IDirect3DIndexBuffer9::Unlock() { uploadRange(mem, mem->lockOffset, mem->lockSize); return S_OK; }
IDirect3DIndexBuffer9::~IDirect3DIndexBuffer9() {
    if (mem) { if (mem->buffer) mem->buffer->Release(); delete mem; }
}

// --------------------------------------------------------------------------- surfaces and textures
HRESULT IDirect3DSurface9::GetDesc(D3DSURFACE_DESC* d) {
    *d = D3DSURFACE_DESC{};
    d->Format = format, d->Width = width, d->Height = height;
    return S_OK;
}
HRESULT IDirect3DSurface9::LockRect(D3DLOCKED_RECT* r, const RECT*, DWORD) {
    if (!cpu) return D3DERR_INVALIDCALL;  // only offscreen plain surfaces are CPU-readable
    r->Pitch = INT(width * 4), r->pBits = cpu;
    return S_OK;
}
HRESULT IDirect3DSurface9::UnlockRect() { return S_OK; }
IDirect3DSurface9::~IDirect3DSurface9() {
    auto it = g_views.find(this);
    if (it != g_views.end()) {
        if (it->second.rtv) it->second.rtv->Release();
        if (it->second.dsv) it->second.dsv->Release();
        if (it->second.texture && (depth || backbuffer)) it->second.texture->Release();
        g_views.erase(it);
    }
    free(cpu);
}

HRESULT IDirect3DTexture9::LockRect(UINT level, D3DLOCKED_RECT* r, const RECT*, DWORD) {
    UINT w = std::max(1u, width >> level), h = std::max(1u, height >> level), pitch, rows;
    levelLayout(format, w, h, pitch, rows);
    tex->lockLevel = level;
    tex->staging.assign(size_t(pitch) * rows, 0);
    r->Pitch = INT(pitch), r->pBits = tex->staging.data();
    return S_OK;
}
HRESULT IDirect3DTexture9::UnlockRect(UINT level) {
    if (level >= levels || tex->staging.empty()) return S_OK;
    UINT w = std::max(1u, width >> level), h = std::max(1u, height >> level), pitch, rows;
    levelLayout(format, w, h, pitch, rows);
    if (tex->expandLuminance) {  // L8 / A8L8 -> BGRA8 (L,L,L,A)
        std::vector<uint8_t> bgra(size_t(w) * h * 4);
        bool alpha = format == D3DFMT_A8L8;
        for (UINT y = 0; y < h; y++)
            for (UINT x = 0; x < w; x++) {
                const uint8_t* p = &tex->staging[size_t(y) * pitch + x * (alpha ? 2 : 1)];
                uint8_t* o = &bgra[(size_t(y) * w + x) * 4];
                o[0] = o[1] = o[2] = p[0], o[3] = alpha ? p[1] : 255;
            }
        g_ctx->UpdateSubresource(tex->texture, level, nullptr, bgra.data(), w * 4, 0);
    } else {
        g_ctx->UpdateSubresource(tex->texture, level, nullptr, tex->staging.data(), pitch, 0);
    }
    std::vector<uint8_t>().swap(tex->staging);
    return S_OK;
}
HRESULT IDirect3DTexture9::GetSurfaceLevel(UINT level, IDirect3DSurface9** s) {
    if (!(usage & D3DUSAGE_RENDERTARGET) || level >= tex->levels.size()) return D3DERR_INVALIDCALL;
    *s = tex->levels[level];
    (*s)->AddRef();
    return S_OK;
}
HRESULT IDirect3DTexture9::GetLevelDesc(UINT level, D3DSURFACE_DESC* d) {
    *d = D3DSURFACE_DESC{};
    d->Format = format, d->Usage = usage, d->Width = std::max(1u, width >> level), d->Height = std::max(1u, height >> level);
    return S_OK;
}
IDirect3DTexture9::~IDirect3DTexture9() {
    if (!tex) return;
    for (IDirect3DSurface9* s : tex->levels) s->owner = nullptr, s->Release();
    if (tex->srv) tex->srv->Release();
    if (tex->texture) tex->texture->Release();
    delete tex;
}

// --------------------------------------------------------------------------- device: resources
HRESULT IDirect3DDevice9::CreateTexture(UINT w, UINT h, UINT levelCount, DWORD usage, D3DFORMAT fmt, D3DPOOL, IDirect3DTexture9** out, HANDLE*) {
    bool expand;
    DXGI_FORMAT dxgi = textureFormat(fmt, expand);
    if (dxgi == DXGI_FORMAT_UNKNOWN) return D3DERR_INVALIDCALL;
    bool rt = (usage & D3DUSAGE_RENDERTARGET) != 0;
    if (!levelCount) {  // D3D9: 0 means the full chain
        levelCount = 1;
        for (UINT s = std::max(w, h); s > 1; s >>= 1) levelCount++;
    }
    if (rt) levelCount = 1;
    D3D11_TEXTURE2D_DESC d{};
    d.Width = w, d.Height = h, d.MipLevels = levelCount, d.ArraySize = 1, d.Format = dxgi, d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE | (rt ? D3D11_BIND_RENDER_TARGET : 0);
    XenonTexture* x = new XenonTexture();
    if (FAILED(g_device->CreateTexture2D(&d, nullptr, &x->texture)) ||
        FAILED(g_device->CreateShaderResourceView(x->texture, nullptr, &x->srv))) {
        if (x->texture) x->texture->Release();
        delete x;
        return E_OUTOFMEMORY;
    }
    x->format = dxgi, x->expandLuminance = expand;
    IDirect3DTexture9* t = new IDirect3DTexture9();
    t->tex = x, t->width = w, t->height = h, t->levels = levelCount, t->format = fmt, t->usage = usage;
    if (rt) {
        IDirect3DSurface9* s = makeSurface(w, h, fmt, false, false, x->texture);
        s->owner = t;
        x->levels.push_back(s);
    }
    *out = t;
    return S_OK;
}
static HRESULT createBuffer(UINT len, DWORD usage, UINT bind, XenonBuffer*& mem) {
    mem = new XenonBuffer();
    mem->cpu.assign(len, 0);
    mem->dynamic = (usage & D3DUSAGE_DYNAMIC) != 0;
    mem->buffer = makeBuffer(len, bind, mem->dynamic);
    if (!mem->buffer) { delete mem; mem = nullptr; return E_OUTOFMEMORY; }
    return S_OK;
}
HRESULT IDirect3DDevice9::CreateVertexBuffer(UINT len, DWORD usage, DWORD, D3DPOOL, IDirect3DVertexBuffer9** out, HANDLE*) {
    IDirect3DVertexBuffer9* b = new IDirect3DVertexBuffer9();
    if (FAILED(createBuffer(len, usage, D3D11_BIND_VERTEX_BUFFER, b->mem))) { delete b; return E_OUTOFMEMORY; }
    b->length = len;
    *out = b;
    return S_OK;
}
HRESULT IDirect3DDevice9::CreateIndexBuffer(UINT len, DWORD usage, D3DFORMAT fmt, D3DPOOL, IDirect3DIndexBuffer9** out, HANDLE*) {
    IDirect3DIndexBuffer9* b = new IDirect3DIndexBuffer9();
    if (FAILED(createBuffer(len, usage, D3D11_BIND_INDEX_BUFFER, b->mem))) { delete b; return E_OUTOFMEMORY; }
    b->length = len, b->is32 = fmt == D3DFMT_INDEX32;
    *out = b;
    return S_OK;
}
HRESULT IDirect3DDevice9::CreateVertexDeclaration(const D3DVERTEXELEMENT9* el, IDirect3DVertexDeclaration9** out) {
    IDirect3DVertexDeclaration9* d = new IDirect3DVertexDeclaration9();
    while (el->Stream != 0xFF && d->count < 16) d->el[d->count++] = *el++;
    d->identity = ++g_declSerial;
    *out = d;
    return S_OK;
}
HRESULT IDirect3DDevice9::CreateVertexShader(const DWORD* code, IDirect3DVertexShader9** out) {
    const D3D11ShaderEntry* e = *reinterpret_cast<const D3D11ShaderEntry* const*>(code);
    XenonShader* x = new XenonShader();
    x->entry = e;
    if (FAILED(g_device->CreateVertexShader(e->code, e->size, nullptr, &x->vs))) { delete x; return D3DERR_INVALIDCALL; }
    IDirect3DVertexShader9* s = new IDirect3DVertexShader9();
    s->sh = x;
    *out = s;
    return S_OK;
}
HRESULT IDirect3DDevice9::CreatePixelShader(const DWORD* code, IDirect3DPixelShader9** out) {
    const D3D11ShaderEntry* e = *reinterpret_cast<const D3D11ShaderEntry* const*>(code);
    XenonShader* x = new XenonShader();
    x->entry = e;
    if (FAILED(g_device->CreatePixelShader(e->code, e->size, nullptr, &x->ps))) { delete x; return D3DERR_INVALIDCALL; }
    IDirect3DPixelShader9* s = new IDirect3DPixelShader9();
    s->sh = x;
    *out = s;
    return S_OK;
}
HRESULT IDirect3DDevice9::CreateDepthStencilSurface(UINT w, UINT h, D3DFORMAT, D3DMULTISAMPLE_TYPE, DWORD, BOOL, IDirect3DSurface9** out, HANDLE*) {
    D3D11_TEXTURE2D_DESC d{};
    d.Width = w, d.Height = h, d.MipLevels = 1, d.ArraySize = 1, d.Format = DXGI_FORMAT_D24_UNORM_S8_UINT, d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT, d.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    ID3D11Texture2D* tex = nullptr;
    if (FAILED(g_device->CreateTexture2D(&d, nullptr, &tex))) return E_OUTOFMEMORY;
    *out = makeSurface(w, h, D3DFMT_D24S8, true, false, tex);
    return S_OK;
}
HRESULT IDirect3DDevice9::CreateOffscreenPlainSurface(UINT w, UINT h, D3DFORMAT fmt, D3DPOOL, IDirect3DSurface9** out, HANDLE*) {
    IDirect3DSurface9* s = new IDirect3DSurface9();
    s->width = w, s->height = h, s->format = fmt;
    s->cpu = calloc(size_t(w) * h, 4);
    *out = s;
    return S_OK;
}

// --------------------------------------------------------------------------- device: targets
HRESULT IDirect3DDevice9::SetRenderTarget(DWORD index, IDirect3DSurface9* s) {
    if (index != 0 || !s) return D3DERR_INVALIDCALL;
    S.rt = s;
    S.viewport = D3DVIEWPORT9{0, 0, s->width, s->height, 0, 1};  // D3D9 resets the viewport to the new target
    return S_OK;
}
HRESULT IDirect3DDevice9::GetRenderTarget(DWORD, IDirect3DSurface9** s) { *s = S.rt; S.rt->AddRef(); return S_OK; }
HRESULT IDirect3DDevice9::SetDepthStencilSurface(IDirect3DSurface9* s) { S.depth = s; return S_OK; }
HRESULT IDirect3DDevice9::GetDepthStencilSurface(IDirect3DSurface9** s) {
    *s = S.depth;
    if (S.depth) S.depth->AddRef();
    return S.depth ? S_OK : D3DERR_INVALIDCALL;
}
HRESULT IDirect3DDevice9::GetBackBuffer(UINT, UINT, D3DBACKBUFFER_TYPE, IDirect3DSurface9** s) {
    *s = S.backbuffer;
    S.backbuffer->AddRef();
    return S_OK;
}
HRESULT IDirect3DDevice9::GetRenderTargetData(IDirect3DSurface9* rt, IDirect3DSurface9* dst) {
    ID3D11Texture2D* src = g_views[rt].texture;
    if (!src || !dst->cpu) return D3DERR_INVALIDCALL;
    D3D11_TEXTURE2D_DESC d;
    src->GetDesc(&d);
    d.Usage = D3D11_USAGE_STAGING, d.BindFlags = 0, d.CPUAccessFlags = D3D11_CPU_ACCESS_READ, d.MiscFlags = 0;
    ID3D11Texture2D* staging = nullptr;
    if (FAILED(g_device->CreateTexture2D(&d, nullptr, &staging))) return E_OUTOFMEMORY;
    g_ctx->CopyResource(staging, src);
    D3D11_MAPPED_SUBRESOURCE map;
    HRESULT hr = g_ctx->Map(staging, 0, D3D11_MAP_READ, 0, &map);
    if (SUCCEEDED(hr)) {
        UINT w = std::min(dst->width, d.Width), h = std::min(dst->height, d.Height);
        bool rgba = d.Format == DXGI_FORMAT_R8G8B8A8_UNORM;
        for (UINT y = 0; y < h; y++) {
            const uint8_t* in = (const uint8_t*)map.pData + size_t(y) * map.RowPitch;
            uint8_t* o = (uint8_t*)dst->cpu + size_t(y) * dst->width * 4;
            memcpy(o, in, size_t(w) * 4);
            if (rgba) for (UINT x = 0; x < w; x++) std::swap(o[x * 4], o[x * 4 + 2]);  // to D3D9 X8R8G8B8 byte order
        }
        g_ctx->Unmap(staging, 0);
    }
    staging->Release();
    return hr;
}
HRESULT IDirect3DDevice9::SetViewport(const D3DVIEWPORT9* vp) { S.viewport = *vp; return S_OK; }
HRESULT IDirect3DDevice9::Clear(DWORD, const void*, DWORD flags, D3DCOLOR color, float z, DWORD stencil) {
    if (flags & D3DCLEAR_TARGET) {
        float c[4] = {((color >> 16) & 255) / 255.0f, ((color >> 8) & 255) / 255.0f, (color & 255) / 255.0f, (color >> 24) / 255.0f};
        if (ID3D11RenderTargetView* rtv = g_views[S.rt].rtv) g_ctx->ClearRenderTargetView(rtv, c);
    }
    if ((flags & (D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL)) && S.depth)
        if (ID3D11DepthStencilView* dsv = g_views[S.depth].dsv)
            g_ctx->ClearDepthStencilView(dsv, ((flags & D3DCLEAR_ZBUFFER) ? D3D11_CLEAR_DEPTH : 0) |
                                                  ((flags & D3DCLEAR_STENCIL) ? D3D11_CLEAR_STENCIL : 0), z, UINT8(stencil));
    return S_OK;
}
HRESULT IDirect3DDevice9::BeginScene() { return S_OK; }
HRESULT IDirect3DDevice9::EndScene() { return S_OK; }
HRESULT IDirect3DDevice9::Present(const RECT*, const RECT*, HWND, const void*) {
    if (!g_swap) return S_OK;  // headless: rendering goes to an offscreen back buffer
    HRESULT hr = g_swap->Present(g_presentInterval, 0);
    // Flip-model swap chains unbind the back buffer after Present.
    S.upOffset = 0;
    return hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET ? D3DERR_DEVICELOST : S_OK;
}

// --------------------------------------------------------------------------- device: state
HRESULT IDirect3DDevice9::SetRenderState(D3DRENDERSTATETYPE state, DWORD value) {
    if (unsigned(state) < 256 && S.rs[state] != value) S.rs[state] = value, S.rsDirty = true;
    return S_OK;
}
HRESULT IDirect3DDevice9::SetSamplerState(DWORD stage, D3DSAMPLERSTATETYPE type, DWORD value) {
    if (stage < 16 && unsigned(type) < 16) S.sampler[stage][type] = value;
    return S_OK;
}
HRESULT IDirect3DDevice9::GetSamplerState(DWORD stage, D3DSAMPLERSTATETYPE type, DWORD* value) {
    *value = stage < 16 && unsigned(type) < 16 ? S.sampler[stage][type] : 0;
    return S_OK;
}
HRESULT IDirect3DDevice9::SetTexture(DWORD stage, IDirect3DTexture9* t) {
    if (stage < 16) S.tex[stage] = t;
    return S_OK;
}
HRESULT IDirect3DDevice9::SetVertexShader(IDirect3DVertexShader9* vs) { S.vs = vs; return S_OK; }
HRESULT IDirect3DDevice9::SetPixelShader(IDirect3DPixelShader9* ps) { S.ps = ps; return S_OK; }
HRESULT IDirect3DDevice9::SetVertexShaderConstantF(UINT reg, const float* data, UINT count) {
    if (reg + count > 256) return D3DERR_INVALIDCALL;
    if (memcmp(S.vsc[reg], data, count * 16)) memcpy(S.vsc[reg], data, count * 16), S.vscDirty = true;
    return S_OK;
}
HRESULT IDirect3DDevice9::SetPixelShaderConstantF(UINT reg, const float* data, UINT count) {
    if (reg + count > 256) return D3DERR_INVALIDCALL;
    if (memcmp(S.psc[reg], data, count * 16)) memcpy(S.psc[reg], data, count * 16), S.pscDirty = true;
    return S_OK;
}
HRESULT IDirect3DDevice9::SetVertexDeclaration(IDirect3DVertexDeclaration9* decl) { S.decl = decl; S.fvf = 0; return S_OK; }
HRESULT IDirect3DDevice9::SetFVF(DWORD fvf) { S.fvf = fvf; S.decl = nullptr; return S_OK; }
HRESULT IDirect3DDevice9::SetStreamSource(UINT stream, IDirect3DVertexBuffer9* vb, UINT offset, UINT stride) {
    if (stream >= 4) return D3DERR_INVALIDCALL;
    S.streams[stream].vb = vb, S.streams[stream].offset = offset, S.streams[stream].stride = stride;
    return S_OK;
}
HRESULT IDirect3DDevice9::SetStreamSourceFreq(UINT stream, UINT setting) {
    if (stream >= 4) return D3DERR_INVALIDCALL;
    S.streams[stream].freq = setting;
    return S_OK;
}
HRESULT IDirect3DDevice9::SetIndices(IDirect3DIndexBuffer9* ib) { S.indices = ib; return S_OK; }

// --------------------------------------------------------------------------- device: draws
HRESULT IDirect3DDevice9::DrawPrimitive(D3DPRIMITIVETYPE type, UINT start, UINT count) {
    if (!count || !prepareDraw()) return S_OK;
    bindStreams();
    if (type == D3DPT_TRIANGLEFAN) {
        g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        bindFanIndices(count);
        g_ctx->DrawIndexed(count * 3, 0, INT(start));
        return S_OK;
    }
    g_ctx->IASetPrimitiveTopology(topology(type));
    g_ctx->Draw(vertexCount(type, count), start);
    return S_OK;
}
HRESULT IDirect3DDevice9::DrawIndexedPrimitive(D3DPRIMITIVETYPE type, INT baseVertex, UINT, UINT, UINT startIndex, UINT count) {
    if (!count || !S.indices || !prepareDraw()) return S_OK;
    bindStreams();
    g_ctx->IASetIndexBuffer(S.indices->mem->buffer, S.indices->is32 ? DXGI_FORMAT_R32_UINT : DXGI_FORMAT_R16_UINT, 0);
    g_ctx->IASetPrimitiveTopology(topology(type));  // indexed fans are not supported (D3D11 has none)
    UINT instances = instanceCount();
    if (instances > 1) g_ctx->DrawIndexedInstanced(vertexCount(type, count), instances, startIndex, baseVertex, 0);
    else g_ctx->DrawIndexed(vertexCount(type, count), startIndex, baseVertex);
    return S_OK;
}
HRESULT IDirect3DDevice9::DrawPrimitiveUP(D3DPRIMITIVETYPE type, UINT count, const void* data, UINT stride) {
    if (!count || !prepareDraw()) return S_OK;
    UINT vertices = vertexCount(type, count), bytes = vertices * stride;
    if (bytes > S.upCapacity) {
        if (S.upVB) S.upVB->Release();
        S.upCapacity = std::max(bytes * 2, 1u << 20);
        S.upVB = makeBuffer(S.upCapacity, D3D11_BIND_VERTEX_BUFFER, true);
        S.upOffset = S.upCapacity;  // force DISCARD
    }
    D3D11_MAP mode = S.upOffset + bytes <= S.upCapacity && S.upOffset ? D3D11_MAP_WRITE_NO_OVERWRITE : D3D11_MAP_WRITE_DISCARD;
    if (mode == D3D11_MAP_WRITE_DISCARD) S.upOffset = 0;
    D3D11_MAPPED_SUBRESOURCE map;
    if (FAILED(g_ctx->Map(S.upVB, 0, mode, 0, &map))) return S_OK;
    memcpy((uint8_t*)map.pData + S.upOffset, data, bytes);
    g_ctx->Unmap(S.upVB, 0);
    UINT offset = S.upOffset;
    S.upOffset += (bytes + 15) & ~15u;
    g_ctx->IASetVertexBuffers(0, 1, &S.upVB, &stride, &offset);
    if (type == D3DPT_TRIANGLEFAN) {
        g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        bindFanIndices(count);
        g_ctx->DrawIndexed(count * 3, 0, 0);
    } else {
        g_ctx->IASetPrimitiveTopology(topology(type));
        g_ctx->Draw(vertices, 0);
    }
    return S_OK;
}

// --------------------------------------------------------------------------- creation
HRESULT IDirect3D9::CreateDevice(UINT, D3DDEVTYPE, HWND window, DWORD, D3DPRESENT_PARAMETERS* pp, IDirect3DDevice9** out) {
    D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
    D3D_FEATURE_LEVEL got;
    // E360_HEADLESS=1 (opt-in, for capture on machines without a desktop session such as a
    // Windows service or SSH): render with WARP into an offscreen back buffer, no swap chain.
    char headlessEnv[8] = {};
    const bool headless = GetEnvironmentVariableA("E360_HEADLESS", headlessEnv, sizeof headlessEnv) && headlessEnv[0] == '1';
    HRESULT hr = D3D11CreateDevice(nullptr, headless ? D3D_DRIVER_TYPE_WARP : D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                   D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels, 3, D3D11_SDK_VERSION, &g_device, &got, &g_ctx);
    if (FAILED(hr)) return hr;
    IDXGIDevice* dxgiDevice = nullptr;
    IDXGIAdapter* adapter = nullptr;
    IDXGIFactory2* factory = nullptr;
    g_device->QueryInterface(__uuidof(IDXGIDevice), (void**)&dxgiDevice);
    dxgiDevice->GetAdapter(&adapter);
    adapter->GetParent(__uuidof(IDXGIFactory2), (void**)&factory);
    DXGI_SWAP_CHAIN_DESC1 sd{};
    sd.Width = pp->BackBufferWidth, sd.Height = pp->BackBufferHeight;
    sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = 2;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    sd.Scaling = DXGI_SCALING_STRETCH;
#ifdef E360_UWP
    hr = factory->CreateSwapChainForCoreWindow(g_device, (IUnknown*)g_e360CoreWindow, &sd, nullptr, &g_swap);
#else
    hr = headless ? S_OK : factory->CreateSwapChainForHwnd(g_device, (HWND)window, &sd, nullptr, nullptr, &g_swap);
#endif
    factory->Release(), adapter->Release(), dxgiDevice->Release();
    if (FAILED(hr)) return hr;
    g_presentInterval = pp->PresentationInterval == D3DPRESENT_INTERVAL_IMMEDIATE ? 0 : 1;
    ID3D11Texture2D* back = nullptr;
    if (g_swap) {
        g_swap->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&back);
    } else {
        D3D11_TEXTURE2D_DESC td{};
        td.Width = sd.Width, td.Height = sd.Height, td.MipLevels = 1, td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM, td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT, td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        hr = g_device->CreateTexture2D(&td, nullptr, &back);
        if (FAILED(hr)) return hr;
    }
    S.backbuffer = makeSurface(sd.Width, sd.Height, D3DFMT_X8R8G8B8, false, true, back);
    S.rt = S.backbuffer;
    if (pp->EnableAutoDepthStencil) {
        IDirect3DSurface9* depth = nullptr;
        IDirect3DDevice9 tmp;
        tmp.CreateDepthStencilSurface(sd.Width, sd.Height, D3DFMT_D24S8, D3DMULTISAMPLE_NONE, 0, FALSE, &depth, nullptr);
        S.autoDepth = S.depth = depth;
    }
    S.viewport = D3DVIEWPORT9{0, 0, sd.Width, sd.Height, 0, 1};
    S.vcb = makeBuffer(256 * 16, D3D11_BIND_CONSTANT_BUFFER, true);
    S.pcb = makeBuffer(256 * 16, D3D11_BIND_CONSTANT_BUFFER, true);
    // D3D9 defaults.
    S.rs[D3DRS_ZENABLE] = TRUE, S.rs[D3DRS_ZWRITEENABLE] = TRUE, S.rs[D3DRS_ZFUNC] = 4 /*LESSEQUAL*/;
    S.rs[D3DRS_CULLMODE] = D3DCULL_CCW, S.rs[D3DRS_FILLMODE] = D3DFILL_SOLID, S.rs[D3DRS_SRCBLEND] = D3DBLEND_ONE;
    S.rs[D3DRS_DESTBLEND] = D3DBLEND_ZERO, S.rs[D3DRS_COLORWRITEENABLE] = 15, S.rs[D3DRS_BLENDOP] = 1;
    for (auto& s : S.sampler) {
        s[D3DSAMP_ADDRESSU] = s[D3DSAMP_ADDRESSV] = s[D3DSAMP_ADDRESSW] = D3DTADDRESS_WRAP;
        s[D3DSAMP_MAGFILTER] = s[D3DSAMP_MINFILTER] = D3DTEXF_POINT, s[D3DSAMP_MIPFILTER] = D3DTEXF_NONE;
        s[D3DSAMP_MAXANISOTROPY] = 1;
    }
    *out = new IDirect3DDevice9();
    return S_OK;
}
HRESULT IDirect3D9::GetAdapterIdentifier(UINT, DWORD, D3DADAPTER_IDENTIFIER9* id) {
    *id = D3DADAPTER_IDENTIFIER9{};
    snprintf(id->Description, sizeof id->Description, "Direct3D 11 (Engine360 backend)");
    if (!g_device) return S_OK;
    IDXGIDevice* dxgiDevice = nullptr;
    IDXGIAdapter* adapter = nullptr;
    if (SUCCEEDED(g_device->QueryInterface(__uuidof(IDXGIDevice), (void**)&dxgiDevice)) && SUCCEEDED(dxgiDevice->GetAdapter(&adapter))) {
        DXGI_ADAPTER_DESC d;
        adapter->GetDesc(&d);
        char name[128];
        WideCharToMultiByte(CP_UTF8, 0, d.Description, -1, name, sizeof name, nullptr, nullptr);
        snprintf(id->Description, sizeof id->Description, "%s (Direct3D 11 backend)", name);
        adapter->Release();
    }
    if (dxgiDevice) dxgiDevice->Release();
    return S_OK;
}
IDirect3D9* Direct3DCreate9(UINT) { return new IDirect3D9(); }
