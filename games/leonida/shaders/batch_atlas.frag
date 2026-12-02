// M42 far-skyline atlas pixel shader (GLSL twin of batch_atlas.ps.hlsl).
// Many SLOD textures share one atlas; each vertex carries its slot in inNormal.w (vN.w). Source UVs tile, so the
// shader wraps them per slot. Per axis it picks fract(uv) or fract(uv + 0.5) - 0.5, whichever has no seam inside
// the 2x2 pixel quad (smaller fwidth), so the sampler's own derivatives stay continuous and mips are correct without
// textureGrad (xost has none). Slots hold the texture plus a wrapped gutter on every side.
// Skyline sits beyond the 160 m near window: no shadow cascades reach it, so there are no shadow taps here.
// Xenos xost-clean: no functions, no &&/||/?: branches, every local stored once, interpolator extracts before discard.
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
layout(location = 12) uniform vec4 AtlasGrid;   // x slots per row, yz slot size in atlas UV, w unused
layout(location = 13) uniform vec4 AtlasInner;  // xy gutter offset in atlas UV, zw inner size in atlas UV
layout(binding = 0) uniform sampler2D Albedo;
layout(location = 0) out vec4 outColor;

void main() {
    float slotF = floor(dot(vN, vec4(0.0, 0.0, 0.0, 255.0)) + 0.5);
    vec3 nrm = normalize(vec3(dot(vN, vec4(1.0, 0.0, 0.0, 0.0)), dot(vN, vec4(0.0, 1.0, 0.0, 0.0)), dot(vN, vec4(0.0, 0.0, 1.0, 0.0))));
    float rowF = floor((slotF + 0.5) / AtlasGrid.x);
    float colF = slotF - rowF * AtlasGrid.x;

    vec2 uA = fract(vUV);
    vec2 uB = fract(vUV + vec2(0.5)) - vec2(0.5);
    vec2 fA = fwidth(uA);
    vec2 fB = fwidth(uB);
    vec2 pickB = step(fB + vec2(0.000001), fA);
    vec2 uT = mix(uA, uB, pickB);
    vec2 auv = vec2(colF, rowF) * AtlasGrid.yz + AtlasInner.xy + uT * AtlasInner.zw;
    vec4 tex = texture(Albedo, auv);
    vec3 albedo = tex.rgb * Tint.rgb;

    vec3 toEye = EyeFog.xyz - vWP;
    float dist = max(length(toEye), 0.001);
    float invDist = 1.0 / dist;
    float isCut = step(0.5, Tint.w);

    vec3 groundBounce = Ambient.rgb * vec3(0.82, 0.75, 0.68);
    float cavAO = mix(0.86, 1.0, clamp(nrm.y * 0.45 + 0.55, 0.0, 1.0));
    vec3 hemiAmb = mix(groundBounce, Ambient.rgb, nrm.y * 0.5 + 0.5) * mix(cavAO, 1.0, isCut);

    float ndl = dot(nrm, LightDir.xyz);
    float diffOpaque = clamp(ndl * 0.88 + 0.12, 0.0, 1.0) * clamp(ndl * 3.2 + 0.22, 0.0, 1.0);
    float diffCut = clamp(ndl * 0.78 + 0.22, 0.0, 1.0);
    float diff = mix(diffOpaque, diffCut, isCut);

    vec3 halfDir = LightDir.xyz + toEye * invDist;
    float invHalfLen = 1.0 / max(length(halfDir), 0.001);
    float nh = clamp(dot(nrm, halfDir * invHalfLen), 0.0, 1.0);
    float nh2 = nh * nh;
    float nh4 = nh2 * nh2;
    float nh8 = nh4 * nh4;
    float spec = (nh8 * nh8) * LightDir.w * clamp(ndl, 0.0, 1.0) * (1.0 - isCut);

    vec3 lit = albedo * (hemiAmb + LightCol.rgb * diff) + LightCol.rgb * spec;
    vec3 over = max(lit - 0.58, 0.0);
    vec3 toned = min(lit, vec3(0.58)) + (over / (over + 0.42)) * 0.42;
    vec3 punchyRaw = (toned - 0.38) * 1.10 + 0.38;
    vec3 punchy = mix(toned * 0.94, punchyRaw, clamp(toned * 4.5, 0.0, 1.0));
    float lum = dot(punchy, vec3(0.299, 0.587, 0.114));
    vec3 graded = clamp(mix(vec3(lum), punchy, 1.14), 0.0, 1.0);

    float fogDist = max(dist - FogHorizon.w, 0.0) * EyeFog.w;
    float fogAmt = clamp(fogDist / (1.0 + fogDist), 0.0, 0.82);
    vec3 rayDir = (vWP - EyeFog.xyz) * invDist;
    float sunAlign = clamp(dot(rayDir, LightDir.xyz), 0.0, 1.0);
    float sa2 = sunAlign * sunAlign;
    float sa4 = sa2 * sa2;
    vec3 fogCol = FogHorizon.rgb + LightCol.rgb * (sa4 * 0.14);
    float isBlend = step(0.01, Tint.w) * step(Tint.w, 0.25);
    vec4 result = vec4(mix(graded, fogCol, fogAmt), mix(1.0, tex.a, isBlend));
    if (tex.a < (0.42 * Tint.w)) discard;
    outColor = result;
}
