// GLSL twin of batch_cutout.ps.hlsl (M41b 9-tap continuous tent PCF shadow + smooth decal/cutout alpha, Xenos xost-clean).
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
layout(location = 9) uniform vec4 ShFar0;
layout(location = 10) uniform vec4 ShFar1;
layout(location = 11) uniform vec4 ShFar2;
layout(binding = 0) uniform sampler2D Albedo;
layout(binding = 1) uniform sampler2D ShadowMap;
layout(location = 0) out vec4 outColor;

float tapCmp(vec2 uv, float cmpZ) {
    vec2 rg = texture(ShadowMap, uv).rg;
    return (cmpZ <= (rg.x + rg.y * (1.0 / 255.0))) ? 1.0 : 0.0;
}

float tentShadow9(vec2 uv, float cmpZ, float loU, float hiU) {
    vec2 res = vec2(1280.0, 720.0);
    vec2 invRes = vec2(1.0 / 1280.0, 1.0 / 720.0);
    vec2 st = uv * res;
    vec2 base = floor(st);
    vec2 f = st - base;
    float wx0 = (1.0 - f.x) * 0.5;
    float wx1 = 0.5;
    float wx2 = f.x * 0.5;
    float wy0 = (1.0 - f.y) * 0.5;
    float wy1 = 0.5;
    float wy2 = f.y * 0.5;

    float u0 = clamp((base.x - 0.5) * invRes.x, loU, hiU);
    float u1 = clamp((base.x + 0.5) * invRes.x, loU, hiU);
    float u2 = clamp((base.x + 1.5) * invRes.x, loU, hiU);
    float v0 = clamp((base.y - 0.5) * invRes.y, 0.001, 0.999);
    float v1 = clamp((base.y + 0.5) * invRes.y, 0.001, 0.999);
    float v2 = clamp((base.y + 1.5) * invRes.y, 0.001, 0.999);

    float r0 = tapCmp(vec2(u0, v0), cmpZ) * wx0 + tapCmp(vec2(u1, v0), cmpZ) * wx1 + tapCmp(vec2(u2, v0), cmpZ) * wx2;
    float r1 = tapCmp(vec2(u0, v1), cmpZ) * wx0 + tapCmp(vec2(u1, v1), cmpZ) * wx1 + tapCmp(vec2(u2, v1), cmpZ) * wx2;
    float r2 = tapCmp(vec2(u0, v2), cmpZ) * wx0 + tapCmp(vec2(u1, v2), cmpZ) * wx1 + tapCmp(vec2(u2, v2), cmpZ) * wx2;
    return r0 * wy0 + r1 * wy1 + r2 * wy2;
}

void main() {
    vec4 tex = texture(Albedo, vUV);
    if (tex.a < (0.42 * Tint.w)) discard;
    vec3 nrm = normalize(vN);
    vec3 albedo = tex.rgb * Tint.rgb;

    vec3 wpB = vWP + nrm * 0.035;
    vec4 p4 = vec4(wpB, 1.0);
    float u0 = dot(p4, ShNear0);
    float v0 = dot(p4, ShNear1);
    float z0 = dot(p4, ShNear2) - 0.0022;
    float box0 = max(abs(u0 - 0.5), abs(v0 - 0.5));
    float shNear = tentShadow9(vec2(u0 * 0.5, v0), z0, 0.001, 0.498);

    vec3 wpF = vWP + nrm * 0.16;
    vec4 pf = vec4(wpF, 1.0);
    float u1 = dot(pf, ShFar0);
    float v1 = dot(pf, ShFar1);
    float z1 = dot(pf, ShFar2) - 0.0045;
    float box1 = max(abs(u1 - 0.5), abs(v1 - 0.5));
    float shFarRaw = tentShadow9(vec2(0.5 + u1 * 0.5, v1), z1, 0.502, 0.999);
    float shNearBlended = mix(shNear, shFarRaw, clamp((box0 - 0.38) * 11.76, 0.0, 1.0));
    float shFar = mix(shFarRaw, 1.0, clamp((box1 - 0.39) * 11.76, 0.0, 1.0));

    float inNear = (box0 < 0.465 && z0 > 0.0 && z0 < 0.998) ? 1.0 : 0.0;
    float inFar  = (box1 < 0.475 && z1 > 0.0 && z1 < 0.998) ? 1.0 : 0.0;
    float shCasc = mix(mix(1.0, shFar, inFar), shNearBlended, inNear);
    float shEn   = (Ambient.w > 0.0) ? 1.0 : 0.0;
    float sh     = mix(1.0, shCasc, shEn);

    vec3 groundBounce = Ambient.rgb * vec3(0.82, 0.75, 0.68);
    vec3 hemiAmb = mix(groundBounce, Ambient.rgb, nrm.y * 0.5 + 0.5);

    float ndl = dot(nrm, LightDir.xyz);
    float shadowFactor = mix(0.24, 1.0, sh);
    float diff = clamp(ndl * 0.78 + 0.22, 0.0, 1.0) * shadowFactor;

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
    float isCut = (Tint.w > 0.5) ? 1.0 : 0.0;
    float outAlpha = mix(tex.a, clamp((tex.a - 0.38) * 4.0, 0.0, 1.0), isCut);
    outColor = vec4(mix(graded, fogCol, fogAmt), outAlpha);
}
