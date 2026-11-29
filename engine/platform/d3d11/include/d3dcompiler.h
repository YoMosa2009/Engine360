// Engine360 Direct3D 11 backend: shaders are precompiled at build time (tools/build_shaders.py --platform d3d11);
// "D3DCompile" (E360D3D11Compile in d3d11_compile.cpp) returns a blob naming the precompiled shader.
#pragma once
#include "../../xbox360/include/d3dcompiler.h"
extern "C" HRESULT E360D3D11Compile(LPCVOID src, SIZE_T len, LPCSTR name, const void* defines, void* include, LPCSTR entry,
                                    LPCSTR profile, UINT flags1, UINT flags2, void** code, void** errors);
