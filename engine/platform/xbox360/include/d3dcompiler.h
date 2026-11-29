// Engine360 Xbox 360 backend (origin: Fortnite360, see docs/PROVENANCE.md): shaders are compiled offline (GLSL -> SPIR-V -> xost) and looked up by their HLSL source,
// so "D3DCompile" returns a blob naming the precompiled 360 shader (xbox360/shaders.cpp).
#pragma once
#include <windows.h>

struct ID3DBlob {
    virtual LPVOID GetBufferPointer() = 0;
    virtual SIZE_T GetBufferSize() = 0;
    virtual ULONG Release() = 0;
    virtual ~ID3DBlob() {}
};
struct ID3DInclude;
typedef struct { LPCSTR Name, Definition; } D3D_SHADER_MACRO;
#define D3DCOMPILE_OPTIMIZATION_LEVEL3 (1 << 15)
