// M61 compact batch vertex shader for atlas batches (GLSL twin of batch_atlas.vs.hlsl).
// Same 16-byte vertex as batch.vert; inNormal.w = atlas slot, inPos.w = baked vertex AO (0 = fallback 1.0).
#version 450
layout(location = 0) in vec4 inPos;
layout(location = 10) in vec4 inNormal;
layout(location = 2) in vec2 inUV;
layout(location = 0) uniform mat4 ViewProj;
layout(location = 4) uniform vec4 BatchCenter;
layout(location = 5) uniform vec4 BatchHalfExt;
layout(location = 0) out vec4 vN;
layout(location = 1) out vec2 vUV;
layout(location = 2) out vec4 vWP;
void main() {
    vec3 wp = BatchCenter.xyz + inPos.xyz * BatchHalfExt.xyz;
    float vao = mix(1.0, clamp(inPos.w, 0.0, 1.0), step(0.05, inPos.w));
    vec4 clip = vec4(wp, 1.0) * ViewProj;
    float cz = min(clip.z + BatchHalfExt.w * clip.w, clip.w * 0.99999);
    gl_Position = vec4(clip.x, clip.y, cz, clip.w);
    vN = vec4(inNormal.xyz * 2.0 - 1.0, inNormal.w);
    vUV = inUV * BatchCenter.w;
    vWP = vec4(wp, vao);
}
