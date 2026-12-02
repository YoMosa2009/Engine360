// GLSL twin of lit.ps.hlsl (M41b 9-tap tent PCF shadow + subsurface skin-wrap + automotive reflection, Xenos xost-clean).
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

float tapCmp(vec2 uv, float cmpZ) {
    vec2 rg = texture(ShadowMap, uv).rg;
    return (cmpZ <= (rg.x + rg.y * (1.0 / 255.0))) ? 1.0 : 0.0;
}

float tentShadow9(vec2 uv, float cmpZ) {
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

    float u0 = clamp((base.x - 0.5) * invRes.x, 0.001, 0.498);
    float u1 = clamp((base.x + 0.5) * invRes.x, 0.001, 0.498);
    float u2 = clamp((base.x + 1.5) * invRes.x, 0.001, 0.498);
    float v0 = clamp((base.y - 0.5) * invRes.y, 0.001, 0.999);
    float v1 = clamp((base.y + 0.5) * invRes.y, 0.001, 0.999);
    float v2 = clamp((base.y + 1.5) * invRes.y, 0.001, 0.999);

    float r0 = tapCmp(vec2(u0, v0), cmpZ) * wx0 + tapCmp(vec2(u1, v0), cmpZ) * wx1 + tapCmp(vec2(u2, v0), cmpZ) * wx2;
    float r1 = tapCmp(vec2(u0, v1), cmpZ) * wx0 + tapCmp(vec2(u1, v1), cmpZ) * wx1 + tapCmp(vec2(u2, v1), cmpZ) * wx2;
    float r2 = tapCmp(vec2(u0, v2), cmpZ) * wx0 + tapCmp(vec2(u1, v2), cmpZ) * wx1 + tapCmp(vec2(u2, v2), cmpZ) * wx2;
    return r0 * wy0 + r1 * wy1 + r2 * wy2;
}

void main() {
    vec3 nrm = normalize(vN);
    vec4 tex = texture(Albedo, vUV);
    vec3 albedo = tex.rgb * Tint.rgb;

    float isChar = (CharParams.y > 0.05) ? 1.0 : 0.0;
    vec3 wpB = vWP + nrm * mix(0.035, 0.14, isChar) + LightDir.xyz * (0.12 * isChar);
    vec4 p4 = vec4(wpB, 1.0);
    float u0 = dot(p4, ShNear0);
    float v0 = dot(p4, ShNear1);
    float z0 = dot(p4, ShNear2) - mix(0.0020, 0.0042, isChar);
    float box0 = max(abs(u0 - 0.5), abs(v0 - 0.5));
    float shNear = tentShadow9(vec2(u0 * 0.5, v0), z0);
    float inNear = (box0 < 0.465 && z0 > 0.0 && z0 < 0.998 && CharParams.w > 0.0) ? 1.0 : 0.0;
    float sh = mix(1.0, shNear, inNear);
    float shadowFactor = mix(mix(0.38, 0.52, isChar), 1.0, sh);

    vec3 groundBounce = Ambient.rgb * vec3(0.84, 0.77, 0.71);
    vec3 hemiAmb = mix(groundBounce, Ambient.rgb, nrm.y * 0.5 + 0.5);

    float ndl = dot(nrm, LightDir.xyz);
    float wrapAmt = CharParams.x;
    float diffStd = clamp(ndl * 0.80 + 0.20, 0.0, 1.0);
    float diffWrap = clamp((ndl + wrapAmt) / (1.0 + wrapAmt), 0.0, 1.0);
    float sssBand = clamp(1.0 - abs(ndl + 0.12) * 3.0, 0.0, 1.0) * wrapAmt;
    vec3 diffCol = LightCol.rgb * (mix(diffStd, diffWrap, wrapAmt) * shadowFactor) + vec3(0.26, 0.10, 0.06) * sssBand;

    vec3 toEye = EyeFog.xyz - vWP;
    float dist = max(length(toEye), 0.001);
    vec3 viewDir = toEye * (1.0 / dist);
    vec3 halfDir = LightDir.xyz + viewDir;
    float invHalfLen = 1.0 / max(length(halfDir), 0.001);
    float nh = clamp(dot(nrm, halfDir * invHalfLen), 0.0, 1.0);
    float nh2 = nh * nh;
    float nh4 = nh2 * nh2;
    float nh8 = nh4 * nh4;
    float nh16 = nh8 * nh8;
    float specTight = (nh16 * nh16) * LightDir.w * clamp(ndl + 0.1, 0.0, 1.0) * sh;
    float specBroad = nh8 * CharParams.z * clamp(ndl + 0.25, 0.0, 1.0) * sh;

    float ndv = clamp(dot(nrm, viewDir), 0.0, 1.0);
    float f1 = 1.0 - ndv;
    float f2 = f1 * f1;
    float fresnel = (f2 * f2) * Ambient.w + (f2 * f1) * CharParams.y;

    vec3 incDir = vec3(0.0) - viewDir;
    vec3 reflDir = incDir - nrm * (2.0 * dot(incDir, nrm));
    float ry = reflDir.y;
    vec3 skyDome = mix(vec3(0.78, 0.86, 0.96), vec3(0.26, 0.52, 0.88), clamp(ry * 1.6, 0.0, 1.0));
    float horizonLine = exp((0.0 - abs(ry - 0.06)) * 18.0);
    vec3 envBase = mix(vec3(0.16, 0.18, 0.22), skyDome, clamp(ry * 5.0 + 0.5, 0.0, 1.0)) + vec3(0.32, 0.30, 0.26) * horizonLine;
    float reflSun = clamp(dot(reflDir, LightDir.xyz), 0.0, 1.0);
    float rs2 = reflSun * reflSun;
    float rs4 = rs2 * rs2;
    float rs16 = (rs4 * rs4) * (rs4 * rs4);
    vec3 envRefl = envBase + LightCol.rgb * (rs16 * 0.55 * sh + FogHorizon.w * 0.0);

    vec3 lit = albedo * (hemiAmb + diffCol) + envRefl * fresnel + LightCol.rgb * (specTight + specBroad);
    vec3 over = max(lit - 0.58, 0.0);
    vec3 toned = min(lit, vec3(0.58)) + (over / (over + 0.42)) * 0.42;
    vec3 punchyRaw = (toned - 0.38) * 1.10 + 0.38;
    vec3 punchy = mix(toned * 0.95, punchyRaw, clamp(toned * 4.5, 0.0, 1.0));
    float lum = dot(punchy, vec3(0.299, 0.587, 0.114));
    vec3 graded = clamp(mix(vec3(lum), punchy, 1.13), 0.0, 1.0);
    outColor = vec4(graded, tex.a * Tint.w);
}
