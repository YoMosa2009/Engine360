// GLSL twin of shadow_batch.vs.hlsl (Xenos xost-clean).
#version 450
layout(location = 0) in vec4 inPos;
layout(location = 10) in vec4 inNormal;
layout(location = 2) in vec2 inUV;
layout(location = 0) uniform mat4 LightViewProj;
layout(location = 4) uniform vec4 BatchCenter;
layout(location = 5) uniform vec4 BatchHalfExt;
layout(location = 0) out vec3 vUVZ;
void main() {
    vec3 wp = BatchCenter.xyz + inPos.xyz * BatchHalfExt.xyz;
    vec4 cp = vec4(wp, 1.0) * LightViewProj;
    gl_Position = cp;
    vUVZ = vec3(inUV * BatchCenter.w, cp.z + inNormal.w * 0.0);
}
