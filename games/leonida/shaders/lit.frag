// GLSL twin of lit.ps.hlsl (M61 true linear sRGB character/vehicle + animated Fresnel ocean water shader).
// Xenos xost-clean: token-pasting macros (no OpFunctionCall), single-assign locals, scalar literal clamp/step bounds.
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
layout(location = 6) uniform vec4 ShNear0;
layout(location = 7) uniform vec4 ShNear1;
layout(location = 8) uniform vec4 ShNear2;
layout(location = 12) uniform vec4 CharParams;
layout(binding = 0) uniform sampler2D Albedo;
layout(binding = 1) uniform sampler2D ShadowMap;
layout(location = 0) out vec4 outColor;

#define SH_TAP(UU, VV, CZ) step((CZ), dot(texture(ShadowMap, vec2((UU), (VV))).rg, vec2(1.0, 1.0 / 255.0)))
#define TENT9(OUT, UV, CZ, LOU, HIU, S) \
    vec2 st##S = (UV) * vec2(1280.0, 720.0); \
    vec2 bs##S = floor(st##S); \
    vec2 fr##S = st##S - bs##S; \
    vec2 w0##S = (vec2(1.0) - fr##S) * 0.5; \
    vec2 w2##S = fr##S * 0.5; \
    float ua##S = clamp((bs##S.x - 0.5) * (1.0 / 1280.0), LOU, HIU); \
    float ub##S = clamp((bs##S.x + 0.5) * (1.0 / 1280.0), LOU, HIU); \
    float uc##S = clamp((bs##S.x + 1.5) * (1.0 / 1280.0), LOU, HIU); \
    float va##S = clamp((bs##S.y - 0.5) * (1.0 / 720.0), 0.001, 0.999); \
    float vb##S = clamp((bs##S.y + 0.5) * (1.0 / 720.0), 0.001, 0.999); \
    float vc##S = clamp((bs##S.y + 1.5) * (1.0 / 720.0), 0.001, 0.999); \
    float ra##S = SH_TAP(ua##S, va##S, CZ) * w0##S.x + SH_TAP(ub##S, va##S, CZ) * 0.5 + SH_TAP(uc##S, va##S, CZ) * w2##S.x; \
    float rb##S = SH_TAP(ua##S, vb##S, CZ) * w0##S.x + SH_TAP(ub##S, vb##S, CZ) * 0.5 + SH_TAP(uc##S, vb##S, CZ) * w2##S.x; \
    float rc##S = SH_TAP(ua##S, vc##S, CZ) * w0##S.x + SH_TAP(ub##S, vc##S, CZ) * 0.5 + SH_TAP(uc##S, vc##S, CZ) * w2##S.x; \
    float OUT = ra##S * w0##S.y + rb##S * 0.5 + rc##S * w2##S.y;

