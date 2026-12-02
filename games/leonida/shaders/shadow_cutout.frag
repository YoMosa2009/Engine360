// GLSL twin of shadow_cutout.ps.hlsl (Xenos xost-clean).
#version 450
layout(location = 0) in vec3 vUVZ;
layout(binding = 0) uniform sampler2D Albedo;
layout(location = 0) out vec4 outColor;
void main() {
    float a = texture(Albedo, vUVZ.xy).a;
    if (a < 0.42) discard;
    float z = clamp(vUVZ.z, 0.0, 0.9999);
    float zs = z * 255.0;
    float hi = floor(zs);
    float lo = zs - hi;
    outColor = vec4(hi * (1.0 / 255.0), lo, z, 1.0);
}
