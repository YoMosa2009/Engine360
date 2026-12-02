// GLSL twin of batch_cutout.ps.hlsl (M41b 9-tap continuous tent PCF shadow + smooth decal/cutout alpha).
// M41c Xenos xost-clean: helpers are token-pasting macros (no OpFunctionCall), masks are step() products.
#version 450
layout(location = 0) in vec4 vN;   // xyz normal, w baked vertex AO (M42)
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
layout(location = 9) uniform vec4 ShFar0;
layout(location = 10) uniform vec4 ShFar1;
layout(location = 11) uniform vec4 ShFar2;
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
    vec4 tex = texture(Albedo, vUV);
    vec3 nrm = normalize(vN.xyz);
    float tagV = dot(vN, vec4(0.0, 0.0, 0.0, 255.0));
    float tintIdx = floor(tagV * (1.0 / 16.0) + 0.03);
    float vao = clamp((tagV - tintIdx * 16.0) * (1.0 / 15.0), 0.0, 1.0);
    float tintHue = mix(0.015 + tintIdx * 0.013, 0.40 + (tintIdx - 11.0) * 0.04, step(10.5, tintIdx));
    vec3 tintRgb = clamp(abs(fract(vec3(tintHue) + vec3(0.0, 0.6666667, 0.3333333)) * 6.0 - 3.0) - 1.0, 0.0, 1.0);
    vec3 tintMul = mix(vec3(1.0), mix(vec3(1.0), tintRgb, 0.17), step(tintIdx, 14.5));
    if (tex.a < (0.42 * Tint.w)) discard;
    vec3 albedo = tex.rgb * Tint.rgb;

    vec3 wpB = vWP + nrm * 0.035;
    vec4 p4 = vec4(wpB, 1.0);
    float u0 = dot(p4, ShNear0);
    float v0 = dot(p4, ShNear1);
    float z0 = dot(p4, ShNear2) - 0.0022;
    float box0 = max(abs(u0 - 0.5), abs(v0 - 0.5));
    TENT9(shNear, vec2(u0 * 0.5, v0), z0, 0.001, 0.498, NR)

    vec3 wpF = vWP + nrm * 0.16;
    vec4 pf = vec4(wpF, 1.0);
    float u1 = dot(pf, ShFar0);
    float v1 = dot(pf, ShFar1);
    float z1 = dot(pf, ShFar2) - 0.0045;
    float box1 = max(abs(u1 - 0.5), abs(v1 - 0.5));
    TENT9(shFarRaw, vec2(0.5 + u1 * 0.5, v1), z1, 0.502, 0.999, FR)
    float shNearBlended = mix(shNear, shFarRaw, clamp((box0 - 0.38) * 11.76, 0.0, 1.0));
    float shFar = mix(shFarRaw, 1.0, clamp((box1 - 0.39) * 11.76, 0.0, 1.0));

    float inNear = step(box0, 0.465) * step(0.00001, z0) * step(z0, 0.998);
    float inFar  = step(box1, 0.475) * step(0.00001, z1) * step(z1, 0.998);
    float shCasc = mix(mix(1.0, shFar, inFar), shNearBlended, inNear);
    float shEn   = step(0.0001, Ambient.w);
    float sh     = mix(1.0, shCasc, shEn);

    vec3 groundBounce = Ambient.rgb * vec3(0.82, 0.75, 0.68);
    vec3 hemiAmb = mix(groundBounce, Ambient.rgb, nrm.y * 0.5 + 0.5) * vao;

    float ndl = dot(nrm, LightDir.xyz);
    float shadowFactor = mix(0.24, 1.0, sh);
    float diff = clamp(ndl * 0.78 + 0.22, 0.0, 1.0) * shadowFactor * mix(1.0, vao, 0.3);

    vec3 toEye = EyeFog.xyz - vWP;
    float dist = max(length(toEye), 0.001);

    vec3 lit = albedo * (hemiAmb + LightCol.rgb * diff);
    vec3 over = max(lit - 0.58, 0.0);
    vec3 toned = min(lit, vec3(0.58)) + (over / (over + 0.42)) * 0.42;
    vec3 punchyRaw = (toned - 0.38) * 1.10 + 0.38;
    vec3 punchy = mix(toned * 0.94, punchyRaw, clamp(toned * 4.5, 0.0, 1.0));
    float lum = dot(punchy, vec3(0.299, 0.587, 0.114));
    vec3 graded = clamp(mix(vec3(lum), punchy, 1.14), 0.0, 1.0);

    float fogDist = max(dist - FogHorizon.w, 0.0) * EyeFog.w;
    float fogAmt = clamp(fogDist / (1.0 + fogDist), 0.0, 0.82);
    vec3 rayDir = (vWP - EyeFog.xyz) * (1.0 / dist);
    float sunAlign = clamp(dot(rayDir, LightDir.xyz), 0.0, 1.0);
    float sa2 = sunAlign * sunAlign;
    float sa4 = sa2 * sa2;
    vec3 fogCol = FogHorizon.rgb + LightCol.rgb * (sa4 * 0.14);
    float isCut = step(0.5001, Tint.w);
    float outAlpha = mix(tex.a, clamp((tex.a - 0.38) * 4.0, 0.0, 1.0), isCut);
    outColor = vec4(mix(graded, fogCol, fogAmt), outAlpha);
}
