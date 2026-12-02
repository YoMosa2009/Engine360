// GLSL twin of shadow_cutout.ps.hlsl. M41c xost-clean: the interpolator's .z is read through a unit-axis dot
// (folded to a swizzle) because a bare CompositeExtract after the kill block is unhandled by xost v1.
#version 450
layout(location = 0) in vec3 vUVZ;
layout(binding = 0) uniform sampler2D Albedo;
layout(location = 0) out vec4 outColor;
void main() {
    vec4 tex = texture(Albedo, vUVZ.xy);
    if (tex.a < 0.42) discard;
    float z = clamp(dot(vUVZ, vec3(0.0, 0.0, 1.0)), 0.0, 0.9999);
    float zs = z * 255.0;
    float hi = floor(zs);
    float lo = zs - hi;
    outColor = vec4(hi * (1.0 / 255.0), lo, z, 1.0);
}
