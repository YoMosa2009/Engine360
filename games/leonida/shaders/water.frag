// M61 realistic tropical Atlantic / Biscayne Bay water shader (GLSL twin of water.ps.hlsl, xost-clean).
#version 450
layout(location = 0) in vec3 vN;
layout(location = 1) in vec2 vUV;
layout(location = 2) in vec3 vWP;
layout(location = 0) uniform vec4 LightDir;
layout(location = 1) uniform vec4 LightCol;
layout(location = 2) uniform vec4 Ambient;
layout(location = 3) uniform vec4 Tint;
layout(location = 4) uniform vec4 EyeFog;
layout(location = 5) uniform vec4 FogHorizon;
layout(location = 12) uniform vec4 WaterParam;
layout(location = 0) out vec4 fragColor;

void main() {
    float t = dot(WaterParam, vec4(0.0, 0.0, 1.0, 0.0));
    float wx = dot(vWP, vec3(1.0, 0.0, 0.0));
    float wz = dot(vWP, vec3(0.0, 0.0, 1.0));
    vec3 toEye = EyeFog.xyz - vWP;
    float dist = max(length(toEye), 0.001);
    float invDist = 1.0 / dist;
    vec3 V = toEye * invDist;

    float midFade  = 1.0 / (1.0 + dist * 0.0022);
    float fineFade = 1.0 / (1.0 + dist * 0.010);

    float p1 = wx * 0.048 + wz * 0.031 + t * 0.45;
    float p2 = wx * -0.038 + wz * 0.064 - t * 0.38;
    float p3 = wx * 0.14 - wz * 0.11 + t * 0.85;
    float p4 = wx * -0.26 - wz * 0.22 + t * 1.15;
    float p5 = wx * 0.62 + wz * -0.49 - t * 1.50;

    float d1 = cos(p1) * 0.085;
    float d2 = cos(p2) * 0.072;
    float d3 = cos(p3) * (0.080 * midFade);
    float d4 = cos(p4) * (0.060 * midFade);
    float d5 = cos(p5) * (0.040 * fineFade);

    float gx = d1 * 0.84 - d2 * 0.51 + d3 * 0.80 - d4 * 0.76 + d5 * 0.78;
    float gz = d1 * 0.54 + d2 * 0.86 - d3 * 0.60 - d4 * 0.65 - d5 * 0.63;
    vec3 N = normalize(vec3(0.0 - gx, 1.0, 0.0 - gz));

    float ndv = clamp(dot(N, V), 0.0, 1.0);
    float f1 = 1.0 - ndv;
    float f2 = f1 * f1;
    float fresnel = clamp(0.02 + 0.86 * (f2 * f2 * f1), 0.0, 1.0);

    vec3 R = normalize(N * (2.0 * dot(N, V)) - V);
    float ry = clamp(dot(R, vec3(0.0, 1.0, 0.0)), 0.0, 1.0);
    vec3 skyZenith = vec3(0.012, 0.048, 0.155);
    vec3 skyMid    = vec3(0.042, 0.115, 0.245);
    vec3 skyHoriz  = vec3(0.155, 0.245, 0.355);
    vec3 reflSky = mix(mix(skyHoriz, skyMid, clamp(ry * 2.8, 0.0, 1.0)), skyZenith, clamp((ry - 0.25) * 1.35, 0.0, 1.0));
    float rSun = clamp(dot(R, LightDir.xyz), 0.0, 1.0);
    float rSun2 = rSun * rSun;
    float rSun4 = rSun2 * rSun2;
    reflSky += vec3(0.32, 0.22, 0.11) * (rSun4 * (1.0 - ry * 0.65));

    float waveCrest = clamp((sin(p1) + sin(p2)) * 0.25 + 0.5, 0.0, 1.0);
    vec3 deepCol = vec3(0.004, 0.020, 0.038);
    vec3 shallowScatter = vec3(0.010, 0.056, 0.072);
    float sss = clamp((0.0 - dot(V, LightDir.xyz)) * 0.5 + 0.5, 0.0, 1.0) * waveCrest * (1.0 - ndv * 0.45);
    vec3 bodyCol = deepCol + shallowScatter * (0.22 + 0.48 * sss) * (Ambient.rgb * 1.1 + LightCol.rgb * 0.16);

    vec3 H = normalize(LightDir.xyz + V);
    float nh = clamp(dot(N, H), 0.0, 1.0);
    float nh2 = nh * nh;
    float nh4 = nh2 * nh2;
    float nh8 = nh4 * nh4;
    float nh16 = nh8 * nh8;
    float nh32 = nh16 * nh16;
    float nh128 = (nh32 * nh32) * (nh32 * nh32);
    float sunUp = clamp(dot(LightDir.xyz, vec3(0.0, 1.0, 0.0)) * 3.0, 0.0, 1.0);
    vec3 sunSpec = LightCol.rgb * (nh128 * 3.2 + nh32 * 0.26) * sunUp;

    vec3 linCol = mix(bodyCol, reflSky, fresnel) + sunSpec;

    vec3 x = linCol * 0.56;
    vec3 toned = clamp((x * (x * 2.51 + 0.03)) / (x * (x * 2.43 + 0.59) + 0.14), 0.0, 1.0);
    float lum = dot(toned, vec3(0.299, 0.587, 0.114));
    vec3 graded = sqrt(clamp(mix(vec3(lum), toned, 1.06), 0.0, 1.0));

    float fogDist = max(dist - dot(FogHorizon, vec4(0.0, 0.0, 0.0, 1.0)), 0.0) * dot(EyeFog, vec4(0.0, 0.0, 0.0, 1.0));
    float fogAmt = clamp(fogDist / (1.0 + fogDist), 0.0, 0.72);
    vec3 rayDir = (vWP - EyeFog.xyz) * invDist;
    float sa = clamp(dot(rayDir, LightDir.xyz), 0.0, 1.0);
    float sa2 = sa * sa;
    vec3 fogCol = FogHorizon.rgb + vec3(0.24, 0.18, 0.10) * (sa2 * sa2);
    fragColor = vec4(mix(graded, fogCol, fogAmt), 0.96);
}
