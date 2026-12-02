// GLSL twin of sky.ps.hlsl (Xenos xost-clean).
#version 450
layout(location = 0) in vec2 vUV;
layout(location = 1) in vec3 vRay;
layout(location = 0) uniform vec4 LightDir;
layout(location = 1) uniform vec4 LightCol;
layout(location = 2) uniform vec4 SkyZenith;
layout(location = 3) uniform vec4 SkyHorizon;
layout(location = 0) out vec4 outColor;
void main() {
    vec3 d = normalize(vRay);
    float up = clamp(d.y, 0.0, 1.0);
    float t1 = sqrt(up);
    vec3 sky0 = mix(SkyHorizon.rgb, SkyZenith.rgb, clamp(t1 * 1.08, 0.0, 1.0));
    float hz = 1.0 - up;
    float hz2 = hz * hz;
    float hz4 = hz2 * hz2;
    vec3 sky1 = mix(sky0, vec3(0.76, 0.84, 0.92), hz4 * 0.42);
    float below = clamp((0.0 - d.y) * 6.0, 0.0, 1.0);
    vec3 sky2 = mix(sky1, vec3(0.46, 0.50, 0.55), below);
    float sunDot = clamp(dot(d, LightDir.xyz), 0.0, 1.0);
    float sd2 = sunDot * sunDot;
    float sd4 = sd2 * sd2;
    float sd8 = sd4 * sd4;
    float sd16 = sd8 * sd8;
    float sd64 = (sd16 * sd16) * (sd16 * sd16);
    vec3 sky3 = sky2 + LightCol.rgb * (sd8 * 0.22 + sd64 * 0.65);
    float h = fract(sin(dot(vUV, vec2(12.9898, 78.233))) * 43758.5453);
    vec3 skyOut = clamp(sky3 + vec3((h - 0.5) * (1.5 / 255.0)), 0.0, 1.0);
    outColor = vec4(skyOut, 1.0);
}
