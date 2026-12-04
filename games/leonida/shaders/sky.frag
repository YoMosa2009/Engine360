// GLSL twin of sky.ps.hlsl (M61 Vice City coastal sky dome + perspective cumulus wisps + Mie sun glow, Xenos xost-clean).
#version 450
layout(location = 0) in vec2 vUV;
layout(location = 1) in vec3 vRay;
layout(location = 0) uniform vec4 LightDir;
layout(location = 1) uniform vec4 LightCol;
layout(location = 2) uniform vec4 SkyZenith;
layout(location = 3) uniform vec4 SkyHorizon;
layout(location = 0) out vec4 outColor;

#define HASH21(OUT, P, S) \
    vec2 hq##S = fract((P) * vec2(123.34, 456.21)); \
    vec2 hr##S = hq##S + vec2(dot(hq##S, hq##S + vec2(45.32))); \
    float OUT = fract(hr##S.x * hr##S.y);

#define VNOISE(OUT, P, S) \
    vec2 np##S = (P); \
    vec2 ni##S = floor(np##S); \
    vec2 nf##S = np##S - ni##S; \
    vec2 nu##S = nf##S * nf##S * (vec2(3.0) - nf##S * 2.0); \
    HASH21(na##S, ni##S, a##S) \
    HASH21(nb##S, ni##S + vec2(1.0, 0.0), b##S) \
    HASH21(nc##S, ni##S + vec2(0.0, 1.0), c##S) \
    HASH21(nd##S, ni##S + vec2(1.0, 1.0), d##S) \
    float OUT = mix(mix(na##S, nb##S, nu##S.x), mix(nc##S, nd##S, nu##S.x), nu##S.y);

void main() {
    vec3 d = normalize(vRay);
    float up = clamp(d.y, 0.0, 1.0);
    float t1 = sqrt(up);
    vec3 sky0 = mix(SkyHorizon.rgb, SkyZenith.rgb, clamp(t1 * 1.12, 0.0, 1.0));
    float hz = 1.0 - up;
    float hz2 = hz * hz;
    float hz4 = hz2 * hz2;
    float sunDot = clamp(dot(d, LightDir.xyz), 0.0, 1.0);
    float sd2 = sunDot * sunDot;
    float sd4 = sd2 * sd2;
    float sd8 = sd4 * sd4;
    float sd16 = sd8 * sd8;
    float sd64 = (sd16 * sd16) * (sd16 * sd16);
    vec3 warmHz = mix(vec3(0.76, 0.86, 0.95), vec3(0.96, 0.87, 0.74), sd2 * 0.65);
    vec3 sky1 = mix(sky0, warmHz, hz4 * 0.48);

    // Subtle perspective-projected Vice City tropical clouds (high altitude, fade cleanly into horizon haze)
    float cDen = 1.0 / (up + 0.16);
    vec2 cuv = vec2(d.x * cDen, d.z * cDen) * 1.15;
    VNOISE(cn0, cuv, C0)
    VNOISE(cn1, cuv * 2.35 + vec2(3.7, 1.9), C1)
    VNOISE(cn2, cuv * 5.10 + vec2(1.3, 6.4), C2)
    float cf = cn0 * 0.56 + cn1 * 0.30 + cn2 * 0.14;
    float cBand = clamp((up - 0.03) * 5.0, 0.0, 1.0) * clamp(1.0 - hz4 * 0.85, 0.0, 1.0);
    float cMask = clamp((cf - 0.53) * 3.1, 0.0, 1.0) * cBand;
    vec3 cShade = mix(vec3(0.74, 0.81, 0.90), vec3(1.00, 0.96, 0.90), clamp(cn1 * 0.75 + sd2 * 0.45, 0.0, 1.0));
    vec3 skyC = mix(sky1, cShade, cMask * 0.62);

    float below = clamp((0.0 - d.y) * 6.0, 0.0, 1.0);
    vec3 sky2 = mix(skyC, vec3(0.42, 0.48, 0.54), below);
    vec3 sky3 = sky2 + vec3(1.0, 0.90, 0.72) * (sd4 * 0.14 + sd16 * 0.24 + sd64 * 0.85);
    float h = fract(sin(dot(vUV, vec2(12.9898, 78.233))) * 43758.5453);
    vec3 skyOut = clamp(sky3 + vec3((h - 0.5) * (1.5 / 255.0)), 0.0, 1.0);
    outColor = vec4(skyOut, 1.0);
}
