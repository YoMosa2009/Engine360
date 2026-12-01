// GLSL twin of lit.vs.hlsl (Xenos xost-clean).
#version 450
layout(location = 0) in vec3 inPos;
layout(location = 10) in vec3 inNormal;
layout(location = 2) in vec2 inUV;
layout(location = 0) uniform mat4 WorldViewProj;
layout(location = 4) uniform mat4 World;
layout(location = 0) out vec3 vN;
layout(location = 1) out vec2 vUV;
layout(location = 2) out vec3 vWP;
void main() {
    gl_Position = vec4(inPos, 1.0) * WorldViewProj;
    vN = (vec4(inNormal, 0.0) * World).xyz;
    vUV = inUV;
    vWP = (vec4(inPos, 1.0) * World).xyz;
}
