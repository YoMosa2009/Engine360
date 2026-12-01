// Engine360 assets: .dds textures and .e3m static models from the game's data folder, and the built-in model renderer.
// File data is little-endian on every platform; the loaders convert to the CPU's order (the Xbox 360 is big-endian).
// (Made by Claude Opus 5.5, 2026-11-29.)
#include "e360/draw.h"
#include "internal.h"
#include <string.h>
#include <map>
#include <memory>
#include <string>

namespace e360 {

namespace detail {
uint32_t loadLE32(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }
uint16_t loadLE16(const uint8_t* p) { return uint16_t(p[0] | p[1] << 8); }
float loadLEFloat(const uint8_t* p) {
    uint32_t u = loadLE32(p);
    float f;
    memcpy(&f, &u, 4);
    return f;
}
}  // namespace detail

namespace {
using detail::loadLE16;
using detail::loadLE32;
using detail::loadLEFloat;

struct Assets {
    std::map<std::string, IDirect3DTexture9*> textureCache;  // by path
    std::map<IDirect3DTexture9*, TextureInfo> info;          // every texture the loaders made (released at exit)
    std::map<std::string, std::unique_ptr<Model>> models;
    IDirect3DTexture9* white = nullptr;
    IDirect3DVertexDeclaration9* modelDecl = nullptr;
    IDirect3DVertexShader9* modelVS = nullptr;
    IDirect3DPixelShader9* modelPS = nullptr;
    bool modelShadersTried = false;
    Light light;
};
Assets* assets() {
    static Assets* a = new Assets();
    return a;
}

constexpr uint32_t fourCC(char a, char b, char c, char d) {
    return uint32_t(uint8_t(a)) | uint32_t(uint8_t(b)) << 8 | uint32_t(uint8_t(c)) << 16 | uint32_t(uint8_t(d)) << 24;
}

// How a DDS pixel format is stored on the GPU.
enum class Src { DXT1, DXT5, BGRA8, RGBA8, BGRX8, BGR8, L8, A8L8 };

}  // namespace

// ---- Textures

IDirect3DTexture9* loadTextureFromMemory(const void* data, size_t bytes, TextureInfo* out) {
    const uint8_t* p = static_cast<const uint8_t*>(data);
    if (!p || bytes < 128 || loadLE32(p) != fourCC('D', 'D', 'S', ' ') || loadLE32(p + 4) != 124) {
        log("e360: not a DDS file");
        return nullptr;
    }
    unsigned height = loadLE32(p + 12), width = loadLE32(p + 16), mips = loadLE32(p + 28);
    uint32_t pfFlags = loadLE32(p + 80), cc = loadLE32(p + 84), bits = loadLE32(p + 88);
    uint32_t rMask = loadLE32(p + 92), aMask = loadLE32(p + 104);
    if (!width || !height || width > 8192 || height > 8192) { log("e360: DDS size %ux%u not supported", width, height); return nullptr; }
    if (mips == 0 || !(loadLE32(p + 8) & 0x20000)) mips = 1;  // DDSD_MIPMAPCOUNT
    Src src;
    D3DFORMAT format;
    if (pfFlags & 0x4) {  // DDPF_FOURCC
        if (cc == fourCC('D', 'X', 'T', '1')) src = Src::DXT1, format = D3DFMT_DXT1;
        else if (cc == fourCC('D', 'X', 'T', '5')) src = Src::DXT5, format = D3DFMT_DXT5;
        else { log("e360: DDS compression '%.4s' not supported (use DXT1 or DXT5)", (const char*)p + 84); return nullptr; }
    } else if ((pfFlags & 0x40) && bits == 32) {  // DDPF_RGB
        bool alpha = (pfFlags & 0x1) && aMask;
        src = rMask == 0x00FF0000u ? (alpha ? Src::BGRA8 : Src::BGRX8) : Src::RGBA8;
        format = D3DFMT_A8R8G8B8;
    } else if ((pfFlags & 0x40) && bits == 24 && rMask == 0x00FF0000u) {
        src = Src::BGR8, format = D3DFMT_A8R8G8B8;
    } else if ((pfFlags & 0x20000) && bits == 8) {  // DDPF_LUMINANCE
        src = Src::L8, format = D3DFMT_L8;
    } else if ((pfFlags & 0x20000) && bits == 16) {
        src = Src::A8L8, format = D3DFMT_A8L8;
    } else {
        log("e360: DDS pixel format not supported (flags 0x%x, %u bits)", pfFlags, bits);
        return nullptr;
    }
    bool block = src == Src::DXT1 || src == Src::DXT5;
    unsigned srcTexel = src == Src::BGR8 ? 3 : src == Src::L8 ? 1 : src == Src::A8L8 ? 2 : 4;
    size_t at = 128;
    for (unsigned level = 0, w = width, h = height; level < mips; level++) {
        size_t rowBytes = block ? size_t((w + 3) / 4) * (src == Src::DXT1 ? 8 : 16) : size_t(w) * srcTexel;
        size_t rows = block ? (h + 3) / 4 : h;
        if (at + rowBytes * rows > bytes) {
            if (level == 0) { log("e360: DDS data is truncated"); return nullptr; }
            mips = level;  // keep the complete levels
            break;
        }
        at += rowBytes * rows;
        w = w > 1 ? w / 2 : 1, h = h > 1 ? h / 2 : 1;
    }
    IDirect3DTexture9* tex = nullptr;
    if (FAILED(device()->CreateTexture(width, height, mips, 0, format, D3DPOOL_MANAGED, &tex, nullptr)) || !tex) {
        log("e360: CreateTexture %ux%u (%u levels) failed", width, height, mips);
        return nullptr;
    }
    at = 128;
    for (unsigned level = 0, w = width, h = height; level < mips; level++) {
        size_t rowBytes = block ? size_t((w + 3) / 4) * (src == Src::DXT1 ? 8 : 16) : size_t(w) * srcTexel;
        size_t rows = block ? (h + 3) / 4 : h;
        D3DLOCKED_RECT r;
        if (SUCCEEDED(tex->LockRect(level, &r, nullptr, 0))) {
            for (size_t y = 0; y < rows; y++) {
                const uint8_t* s = p + at + y * rowBytes;
                uint8_t* d = (uint8_t*)r.pBits + y * size_t(r.Pitch);
                switch (src) {
                    case Src::DXT1: case Src::DXT5: case Src::L8:
                        memcpy(d, s, rowBytes);  // blocks stay little-endian; the Xbox 360 backend converts them
                        break;
                    case Src::A8L8:
                        for (unsigned x = 0; x < w; x++) {
                            uint16_t v = loadLE16(s + x * 2);
                            memcpy(d + x * 2, &v, 2);
                        }
                        break;
                    default:
                        for (unsigned x = 0; x < w; x++) {
                            const uint8_t* t = s + size_t(x) * srcTexel;
                            uint32_t argb;
                            if (src == Src::BGRA8) argb = loadLE32(t);
                            else if (src == Src::BGRX8) argb = loadLE32(t) | 0xFF000000u;
                            else if (src == Src::BGR8) argb = 0xFF000000u | uint32_t(t[2]) << 16 | uint32_t(t[1]) << 8 | t[0];
                            else argb = uint32_t(t[3]) << 24 | uint32_t(t[0]) << 16 | uint32_t(t[1]) << 8 | t[2];  // RGBA bytes
                            memcpy(d + x * 4, &argb, 4);  // native 0xAARRGGBB, as createTexture writes it
                        }
                        break;
                }
            }
            tex->UnlockRect(level);
        }
        at += rowBytes * rows;
        w = w > 1 ? w / 2 : 1, h = h > 1 ? h / 2 : 1;
    }
    TextureInfo info{int(width), int(height), int(mips), format};
    assets()->info[tex] = info;
    if (out) *out = info;
    return tex;
}

IDirect3DTexture9* loadTexture(const char* relative, TextureInfo* out) {
    if (!relative) return nullptr;
    Assets* a = assets();
    auto it = a->textureCache.find(relative);
    if (it != a->textureCache.end()) {
        if (out) textureInfo(it->second, *out);
        return it->second;
    }
    std::vector<uint8_t> file;
    if (!readFile(relative, file)) { log("e360: loadTexture: cannot read %s", relative); return nullptr; }
    IDirect3DTexture9* tex = loadTextureFromMemory(file.data(), file.size(), out);
    if (!tex) { log("e360: loadTexture: %s failed", relative); return nullptr; }
    a->textureCache[relative] = tex;
    return tex;
}

void releaseTexture(IDirect3DTexture9* texture) {
    if (!texture) return;
    Assets* a = assets();
    if (texture == a->white) return;
    for (auto it = a->textureCache.begin(); it != a->textureCache.end();) {
        if (it->second == texture) it = a->textureCache.erase(it);
        else ++it;
    }
    auto it = a->info.find(texture);
    if (it == a->info.end()) return;  // not ours: leave it alone
    a->info.erase(it);
    texture->Release();
}

bool textureInfo(IDirect3DTexture9* texture, TextureInfo& info) {
    auto it = assets()->info.find(texture);
    if (it == assets()->info.end()) return false;
    info = it->second;
    return true;
}

IDirect3DTexture9* whiteTexture() {
    Assets* a = assets();
    if (!a->white) {
        uint32_t texels[16];
        for (uint32_t& t : texels) t = 0xFFFFFFFFu;
        a->white = createTexture(4, 4, texels);
    }
    return a->white;
}

// ---- Models

namespace {
constexpr size_t kModelHeader = 60, kPartBytes = 92;
}

Model* loadModel(const char* relative) {
    if (!relative) return nullptr;
    Assets* a = assets();
    auto it = a->models.find(relative);
    if (it != a->models.end()) return it->second.get();
    std::vector<uint8_t> f;
    if (!readFile(relative, f)) { log("e360: loadModel: cannot read %s", relative); return nullptr; }
    // .e3m (tools/e360_assets.py model), little-endian: "E3M1", u32 vertexCount, indexCount, partCount, flags (1 = 32-bit
    // indices), float boundsMin[3], boundsMax[3], center[3], radius; parts {u32 firstIndex, indexCount; float color[4];
    // u32 flags (1 = alpha test); char texture[64]}; vertices (8 floats: position, normal, uv); indices.
    if (f.size() < kModelHeader || memcmp(f.data(), "E3M1", 4) != 0) { log("e360: loadModel: %s is not an .e3m model", relative); return nullptr; }
    auto m = std::make_unique<Model>();
    m->vertexCount = loadLE32(&f[4]), m->indexCount = loadLE32(&f[8]);
    unsigned partCount = loadLE32(&f[12]);
    m->index32 = (loadLE32(&f[16]) & 1) != 0;
    float b[10];
    for (int i = 0; i < 10; i++) b[i] = loadLEFloat(&f[20 + i * 4]);
    m->boundsMin = {b[0], b[1], b[2]}, m->boundsMax = {b[3], b[4], b[5]}, m->center = {b[6], b[7], b[8]}, m->radius = b[9];
    size_t vAt = kModelHeader + size_t(partCount) * kPartBytes, vBytes = size_t(m->vertexCount) * 32;
    size_t iAt = vAt + vBytes, iBytes = size_t(m->indexCount) * (m->index32 ? 4 : 2);
    if (!m->vertexCount || !m->indexCount || f.size() < iAt + iBytes) { log("e360: loadModel: %s is truncated or empty", relative); return nullptr; }

    std::vector<float> verts(size_t(m->vertexCount) * 8);
    for (size_t i = 0; i < verts.size(); i++) verts[i] = loadLEFloat(&f[vAt + i * 4]);
    m->vertices = createVertexBuffer(verts.data(), unsigned(vBytes));
    if (m->index32) {
        std::vector<uint32_t> idx(m->indexCount);
        for (size_t i = 0; i < idx.size(); i++) idx[i] = loadLE32(&f[iAt + i * 4]);
        if (SUCCEEDED(device()->CreateIndexBuffer(unsigned(iBytes), D3DUSAGE_WRITEONLY, D3DFMT_INDEX32, D3DPOOL_MANAGED,
                                                  &m->indices, nullptr))) {
            void* p;
            if (SUCCEEDED(m->indices->Lock(0, unsigned(iBytes), &p, 0))) memcpy(p, idx.data(), iBytes), m->indices->Unlock();
        }
    } else {
        std::vector<uint16_t> idx(m->indexCount);
        for (size_t i = 0; i < idx.size(); i++) idx[i] = loadLE16(&f[iAt + i * 2]);
        m->indices = createIndexBuffer(idx.data(), m->indexCount);
    }
    if (!m->vertices || !m->indices) { log("e360: loadModel: %s: buffer creation failed", relative); return nullptr; }

    // Texture paths are relative to the model's folder.
    std::string folder = relative;
    size_t slash = folder.find_last_of("/\\");
    folder = slash == std::string::npos ? std::string() : folder.substr(0, slash + 1);
    for (unsigned i = 0; i < partCount; i++) {
        const uint8_t* p = &f[kModelHeader + size_t(i) * kPartBytes];
        ModelPart part;
        part.firstIndex = loadLE32(p), part.indexCount = loadLE32(p + 4);
        part.color = {loadLEFloat(p + 8), loadLEFloat(p + 12), loadLEFloat(p + 16), loadLEFloat(p + 20)};
        part.alphaTest = (loadLE32(p + 24) & 1) != 0;
        char name[65] = {};
        memcpy(name, p + 28, 64);
        if (part.firstIndex + part.indexCount > m->indexCount) { log("e360: loadModel: %s part %u out of range", relative, i); return nullptr; }
        if (name[0]) part.texture = loadTexture((folder + name).c_str());
        if (!part.texture) part.texture = whiteTexture();
        m->parts.push_back(part);
    }
    Model* raw = m.get();
    a->models[relative] = std::move(m);
    log("e360: model %s: %u vertices, %u triangles, %u parts", relative, raw->vertexCount, raw->indexCount / 3, partCount);
    return raw;
}

void setLight(const Light& light) {
    Light l = light;
    l.direction = normalize(l.direction);
    assets()->light = l;
}

IDirect3DVertexDeclaration9* modelVertexDeclaration() {
    Assets* a = assets();
    if (!a->modelDecl) {
        D3DVERTEXELEMENT9 elements[] = {
            {0, 0, D3DDECLTYPE_FLOAT3, 0, D3DDECLUSAGE_POSITION, 0},
            {0, 12, D3DDECLTYPE_FLOAT3, 0, D3DDECLUSAGE_NORMAL, 0},
            {0, 24, D3DDECLTYPE_FLOAT2, 0, D3DDECLUSAGE_TEXCOORD, 0},
            D3DDECL_END()};
        device()->CreateVertexDeclaration(elements, &a->modelDecl);
    }
    return a->modelDecl;
}

void drawModel(const Model* model, const Mat4& world, const Mat4& viewProj, Vec4 tint) {
    if (!model) return;
    Assets* a = assets();
    if (!a->modelShadersTried) {
        a->modelShadersTried = true;
        a->modelVS = vertexShader("e360_model");
        a->modelPS = pixelShader("e360_model");
        a->light.direction = normalize(a->light.direction);
    }
    IDirect3DVertexDeclaration9* decl = modelVertexDeclaration();
    if (!a->modelVS || !a->modelPS || !decl) return;
    IDirect3DDevice9* d = device();
    d->SetRenderState(D3DRS_ZENABLE, TRUE);
    d->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
    d->SetRenderState(D3DRS_CULLMODE, D3DCULL_CCW);
    d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    d->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
    d->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
    d->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_LINEAR);
    d->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_WRAP);
    d->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_WRAP);
    d->SetVertexDeclaration(decl);
    d->SetVertexShader(a->modelVS);
    d->SetPixelShader(a->modelPS);
    Mat4 wvp = world * viewProj;
    setVertexConstants(0, wvp.m, 4);
    setVertexConstants(4, world.m, 4);
    const Light& l = a->light;
    float lightConsts[12] = {l.direction.x, l.direction.y, l.direction.z, 0, l.color.x, l.color.y, l.color.z, 1,
                             l.ambient.x, l.ambient.y, l.ambient.z, 1};
    setPixelConstants(0, lightConsts, 3);
    d->SetStreamSource(0, model->vertices, 0, 32);
    d->SetIndices(model->indices);
    for (const ModelPart& part : model->parts) {
        float material[4] = {part.color.x * tint.x, part.color.y * tint.y, part.color.z * tint.z, part.alphaTest ? 0.5f : 0.0f};
        setPixelConstants(3, material, 1);
        d->SetTexture(0, part.texture);
        d->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, model->vertexCount, part.firstIndex, part.indexCount / 3);
    }
}

namespace detail {
void assetsShutdown() {
    Assets* a = assets();
    for (auto& m : a->models) {
        if (m.second->vertices) m.second->vertices->Release();
        if (m.second->indices) m.second->indices->Release();
    }
    a->models.clear();
    for (auto& t : a->info) t.first->Release();
    a->info.clear();
    a->textureCache.clear();
    if (a->white) a->white->Release(), a->white = nullptr;
    if (a->modelDecl) a->modelDecl->Release(), a->modelDecl = nullptr;
}
}  // namespace detail

}  // namespace e360
