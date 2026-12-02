// GLSL twin of sky.vs.hlsl (Xenos xost-clean).
#version 450
layout(location = 0) in vec3 inPos;
layout(location = 2) in vec2 inUV;
layout(location = 0) uniform vec4 SkyBasisX;
layout(location = 1) uniform vec4 SkyBasisY;
layout(location = 2) uniform vec4 SkyBasisZ;
layout(location = 0) out vec2 vUV;
layout(location = 1) out vec3 vRay;
void main() {
    gl_Position = vec4(inPos.xy, 0.9999, 1.0);
    vUV = inUV;
    float sx = inUV.x * 2.0 - 1.0;
    float sy = 1.0 - inUV.y * 2.0;
    vRay = SkyBasisZ.xyz + SkyBasisX.xyz * sx + SkyBasisY.xyz * sy;
}
