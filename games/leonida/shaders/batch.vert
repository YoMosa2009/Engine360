// Compact 16-byte world-space batch vertex shader (GLSL twin of batch.vs.hlsl).
// Input locations follow D3D9 usage: 0 POSITION (SHORT4N), 10 NORMAL (UBYTE4N), 2 TEXCOORD0 (SHORT2N).
// M42: NORMAL.w = baked vertex AO (1.0 = none), passed through in vN.w.
#version 450
layout(location = 0) in vec4 inPos;
layout(location = 10) in vec4 inNormal;
layout(location = 2) in vec2 inUV;
layout(location = 0) uniform mat4 ViewProj;
layout(location = 4) uniform vec4 BatchCenter;
layout(location = 5) uniform vec4 BatchHalfExt;
layout(location = 0) out vec4 vN;
layout(location = 1) out vec2 vUV;
layout(location = 2) out vec3 vWP;
void main() {
    vec3 wp = BatchCenter.xyz + inPos.xyz * BatchHalfExt.xyz;
    vec4 clip = vec4(wp, 1.0) * ViewProj;
    float cz = min(clip.z + BatchHalfExt.w * clip.w, clip.w * 0.99999);
    gl_Position = vec4(clip.x, clip.y, cz, clip.w);
    vN = vec4(inNormal.xyz * 2.0 - 1.0, inNormal.w);
    vUV = inUV * BatchCenter.w;
    vWP = wp;
}
