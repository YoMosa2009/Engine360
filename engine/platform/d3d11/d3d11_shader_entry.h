// Engine360 Direct3D 11 backend: one precompiled shader from the game's bundle (tools/build_shaders.py --platform d3d11).
#pragma once
struct D3D11ShaderEntry {
    const char* name;
    bool vertex;
    const char* match;              // "@shader:<name>.vs;" tag found in the game's HLSL source
    const unsigned char* code;      // SM 4.0 bytecode
    unsigned size;
    unsigned char texToStage[16];   // texture slot t -> D3D9 sampler stage (255: unused)
    const char* linkage;            // VS outputs / PS inputs by register, e.g. "TEXCOORD0 TEXCOORD1" (no SV_Position)
};
