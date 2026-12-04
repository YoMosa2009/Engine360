// M61 GTA V-class character, vehicle, & Fresnel ocean water shader (HLSL twin of lit.frag).
float4 LightDir   : register(c0);
float4 LightCol   : register(c1);
float4 Ambient    : register(c2);
float4 Tint       : register(c3);
float4 EyeFog     : register(c4);
float4 FogHorizon : register(c5);
float4 ShNear0    : register(c6);
float4 ShNear1    : register(c7);
float4 ShNear2    : register(c8);
float4 CharParams : register(c12);
sampler2D Albedo    : register(s0);
sampler2D ShadowMap : register(s1);

float tapCmp(float2 uv, float cmpZ) {
    float2 rg = tex2D(ShadowMap, uv).rg;
    return (cmpZ <= (rg.x + rg.y * (1.0 / 255.0))) ? 1.0 : 0.0;
}

float tentShadow9(float2 uv, float cmpZ) {
    float2 res = float2(1280.0, 720.0);
    float2 invRes = float2(1.0 / 1280.0, 1.0 / 720.0);
    float2 st = uv * res;
    float2 base = floor(st);
    float2 f = st - base;
    float wx0 = (1.0 - f.x) * 0.5, wx1 = 0.5, wx2 = f.x * 0.5;
    float wy0 = (1.0 - f.y) * 0.5, wy1 = 0.5, wy2 = f.y * 0.5;

    float u0 = clamp((base.x - 0.5) * invRes.x, 0.001, 0.498);
    float u1 = clamp((base.x + 0.5) * invRes.x, 0.001, 0.498);
    float u2 = clamp((base.x + 1.5) * invRes.x, 0.001, 0.498);
    float v0 = clamp((base.y - 0.5) * invRes.y, 0.001, 0.999);
    float v1 = clamp((base.y + 0.5) * invRes.y, 0.001, 0.999);
    float v2 = clamp((base.y + 1.5) * invRes.y, 0.001, 0.999);

    float r0 = tapCmp(float2(u0, v0), cmpZ) * wx0 + tapCmp(float2(u1, v0), cmpZ) * wx1 + tapCmp(float2(u2, v0), cmpZ) * wx2;
    float r1 = tapCmp(float2(u0, v1), cmpZ) * wx0 + tapCmp(float2(u1, v1), cmpZ) * wx1 + tapCmp(float2(u2, v1), cmpZ) * wx2;
    float r2 = tapCmp(float2(u0, v2), cmpZ) * wx0 + tapCmp(float2(u1, v2), cmpZ) * wx1 + tapCmp(float2(u2, v2), cmpZ) * wx2;
    return r0 * wy0 + r1 * wy1 + r2 * wy2;
}

float evalNearShadow(float3 wp, float3 nrm, float isChar) {
    if (CharParams.w <= 0.0) return 1.0;
    float3 wpB = wp + nrm * lerp(0.035, 0.14, isChar) + LightDir.xyz * (0.12 * isChar);
    float4 p4 = float4(wpB, 1.0);
    float u0 = dot(p4, ShNear0);
    float v0 = dot(p4, ShNear1);
    float z0 = dot(p4, ShNear2) - lerp(0.0020, 0.0042, isChar);
    float box0 = max(abs(u0 - 0.5), abs(v0 - 0.5));
    if (box0 < 0.465 && z0 > 0.0 && z0 < 0.998) {
        return tentShadow9(float2(u0 * 0.5, v0), z0);
    }
    return 1.0;
}

