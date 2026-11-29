// Engine360 Xbox 360 backend: precompiled shaders (shaders.cpp) for the D3D9 layer (d3d9.cpp).
#pragma once
#include <stdint.h>
#include <map>
#include <vector>
#include "xsdk/shader.h"

struct XenonLiteral {
    uint32_t reg;
    float v[4];
};
struct XenonSampler {
    uint8_t stage;  // the engine's D3D9 binding
    uint8_t fetch;  // native xost may compact it to a different GPU fetch slot
};
struct XenonShaderSource {
    const char* name;
    bool vertex;
    const char* match;  // a piece of the engine's HLSL source this shader replaces
    const uint32_t* words;
    uint32_t bytes;
    const XenonSampler* slots;
    uint8_t slotCount;
    const XenonLiteral* literals;  // xost's pooled literal constants, set with the shader
    uint8_t literalCount;
};
struct XenonShader {
    const XenonShaderSource* src = nullptr;
    bool literalMask[256]{};
    XsdkShader base{};  // pixel shaders, and vertex shaders' unpatched copy
    std::vector<XenonSampler> samplers;
    std::map<std::vector<uint32_t>, XsdkShader*> layouts;  // vertex shaders: one patched copy per vertex layout
};

// The vertex shader patched for this layout (stream strides of 0 read the same element for every vertex).
const XsdkShader* xenonVertexShaderFor(XenonShader* vs, const XsdkVertexElement* elements, uint32_t count, const uint32_t strides[4]);
XenonShader* xenonClearShader(bool vertex);

