// Engine360 Direct3D 11 backend: D3DCompile stand-in. Finds the precompiled shader whose "@shader:<name>.<vs|ps>;" tag
// appears in the HLSL the engine passes, and returns a blob holding a pointer to its D3D11ShaderEntry.
#include <d3dcompiler.h>
#include <string.h>
#include <string>
#include "d3d11_shader_entry.h"
#include "shader_bundle.inc"  // generated per game into its build directory

namespace {
struct Blob final : ID3DBlob {
    const D3D11ShaderEntry* entry;
    explicit Blob(const D3D11ShaderEntry* e) : entry(e) {}
    LPVOID GetBufferPointer() override { return &entry; }
    SIZE_T GetBufferSize() override { return sizeof entry; }
    ULONG Release() override { delete this; return 0; }
};
struct ErrorBlob final : ID3DBlob {
    std::string text;
    LPVOID GetBufferPointer() override { return (void*)text.c_str(); }
    SIZE_T GetBufferSize() override { return text.size() + 1; }
    ULONG Release() override { delete this; return 0; }
};
}  // namespace

extern "C" HRESULT E360D3D11Compile(LPCVOID src, SIZE_T len, LPCSTR, const void*, void*, LPCSTR, LPCSTR profile, UINT, UINT,
                                    void** code, void** errors) {
    std::string hlsl((const char*)src, len);
    bool vertex = profile && profile[0] == 'v';
    for (unsigned i = 0; i < kD3D11ShaderCount; i++) {
        const D3D11ShaderEntry& s = kD3D11Shaders[i];
        if (s.vertex != vertex || hlsl.find(s.match) == std::string::npos) continue;
        *code = static_cast<ID3DBlob*>(new Blob(&s));
        if (errors) *errors = nullptr;
        return S_OK;
    }
    ErrorBlob* e = new ErrorBlob();
    e->text = "no precompiled D3D11 shader for this source (rebuild shaders): " + hlsl.substr(0, 120);
    if (errors) *errors = static_cast<ID3DBlob*>(e);
    else e->Release();
    return E_FAIL;
}
