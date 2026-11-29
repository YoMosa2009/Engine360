// Engine360 built-in: GLSL twin of e360_model.ps.hlsl.
#version 450
layout(location = 0) in vec3 vN;
layout(location = 1) in vec2 vUV;
layout(location = 0) uniform vec4 LightDir;
layout(location = 1) uniform vec4 LightCol;
layout(location = 2) uniform vec4 Ambient;
layout(location = 3) uniform vec4 Material;
layout(binding = 0) uniform sampler2D BaseColor;
layout(location = 0) out vec4 outColor;
void main() {
    vec4 albedo = texture(BaseColor, vUV);
    if (albedo.a < Material.a) discard;
    float diffuse = clamp(dot(normalize(vN), LightDir.xyz), 0.0, 1.0);
    outColor = vec4(albedo.rgb * Material.rgb * (Ambient.rgb + LightCol.rgb * diffuse), 1.0);
}