void main() {
    float isWater = step(CharParams.y, -0.5);
    float wt = CharParams.z;
    float w1 = sin(vWP.x * 0.19 + vWP.z * 0.13 + wt * 1.1) * 0.055 + cos(vWP.x * 0.41 - vWP.z * 0.31 - wt * 1.6) * 0.035;
    float w2 = cos(vWP.x * 0.23 - vWP.z * 0.17 + wt * 0.9) * 0.055 + sin(vWP.x * 0.53 + vWP.z * 0.47 + wt * 2.1) * 0.030;
    float w3 = sin(vWP.x * 1.15 - vWP.z * 0.85 + wt * 2.6) * 0.020;
    vec3 nWater = normalize(vec3(w1 + w3, 1.0, w2 - w3));
    vec3 nrm = normalize(mix(normalize(vN), nWater, isWater));

    vec4 tex = texture(Albedo, vUV);
    vec3 albedo = tex.rgb * Tint.rgb;
    vec3 albLin = albedo * albedo;

    float isChar = step(0.05, CharParams.y);
    vec3 wpB = vWP + nrm * mix(0.035, 0.14, isChar) + LightDir.xyz * (0.12 * isChar);
    vec4 p4 = vec4(wpB, 1.0);
    float u0 = dot(p4, ShNear0);
    float v0 = dot(p4, ShNear1);
    float z0 = dot(p4, ShNear2) - mix(0.0020, 0.0042, isChar);
    float box0 = max(abs(u0 - 0.5), abs(v0 - 0.5));
    TENT9(shNear, vec2(u0 * 0.5, v0), z0, 0.001, 0.498, NR)
    float inNear = step(box0, 0.465) * step(0.00001, z0) * step(z0, 0.998) * step(0.0001, CharParams.w) * (1.0 - isWater);
    float sh = mix(1.0, shNear, inNear);
    float shadowFactor = mix(mix(0.18, 0.34, isChar), 1.0, sh);

    vec3 groundBounce = Ambient.rgb * vec3(1.12, 0.86, 0.62);
    vec3 hemiAmb = mix(groundBounce, Ambient.rgb, nrm.y * 0.5 + 0.5);

    float ndl = dot(nrm, LightDir.xyz);
    float wrapAmt = max(CharParams.x, 0.0);
    float diffStd = clamp(ndl * 0.92 + 0.08, 0.0, 1.0);
    float diffWrap = clamp((ndl + wrapAmt) / (1.0 + wrapAmt), 0.0, 1.0);
    float sssBand = clamp(1.0 - abs(ndl + 0.12) * 3.0, 0.0, 1.0) * wrapAmt;
    vec3 diffCol = LightCol.rgb * (mix(diffStd, diffWrap, wrapAmt) * shadowFactor) + vec3(0.24, 0.08, 0.04) * sssBand;

    vec3 toEye = EyeFog.xyz - vWP;
    float dist = max(length(toEye), 0.001);
    float invDist = 1.0 / dist;
    vec3 viewDir = toEye * invDist;
    vec3 halfDir = LightDir.xyz + viewDir;
    float invHalfLen = 1.0 / max(length(halfDir), 0.001);
    float nh = clamp(dot(nrm, halfDir * invHalfLen), 0.0, 1.0);
    float nh2 = nh * nh;
    float nh4 = nh2 * nh2;
    float nh8 = nh4 * nh4;
    float nh16 = nh8 * nh8;
    float nh32 = nh16 * nh16;
    float nh64 = nh32 * nh32;
    float isCar = step(0.35, Ambient.w) * (1.0 - isWater);
    float specTight = mix(nh32, nh64, isCar) * (LightDir.w * mix(0.55, 0.95, isCar)) * clamp(ndl + 0.1, 0.0, 1.0) * sh;
    float specBroad = mix(nh8 * max(CharParams.z * (1.0 - isWater), 0.0) * 0.55, nh16 * 0.16 * LightDir.w, isCar) * clamp(ndl + 0.25, 0.0, 1.0) * sh;

    float ndv = clamp(dot(nrm, viewDir), 0.0, 1.0);
    float f1 = 1.0 - ndv;
    float f2 = f1 * f1;
    float f5 = (f2 * f2) * f1;
    float fresBase = (f2 * f2) * (Ambient.w * 0.65) + (f2 * f1) * max(CharParams.y, 0.0) * 0.55;
    float fresCar = (0.03 + 0.34 * (f2 * f2)) * Ambient.w;
    float fresnel = mix(fresBase, fresCar, isCar);

    vec3 reflDir = nrm * (2.0 * dot(nrm, viewDir)) - viewDir;
    float ry = reflDir.y;
    vec3 skyDome = mix(vec3(0.18, 0.34, 0.58), vec3(0.03, 0.12, 0.40), clamp(ry * 1.4, 0.0, 1.0));
    float horizonLine = exp((0.0 - abs(ry - 0.05)) * 18.0) * (1.0 - isCar);
    vec3 horCol = vec3(0.22, 0.20, 0.17);
    vec3 envBase = mix(vec3(0.02, 0.03, 0.05), skyDome, clamp(ry * 2.2 + 0.45, 0.0, 1.0)) + horCol * horizonLine;
    float reflSun = clamp(dot(reflDir, LightDir.xyz), 0.0, 1.0);
    float rs2 = reflSun * reflSun;
    float rs4 = rs2 * rs2;
    float rs16 = (rs4 * rs4) * (rs4 * rs4);
    vec3 envRefl = envBase + LightCol.rgb * (rs16 * mix(0.55, 0.35, isCar) * sh);

    vec3 carAlb = albLin * mix(1.0, 0.86, isCar);
    vec3 specCol = mix(LightCol.rgb, vec3(1.85, 1.80, 1.72), isCar);
    vec3 litStd = carAlb * (hemiAmb + diffCol) + envRefl * fresnel + specCol * (specTight + specBroad);

    float wFres = clamp(0.05 + 0.92 * f5, 0.0, 1.0);
    vec3 waterDeep = mix(vec3(0.008, 0.065, 0.130), vec3(0.015, 0.140, 0.200), clamp(0.5 + w1 * 6.0, 0.0, 1.0));
    vec3 waterLit = mix(waterDeep * (hemiAmb + LightCol.rgb * clamp(ndl * 0.65 + 0.35, 0.0, 1.0)), envRefl * 0.85, wFres)
                  + LightCol.rgb * (nh64 * 2.2 + nh32 * 0.30);

    vec3 linCol = mix(litStd, waterLit, isWater);
    vec3 x = linCol * 0.56;
    vec3 toned = clamp((x * (x * 2.51 + vec3(0.03))) / (x * (x * 2.43 + vec3(0.59)) + vec3(0.14)), 0.0, 1.0);
    float lum = dot(toned, vec3(0.299, 0.587, 0.114));
    vec3 graded = sqrt(clamp(mix(vec3(lum), toned, 1.14), 0.0, 1.0));

    float fogDist = max(dist - FogHorizon.w, 0.0) * EyeFog.w;
    float fogAmt = clamp(fogDist / (1.0 + fogDist), 0.0, 0.72) * isWater;
    vec3 rayDir = (vWP - EyeFog.xyz) * invDist;
    float sunAlign = clamp(dot(rayDir, LightDir.xyz), 0.0, 1.0);
    float sa2 = sunAlign * sunAlign;
    float sa4 = sa2 * sa2;
    vec3 fogCol = FogHorizon.rgb + vec3(0.24, 0.18, 0.10) * sa4;
    vec3 finalCol = mix(graded, fogCol, fogAmt);
    outColor = vec4(finalCol, mix(tex.a * Tint.w, 0.96, isWater));
}
