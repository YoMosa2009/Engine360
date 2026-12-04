// GLSL twin of batch.ps.hlsl (M61 true linear sRGB Vice City lighting + glass sky reflection + normal & detail maps).
// Xenos xost-clean: token-pasting macros (no OpFunctionCall), single-assign locals, scalar literal clamp/step bounds, <=64 regs.
#version 450
layout(location = 0) in vec4 vN;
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
layout(binding = 2) uniform sampler2D NormalMap;  // M61: authentic tangent-space normal map (flat 1x1 when none)
layout(binding = 3) uniform sampler2D DetailMap;  // M61: authentic ground detail map
layout(location = 15) uniform vec4 DetailParams;  // M61: x = strength, y = 1/repeat metres, z = 1/fade metres
layout(location = 14) uniform vec4 NrmParams;     // M61: x = normal-map strength, y = green-channel sign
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
    vec3 nrm0 = normalize(vN.xyz);
    float tagV = dot(vN, vec4(0.0, 0.0, 0.0, 255.0));
    float tintIdx = floor(tagV * (1.0 / 16.0) + 0.03);
    float vao = clamp((tagV - tintIdx * 16.0) * (1.0 / 15.0), 0.0, 1.0);
    float tintHue = mix(0.06 + tintIdx * 0.008, 0.12 + (tintIdx - 11.0) * 0.02, step(10.5, tintIdx));
    vec3 tintRgb = clamp(abs(fract(vec3(tintHue) + vec3(0.0, 0.6666667, 0.3333333)) * 6.0 - 3.0) - 1.0, 0.0, 1.0);
    vec3 tintMul = mix(vec3(1.0), mix(vec3(1.0), tintRgb, 0.055), step(tintIdx, 14.5));
    vec3 albedo0 = texture(Albedo, vUV).rgb * Tint.rgb * tintMul;

    vec3 toEye = EyeFog.xyz - vWP;
    float dist = max(length(toEye), 0.001);
    float invDist = 1.0 / dist;

    float groundMask = clamp((nrm0.y - 0.75) * 4.0, 0.0, 1.0) * clamp(1.0 - dist * (1.0 / 76.0), 0.0, 1.0);
    float wallMask = clamp((0.65 - abs(nrm0.y)) * 2.5, 0.0, 1.0) * clamp(1.0 - dist * (1.0 / 54.0), 0.0, 1.0);
    float closeMask = clamp(1.0 - dist * (1.0 / 12.0), 0.0, 1.0);
    vec2 rp1 = vec2(vWP.x * 0.80 - vWP.z * 0.60, vWP.x * 0.60 + vWP.z * 0.80);
    vec2 wuv = vec2(vWP.x + vWP.z, vWP.y);
    VNOISE(vn0, vec2(vWP.x, vWP.z) * 2.3, N0)
    VNOISE(vn1, rp1 * 9.5, N1)
    VNOISE(vw0, wuv * 6.5, W0)
    float n0 = vn0 - 0.5;
    float n1 = vn1 - 0.5;
    float wn = (vw0 - 0.5) * 0.55;

    float grassMask = clamp((albedo0.g - albedo0.b * 1.12) * 5.0, 0.0, 1.0) * groundMask;
    float grain = (n0 * 0.24 + n1 * 0.36 * closeMask) * groundMask;
    float grassTuft = (n0 * 0.30 + n1 * 0.38 * closeMask) * grassMask;
    float wallGrain = wn * wallMask;
    vec3 albedoG = albedo0 * (1.0 + grain * 0.24 + grassTuft * 0.14 + wallGrain * 0.10);
    vec4 dtx1 = texture(DetailMap, vec2(vWP.x * DetailParams.y, vWP.z * DetailParams.y));
    vec3 albedo = mix(albedoG, albedoG * vec3(0.86, 1.04, 0.76), grassMask * 0.32) * (1.0 + (dtx1.y - 0.5) * (DetailParams.x * groundMask * (1.0 - grassMask)));
    vec3 albLin = albedo * albedo;
    float bumpGain = groundMask + grassMask * 0.35;
    vec3 nrmP = normalize(nrm0 + vec3(n1 * 0.10 * bumpGain + wallGrain * 0.06, wallGrain * 0.04, (n0 * 0.08 + n1 * 0.12 * closeMask) * bumpGain));

    vec3 dpx = dFdx(vWP);
    vec3 dpy = dFdy(vWP);
    vec2 dux = dFdx(vUV);
    vec2 duy = dFdy(vUV);
    vec3 dp2p = dpy.yzx * nrm0.zxy - dpy.zxy * nrm0.yzx;
    vec3 dp1p = nrm0.yzx * dpx.zxy - nrm0.zxy * dpx.yzx;
    vec3 tT = dp2p * dux.x + dp1p * duy.x;
    vec3 tB = dp2p * dux.y + dp1p * duy.y;
    float tInv = 1.0 / sqrt(max(max(dot(tT, tT), dot(tB, tB)), 1e-12));
    vec3 tn = texture(NormalMap, vUV).xyz * 2.0 - vec3(1.0);
    float nmFade = NrmParams.x * clamp(1.0 - dist * (1.0 / 70.0), 0.0, 1.0);
    vec3 nmW = (tT * tn.x + tB * (tn.y * NrmParams.y)) * tInv + nrm0 * tn.z;
    vec3 nrm = normalize(nrmP + (normalize(nmW) - nrm0) * nmFade);

    vec3 wpB = vWP + nrm * 0.035;
    vec4 p4 = vec4(wpB, 1.0);
    float u0 = dot(p4, ShNear0);
    float v0 = dot(p4, ShNear1);
    float z0 = dot(p4, ShNear2) - 0.0022;
    float box0 = max(abs(u0 - 0.5), abs(v0 - 0.5));
    TENT9(shNear, vec2(u0 * 0.5, v0), z0, 0.001, 0.498, NR)

    vec3 wpF = vWP + nrm * 0.25;
    vec4 pf = vec4(wpF, 1.0);
    float u1 = dot(pf, ShFar0);
    float v1 = dot(pf, ShFar1);
    float z1 = dot(pf, ShFar2) - 0.0055;
    float box1 = max(abs(u1 - 0.5), abs(v1 - 0.5));
    TENT9(shFarRaw, vec2(0.5 + u1 * 0.5, v1), z1, 0.502, 0.999, FR)
    float shNearBlended = mix(shNear, shFarRaw, clamp((box0 - 0.38) * 11.76, 0.0, 1.0));
    float shFar = mix(shFarRaw, 1.0, clamp((box1 - 0.39) * 11.76, 0.0, 1.0));

    float inNear = step(box0, 0.465) * step(0.00001, z0) * step(z0, 0.998);
    float inFar  = step(box1, 0.475) * step(0.00001, z1) * step(z1, 0.998);
    float shCasc = mix(mix(1.0, shFar, inFar), shNearBlended, inNear);
    float shEn   = step(0.0001, Ambient.w);
    float sh     = mix(1.0, shCasc, shEn);

    // M61: True linear-space Vice City hemisphere lighting + warm ground bounce + crisp sun contrast
    vec3 groundBounce = Ambient.rgb * vec3(1.52, 0.98, 0.50);
    float cavAO = mix(0.68, 1.0, clamp(nrm.y * 0.5 + 0.5, 0.0, 1.0));
    vec3 hemiAmb = mix(groundBounce, Ambient.rgb, nrm.y * 0.5 + 0.5) * (cavAO * vao);

    float ndl = dot(nrm, LightDir.xyz);
    float shadowFactor = mix(0.06, 1.0, sh);
    float diff = clamp(ndl, 0.0, 1.0) * shadowFactor * mix(1.0, vao, 0.40);

    vec3 viewDir = toEye * invDist;
    vec3 halfDir = LightDir.xyz + viewDir;
    float invHalfLen = 1.0 / max(length(halfDir), 0.001);
    float nh = clamp(dot(nrm, halfDir * invHalfLen), 0.0, 1.0);
    float nh2 = nh * nh;
    float nh4 = nh2 * nh2;
    float nh8 = nh4 * nh4;
    float nh16 = nh8 * nh8;

    float ndv = clamp(dot(nrm, viewDir), 0.0, 1.0);
    float f1 = 1.0 - ndv;
    float f2 = f1 * f1;
    float f4 = f2 * f2;
    float albLum = dot(albedo, vec3(0.299, 0.587, 0.114));
    float glassM = clamp((0.54 - albLum) * 2.4, 0.0, 1.0) * clamp((albedo.b - albedo.r * 0.88) * 5.0 + 0.28, 0.0, 1.0) * clamp((0.45 - abs(nrm.y)) * 3.0, 0.0, 1.0);
    float spec = (nh16 * (LightDir.w * 0.42 + groundMask * 0.16) + (nh16 * nh16) * (glassM * 1.15)) * clamp(ndl, 0.0, 1.0) * sh;
    float reflWt = (f4 * (0.04 + wallMask * 0.03) + glassM * (0.18 + 0.52 * f2 * f1)) * vao;
    vec3 envSky = mix(vec3(0.36, 0.62, 0.90), vec3(0.06, 0.24, 0.66), clamp(nrm.y * 0.5 + 0.45, 0.0, 1.0));
    vec3 linCol = albLin * (hemiAmb + LightCol.rgb * diff) + LightCol.rgb * spec + envSky * reflWt;

    vec3 x = linCol * 0.66;
    vec3 toned = clamp((x * (x * 2.51 + vec3(0.03))) / (x * (x * 2.43 + vec3(0.59)) + vec3(0.14)), 0.0, 1.0);
    float lum = dot(toned, vec3(0.299, 0.587, 0.114));
    vec3 graded = sqrt(clamp(mix(vec3(lum), toned, 1.20), 0.0, 1.0));

    float fogDist = max(dist - FogHorizon.w, 0.0) * EyeFog.w;
    float fogAmt = clamp(fogDist / (1.0 + fogDist), 0.0, 0.62);
    vec3 rayDir = (vWP - EyeFog.xyz) * invDist;
    float sunAlign = clamp(dot(rayDir, LightDir.xyz), 0.0, 1.0);
    float sa2 = sunAlign * sunAlign;
    float sa4 = sa2 * sa2;
    vec3 fogCol = FogHorizon.rgb + vec3(0.32, 0.22, 0.08) * sa4;
    outColor = vec4(mix(graded, fogCol, fogAmt), 1.0);
}
