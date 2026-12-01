// GLSL twin of batch.ps.hlsl (lit textured pixel shader).
#version 450
layout(location = 0) in vec3 vN;
layout(location = 1) in vec2 vUV;
layout(location = 0) uniform vec4 LightDir;
layout(location = 1) uniform vec4 LightCol;
layout(location = 2) uniform vec4 Ambient;
layout(location = 3) uniform vec4 Tint;
layout(binding = 0) uniform sampler2D Albedo;
layout(location = 0) out vec4 outColor;
void main() {
    float diffuse = clamp(dot(normalize(vN), LightDir.xyz), 0.0, 1.0);
    vec3 albedo = texture(Albedo, vUV).rgb * Tint.rgb;
    outColor = vec4(albedo * (Ambient.rgb + LightCol.rgb * diffuse), 1.0);
}
