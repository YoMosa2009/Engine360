// M61 mid-range & skyline atlas pixel shader (GLSL twin of batch_atlas.ps.hlsl).
// Adds: baked vertex AO (vWP.w), 4-tap far-cascade sun shadow, true linear sRGB lighting,
// warm Vice City golden sun vs cool coastal skylight, and Fresnel sky reflection on glass facades.
// Xenos xost-clean: no functions, no &&/||/?: branches, no .xz swizzles, interpolator extracts before discard.
#version 450
layout(location = 0) in vec4 vN;
layout(location = 1) in vec2 vUV;
layout(location = 2) in vec4 vWP;   // xyz = world pos, w = baked vertex AO
layout(location = 0) uniform vec4 LightDir;
layout(location = 1) uniform vec4 LightCol;
layout(location = 2) uniform vec4 Ambient;
layout(location = 3) uniform vec4 Tint;
layout(location = 4) uniform vec4 EyeFog;
layout(location = 5) uniform vec4 FogHorizon;
layout(location = 9) uniform vec4 ShFar0;
layout(location = 10) uniform vec4 ShFar1;
layout(location = 11) uniform vec4 ShFar2;
layout(location = 12) uniform vec4 AtlasGrid;   // x slots per row, yz slot size in atlas UV, w unused
layout(location = 13) uniform vec4 AtlasInner;  // xy gutter offset in atlas UV, zw inner size in atlas UV
layout(binding = 0) uniform sampler2D Albedo;
layout(binding = 1) uniform sampler2D ShadowMap;
layout(binding = 3) uniform sampler2D GroundDetail;
layout(location = 0) out vec4 outColor;

#define SH_TAP(UU, VV, CZ) step((CZ), dot(texture(ShadowMap, vec2((UU), (VV))).rg, vec2(1.0, 1.0 / 255.0)))