float4 main(float3 n : TEXCOORD0, float2 uv : TEXCOORD1, float3 wp : TEXCOORD2) : COLOR {
    float isWater = step(CharParams.y, -0.5);
    float wt = CharParams.z;
    float w1 = sin(wp.x * 0.19 + wp.z * 0.13 + wt * 1.1) * 0.055 + cos(wp.x * 0.41 - wp.z * 0.31 - wt * 1.6) * 0.035;
    float w2 = cos(wp.x * 0.23 - wp.z * 0.17 + wt * 0.9) * 0.055 + sin(wp.x * 0.53 + wp.z * 0.47 + wt * 2.1) * 0.030;
    float w3 = sin(wp.x * 1.15 - wp.z * 0.85 + wt * 2.6) * 0.020;
    float3 nWater = normalize(float3(w1 + w3, 1.0, w2 - w3));
    float3 nrm = normalize(lerp(normalize(n), nWater, isWater));

    float4 tex = tex2D(Albedo, uv);
    float3 albedo = tex.rgb * Tint.rgb;
    float3 albLin = albedo * albedo;

    float3 toEye = EyeFog.xyz - wp;
    float dist = max(length(toEye), 0.001);
    float invDist = 1.0 / dist;
    float3 viewDir = toEye * invDist;

    float isChar = step(0.05, CharParams.y);
    float ndl = dot(nrm, LightDir.xyz);
    float sh = (isWater > 0.5) ? 1.0 : evalNearShadow(wp, nrm, isChar);
    float shadowMin = lerp(0.18, 0.34, isChar);
    float shadowFactor = lerp(shadowMin, 1.0, sh);

    float3 groundBounce = Ambient.rgb * float3(1.12, 0.86, 0.62);
    float3 hemiAmb = lerp(groundBounce, Ambient.rgb, nrm.y * 0.5 + 0.5);

    float wrapAmt = max(CharParams.x, 0.0);
    float diffStd = saturate(ndl * 0.92 + 0.08);
    float diffWrap = saturate((ndl + wrapAmt) / (1.0 + wrapAmt));
    float sssBand = saturate(1.0 - abs(ndl + 0.12) * 3.0) * wrapAmt;
    float3 diffCol = LightCol.rgb * (lerp(diffStd, diffWrap, wrapAmt) * shadowFactor) + float3(0.24, 0.08, 0.04) * sssBand;

    float3 halfV = normalize(LightDir.xyz + viewDir);
    float nh = saturate(dot(nrm, halfV));
    float nh2 = nh * nh;
    float nh4 = nh2 * nh2;
    float nh8 = nh4 * nh4;
    float nh16 = nh8 * nh8;
    float nh64 = (nh16 * nh16) * (nh16 * nh16);
    float isCar = step(0.35, Ambient.w) * (1.0 - isWater);
    float specTight = lerp(nh16 * nh16, nh64, isCar) * (LightDir.w * lerp(0.55, 0.95, isCar)) * saturate(ndl + 0.1) * sh;
    float specBroad = lerp(nh8 * max(CharParams.z * (1.0 - isWater), 0.0) * 0.55, nh16 * 0.16 * LightDir.w, isCar) * saturate(ndl + 0.25) * sh;

    float ndv = saturate(dot(nrm, viewDir));
    float f1 = 1.0 - ndv;
    float f2 = f1 * f1;
    float f5 = (f2 * f2) * f1;
    float fresBase = (f2 * f2) * (Ambient.w * 0.65) + (f2 * f1) * max(CharParams.y, 0.0) * 0.55;
    float fresCar = (0.03 + 0.34 * (f2 * f2)) * Ambient.w;
    float fresnel = lerp(fresBase, fresCar, isCar);

    float3 reflDir = nrm * (2.0 * dot(nrm, viewDir)) - viewDir;
    float ry = reflDir.y;
    float3 skyDome = lerp(float3(0.18, 0.34, 0.58), float3(0.03, 0.12, 0.40), saturate(ry * 1.4));
    float horizonLine = exp((0.0 - abs(ry - 0.05)) * 18.0) * (1.0 - isCar);
    float3 horCol = float3(0.22, 0.20, 0.17);
    float3 envBase = lerp(float3(0.02, 0.03, 0.05), skyDome, saturate(ry * 2.2 + 0.45)) + horCol * horizonLine;
    float reflSun = saturate(dot(reflDir, LightDir.xyz));
    float rs2 = reflSun * reflSun;
    float rs4 = rs2 * rs2;
    float rs16 = (rs4 * rs4) * (rs4 * rs4);
    float3 envRefl = envBase + LightCol.rgb * (rs16 * lerp(0.55, 0.35, isCar) * sh);

    float3 carAlb = albLin * lerp(1.0, 0.86, isCar);
    float3 specCol = lerp(LightCol.rgb, float3(1.85, 1.80, 1.72), isCar);
    float3 litStd = carAlb * (hemiAmb + diffCol) + envRefl * fresnel + specCol * (specTight + specBroad);

    float wFres = saturate(0.05 + 0.92 * f5);
    float3 waterDeep = lerp(float3(0.008, 0.065, 0.130), float3(0.015, 0.140, 0.200), saturate(0.5 + w1 * 6.0));
    float3 waterLit = lerp(waterDeep * (hemiAmb + LightCol.rgb * saturate(ndl * 0.65 + 0.35)), envRefl * 0.85, wFres)
                    + LightCol.rgb * (nh64 * 2.2 + (nh16 * nh16) * 0.30);

    float3 linCol = lerp(litStd, waterLit, isWater);
    float3 x = linCol * 0.56;
    float3 toned = saturate((x * (x * 2.51 + 0.03)) / (x * (x * 2.43 + 0.59) + 0.14));
    float lum = dot(toned, float3(0.299, 0.587, 0.114));
    float3 graded = sqrt(saturate(lerp(float3(lum, lum, lum), toned, 1.14)));

    float fogDist = max(dist - FogHorizon.w, 0.0) * EyeFog.w;
    float fogAmt = clamp(fogDist / (1.0 + fogDist), 0.0, 0.72) * isWater;
    float3 rayDir = (wp - EyeFog.xyz) * invDist;
    float sunAlign = saturate(dot(rayDir, LightDir.xyz));
    float sa2 = sunAlign * sunAlign;
    float sa4 = sa2 * sa2;
    float3 fogCol = FogHorizon.rgb + float3(0.24, 0.18, 0.10) * sa4;
    float3 finalCol = lerp(graded, fogCol, fogAmt);
    return float4(finalCol, lerp(tex.a * Tint.w, 0.96, isWater));
}
