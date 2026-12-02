// GLSL twin of shadow_lit.vs.hlsl (Xenos xost-clean).
#version 450
layout(location = 0) in vec3 inPos;
layout(location = 10) in vec3 inNormal;
layout(location = 2) in vec2 inUV;
layout(location = 0) uniform mat4 WorldLightVP;
layout(location = 0) out vec3 vUVZ;
void main() {
    vec4 cp = vec4(inPos, 1.0) * WorldLightVP;
    gl_Position = cp;
    vUVZ = vec3(inUV, cp.z + inNormal.x * 0.0);
}