void main() {
    float slotF = floor(dot(vN, vec4(0.0, 0.0, 0.0, 255.0)) + 0.5);
    vec3 nrm = normalize(vec3(dot(vN, vec4(1.0, 0.0, 0.0, 0.0)), dot(vN, vec4(0.0, 1.0, 0.0, 0.0)), dot(vN, vec4(0.0, 0.0, 1.0, 0.0))));
    vec3 wp = vec3(dot(vWP, vec4(1.0, 0.0, 0.0, 0.0)), dot(vWP, vec4(0.0, 1.0, 0.0, 0.0)), dot(vWP, vec4(0.0, 0.0, 1.0, 0.0)));
    float vao = clamp(dot(vWP, vec4(0.0, 0.0, 0.0, 1.0)), 0.22, 1.0);
    float rowF = floor((slotF + 0.5) / AtlasGrid.x);
    float colF = slotF - rowF * AtlasGrid.x;

    vec2 uA = fract(vUV);
    vec2 uB = fract(vUV + vec2(0.5)) - vec2(0.5);
    vec2 fA = fwidth(uA);
    vec2 fB = fwidth(uB);
    vec2 nearSeam = step(abs(uB), vec2(0.085));
    vec2 pickB = step(fB + vec2(0.000001), fA) * nearSeam;
    vec2 uT = mix(uA, uB, pickB);
    vec2 auv = vec2(colF, rowF) * AtlasGrid.yz + AtlasInner.xy + uT * AtlasInner.zw;
    vec4 tex = texture(Albedo, auv);

    vec3 toEye = EyeFog.xyz - wp;
    float dist = max(length(toEye), 0.001);
    float invDist = 1.0 / dist;
    vec3 viewDir = toEye * invDist;
    float isCut = step(0.5, Tint.w);
    float isBlend = step(0.01, Tint.w) * step(Tint.w, 0.25);

    float flatUp = clamp((dot(nrm, vec3(0.0, 1.0, 0.0)) - 0.72) * 3.6, 0.0, 1.0) * (1.0 - isCut) * (1.0 - isBlend);
    float detFade = clamp((280.0 - dist) * (1.0 / 240.0), 0.0, 1.0);
    vec4 detTex = texture(GroundDetail, vec2(dot(wp, vec3(1.0, 0.0, 0.0)), dot(wp, vec3(0.0, 0.0, 1.0))) * 0.24);
    float detS = dot(detTex, vec4(0.0, 1.0, 0.0, 0.0));
    float detMod = 1.0 + (detS - 0.5) * (0.72 * flatUp * detFade);
    vec3 albedo = clamp(tex.rgb * Tint.rgb * detMod, 0.0, 1.0);
    vec3 albLin = albedo * albedo;

    // M61: 4-tap bilinear PCF far-cascade sun shadow on mid-range & city buildings
    vec3 wpF = wp + nrm * 0.35 + LightDir.xyz * 0.15;
    vec4 pf = vec4(wpF, 1.0);
    float u1 = dot(pf, ShFar0);
    float v1 = dot(pf, ShFar1);
    float z1 = dot(pf, ShFar2) - 0.0055;
    float box1 = max(abs(u1 - 0.5), abs(v1 - 0.5));
    vec2 stF = vec2(0.5 + u1 * 0.5, v1) * vec2(1280.0, 720.0) - vec2(0.5);
    vec2 bsF = floor(stF);
    vec2 frF = stF - bsF;
    float uaF = clamp((bsF.x + 0.5) * (1.0 / 1280.0), 0.502, 0.999);
    float ubF = clamp((bsF.x + 1.5) * (1.0 / 1280.0), 0.502, 0.999);
    float vaF = clamp((bsF.y + 0.5) * (1.0 / 720.0), 0.001, 0.999);
    float vbF = clamp((bsF.y + 1.5) * (1.0 / 720.0), 0.001, 0.999);
    float s00 = SH_TAP(uaF, vaF, z1);
    float s10 = SH_TAP(ubF, vaF, z1);
    float s01 = SH_TAP(uaF, vbF, z1);
    float s11 = SH_TAP(ubF, vbF, z1);
    float shRaw = mix(mix(s00, s10, frF.x), mix(s01, s11, frF.x), frF.y);
    float shEdge = mix(shRaw, 1.0, clamp((box1 - 0.39) * 11.76, 0.0, 1.0));
    float inFar = step(box1, 0.475) * step(0.00001, z1) * step(z1, 0.998) * step(0.0001, Ambient.w);
    float sh = mix(1.0, shEdge, inFar);

    // M61: True linear-space Vice City hemisphere lighting + warm ground bounce + baked AO
    vec3 groundBounce = Ambient.rgb * vec3(1.52, 0.98, 0.50);
    float cavAO = mix(0.68, 1.0, clamp(nrm.y * 0.5 + 0.5, 0.0, 1.0));
    float aoEff = mix(vao * cavAO, mix(0.65, 1.0, vao), isCut);
    vec3 hemiAmb = mix(groundBounce, Ambient.rgb, nrm.y * 0.5 + 0.5) * aoEff;

    float ndl = dot(nrm, LightDir.xyz);
    float shFac = mix(0.06, 1.0, sh);
    float diffOpaque = clamp(ndl, 0.0, 1.0) * shFac * mix(1.0, vao, 0.40);
    float diffCut = clamp(ndl * 0.72 + 0.28, 0.0, 1.0) * mix(0.14, 1.0, sh) * mix(1.0, vao, 0.30);
    float diff = mix(diffOpaque, diffCut, isCut);

    // Specular + analytic coastal sky reflection on glass / smooth vertical facades
    vec3 halfDir = LightDir.xyz + viewDir;
    float invHalfLen = 1.0 / max(length(halfDir), 0.001);
    float nh = clamp(dot(nrm, halfDir * invHalfLen), 0.0, 1.0);
    float nh2 = nh * nh;
    float nh4 = nh2 * nh2;
    float nh8 = nh4 * nh4;
    float nh16 = nh8 * nh8;
    float nh32 = nh16 * nh16;

    float ndv = clamp(dot(nrm, viewDir), 0.0, 1.0);
    float f1 = 1.0 - ndv;
    float f2 = f1 * f1;
    float f3 = f2 * f1;
    float f4 = f2 * f2;
    float wallVert = clamp((0.45 - abs(nrm.y)) * 3.0, 0.0, 1.0) * (1.0 - isCut) * (1.0 - isBlend);
    float albLum = dot(albedo, vec3(0.299, 0.587, 0.114));
    float coolTone = clamp((albedo.b - albedo.r * 0.88) * 5.0 + 0.28, 0.0, 1.0);
    float glassMask = clamp((0.54 - albLum) * 2.4, 0.0, 1.0) * coolTone * wallVert;

    vec3 reflDir = nrm * (2.0 * dot(nrm, viewDir)) - viewDir;
    vec3 skyRefl = mix(vec3(0.36, 0.62, 0.90), vec3(0.06, 0.24, 0.66), clamp(reflDir.y * 1.4, 0.0, 1.0));
    float reflSun = clamp(dot(reflDir, LightDir.xyz), 0.0, 1.0);
    float rs2 = reflSun * reflSun;
    float rs4 = rs2 * rs2;
    float rs16 = (rs4 * rs4) * (rs4 * rs4);
    vec3 envCol = mix(vec3(0.10, 0.12, 0.14), skyRefl, clamp(reflDir.y * 3.5 + 0.55, 0.0, 1.0)) + LightCol.rgb * (rs16 * 0.55 * sh);
    float reflWt = (f4 * 0.05 + glassMask * (0.20 + 0.56 * f3)) * vao * (1.0 - isCut) * (1.0 - isBlend);
    float spec = (nh16 * (LightDir.w * 0.40) + nh32 * (glassMask * 1.25)) * clamp(ndl, 0.0, 1.0) * sh * (1.0 - isCut);

    vec3 linCol = albLin * (hemiAmb + LightCol.rgb * diff) + LightCol.rgb * spec + envCol * reflWt;
    vec3 x = linCol * 0.66;
    vec3 toned = clamp((x * (x * 2.51 + vec3(0.03))) / (x * (x * 2.43 + vec3(0.59)) + vec3(0.14)), 0.0, 1.0);
    float lum = dot(toned, vec3(0.299, 0.587, 0.114));
    vec3 graded = sqrt(clamp(mix(vec3(lum), toned, 1.20), 0.0, 1.0));

    float fogDist = max(dist - FogHorizon.w, 0.0) * EyeFog.w;
    float fogAmt = clamp(fogDist / (1.0 + fogDist), 0.0, 0.62);
    vec3 rayDir = (wp - EyeFog.xyz) * invDist;
    float sunAlign = clamp(dot(rayDir, LightDir.xyz), 0.0, 1.0);
    float sa2 = sunAlign * sunAlign;
    float sa4 = sa2 * sa2;
    vec3 fogCol = FogHorizon.rgb + vec3(0.32, 0.22, 0.08) * sa4;
    vec4 result = vec4(mix(graded, fogCol, fogAmt), mix(1.0, tex.a, isBlend));
    if (tex.a < (0.42 * Tint.w)) discard;
    outColor = result;
}
