// Engine360 Xbox 360 backend: games compile HLSL through D3DCompile (e360::loadVertexShader/loadPixelShader); here that
// finds the matching precompiled Xenos shader (tools/build_shaders.py --platform xbox360) and returns a blob naming it.
// Origin: Fortnite360 engine/xbox360/shaders.cpp (game-specific material/post variant selection removed).
#include <d3dcompiler.h>
#include <cstring>
#include <string>
#include "xenon_shaders.h"
#include "xsdk/log.h"
#include "shader_bundle.inc"  // generated per game into its build/xbox360 directory

namespace {
struct Blob final : ID3DBlob {
    XenonShader* shader;
    explicit Blob(XenonShader* s) : shader(s) {}
    LPVOID GetBufferPointer() override { return &shader; }
    SIZE_T GetBufferSize() override { return sizeof shader; }
    ULONG Release() override {
        delete this;
        return 0;
    }
};
struct ErrorBlob final : ID3DBlob {
    std::string text;
    LPVOID GetBufferPointer() override { return (void*)text.c_str(); }
    SIZE_T GetBufferSize() override { return text.size() + 1; }
    ULONG Release() override {
        delete this;
        return 0;
    }
};

XenonShader* load(const XenonShaderSource& s) {
    static std::map<const XenonShaderSource*, XenonShader*> loaded;
    auto it = loaded.find(&s);
    if (it != loaded.end()) return it->second;
    static bool versionLogged = false;
    if (!versionLogged) {
        xsdk_log_write("shaders: native xost %s (compiler sampler mapping)", kXenonCompilerVersion);
        versionLogged = true;
    }
    XenonShader* x = new XenonShader();
    x->src = &s;
    for(int i=0;i<s.literalCount;i++)if(s.literals[i].reg<256)x->literalMask[s.literals[i].reg]=true;
    if (xsdk_shader_load(&x->base, s.words, s.bytes) < 0) {
        xsdk_log_write("shaders: loading %s failed", s.name);
        delete x;
        return nullptr;
    }
    for (int i = 0; i < s.slotCount; i++) {
        x->samplers.push_back(s.slots[i]);
        if (s.slots[i].stage != s.slots[i].fetch)
            xsdk_log_write("shaders: %s D3D sampler %u -> GPU fetch %u", s.name, s.slots[i].stage, s.slots[i].fetch);
    }
    loaded[&s] = x;
    return x;
}
}  // namespace

extern "C" HRESULT XenonD3DCompile(LPCVOID src, SIZE_T len, LPCSTR, const void*, void*, LPCSTR, LPCSTR profile, UINT, UINT,
                                   void** code, void** errors) {
    std::string hlsl((const char*)src, len);
    bool vertex = profile && profile[0] == 'v';
    for (const XenonShaderSource& s : kShaderSources) {
        if (s.vertex != vertex || hlsl.find(s.match) == std::string::npos) continue;
        XenonShader* x = load(s);
        if (!x) break;
        *code = static_cast<ID3DBlob*>(new Blob(x));
        return S_OK;
    }
    ErrorBlob* e = new ErrorBlob();
    e->text = std::string("no 360 shader for this ") + (profile ? profile : "?") + " source: " + hlsl.substr(0, 160);
    xsdk_log_write("%s", e->text.c_str());
    if (errors) *errors = static_cast<ID3DBlob*>(e);
    else e->Release();
    return E_FAIL;
}

const XsdkShader* xenonVertexShaderFor(XenonShader* vs, const XsdkVertexElement* el, uint32_t count, const uint32_t strides[4]) {
    std::vector<uint32_t> key;
    for (uint32_t i = 0; i < count; i++) key.insert(key.end(), {el[i].usage, el[i].usage_index, el[i].format, el[i].stream, el[i].offset_bytes});
    key.insert(key.end(), strides, strides + 4);
    auto it = vs->layouts.find(key);
    if (it != vs->layouts.end()) return it->second;
    XsdkShader* copy = new XsdkShader();
    if (xsdk_shader_load(copy, vs->src->words, vs->src->bytes) < 0 ||
        xsdk_shader_set_vertex_layout(copy, el, count, strides) < 0) {
        xsdk_log_write("shaders: vertex layout for %s failed (%u elements)", vs->src->name, count);
        delete copy;
        vs->layouts[key] = nullptr;
        return nullptr;
    }
    vs->layouts[key] = copy;
    return copy;
}

XenonShader* xenonClearShader(bool vertex) {
    for (const XenonShaderSource& s : kShaderSources)
        if (s.vertex == vertex && !strcmp(s.match, "(360 internal: Clear)")) return load(s);
    return nullptr;
}
