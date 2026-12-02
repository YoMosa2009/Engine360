// M42 compact batch vertex shader for atlas batches (GLSL twin of batch_atlas.vs.hlsl).
// Same 16-byte vertex as batch.vert; inNormal.w carries the atlas slot (UBYTE4N byte 3) and is passed in vN.w.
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
    gl_Position = vec4(wp, 1.0) * ViewProj;
    vN = vec4(inNormal.xyz * 2.0 - 1.0, inNormal.w);
    vUV = inUV * BatchCenter.w;
    vWP = wp;
}
