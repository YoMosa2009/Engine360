// M41b Alpha-cutout / blended decal pixel shader:
// - Continuous 9-tap sub-pixel tent PCF sun shadows (zero staircase pixelation!)
// - Smooth dark toe + coastal horizon haze.
float4 LightDir   : register(c0);
float4 LightCol   : register(c1);
float4 Ambient    : register(c2);
float4 Tint       : register(c3);
float4 EyeFog     : register(c4);
float4 FogHorizon : register(c5);
float4 ShNear0    : register(c6);
float4 ShNear1    : register(c7);
float4 ShNear2    : register(c8);
float4 ShFar0     : register(c9);
float4 ShFar1     : register(c10);
float4 ShFar2     : register(c11);
sampler2D Albedo    : register(s0);
sampler2D ShadowMap : register(s1);

float tapCmp(float2 uv, float cmpZ) {
    float2 rg = tex2D(ShadowMap, uv).rg;
    return (cmpZ <= (rg.x + rg.y * (1.0 / 255.0))) ? 1.0 : 0.0;
}

float tentShadow9(float2 uv, float cmpZ, float loU, float hiU) {
    float2 res = float2(1280.0, 720.0);
    float2 invRes = float2(1.0 / 1280.0, 1.0 / 720.0);
    float2 st = uv * res;
    float2 base = floor(st);
    float2 f = st - base;
    float wx0 = (1.0 - f.x) * 0.5, wx1 = 0.5, wx2 = f.x * 0.5;
    float wy0 = (1.0 - f.y) * 0.5, wy1 = 0.5, wy2 = f.y * 0.5;

    float u0 = clamp((base.x - 0.5) * invRes.x, loU, hiU);
    float u1 = clamp((base.x + 0.5) * invRes.x, loU, hiU);
    float u2 = clamp((base.x + 1.5) * invRes.x, loU, hiU);
    float v0 = clamp((base.y - 0.5) * invRes.y, 0.001, 0.999);
    float v1 = clamp((base.y + 0.5) * invRes.y, 0.001, 0.999);
    float v2 = clamp((base.y + 1.5) * invRes.y, 0.001, 0.999);

    float r0 = tapCmp(float2(u0, v0), cmpZ) * wx0 + tapCmp(float2(u1, v0), cmpZ) * wx1 + tapCmp(float2(u2, v0), cmpZ) * wx2;
    float r1 = tapCmp(float2(u0, v1), cmpZ) * wx0 + tapCmp(float2(u1, v1), cmpZ) * wx1 + tapCmp(float2(u2, v1), cmpZ) * wx2;
    float r2 = tapCmp(float2(u0, v2), cmpZ) * wx0 + tapCmp(float2(u1, v2), cmpZ) * wx1 + tapCmp(float2(u2, v2), cmpZ) * wx2;
    return r0 * wy0 + r1 * wy1 + r2 * wy2;
}

float evalSunShadow(float3 wp, float3 nrm) {
    if (Ambient.w <= 0.0) return 1.0;
    float3 wpB = wp + nrm * 0.035;
    float4 p4 = float4(wpB, 1.0);
    float u0 = dot(p4, ShNear0);
    float v0 = dot(p4, ShNear1);
    float z0 = dot(p4, ShNear2) - 0.0022;
    float box0 = max(abs(u0 - 0.5), abs(v0 - 0.5));
    if (box0 < 0.465 && z0 > 0.0 && z0 < 0.998) {
        float shN = tentShadow9(float2(u0 * 0.5, v0), z0, 0.001, 0.498);
        if (box0 < 0.38) return shN;
        float3 wpM = wp + nrm * 0.14;
        float4 pm = float4(wpM, 1.0);
        float um = dot(pm, ShFar0), vm = dot(pm, ShFar1), zm = dot(pm, ShFar2) - 0.0042;
        float shM = tentShadow9(float2(0.5 + um * 0.5, vm), zm, 0.502, 0.999);
        return lerp(shN, shM, saturate((box0 - 0.38) * 11.76));
    }
    float3 wpF = wp + nrm * 0.16;
    float4 pf = float4(wpF, 1.0);
    float u1 = dot(pf, ShFar0);
    float v1 = dot(pf, ShFar1);
    float z1 = dot(pf, ShFar2) - 0.0045;
    float box1 = max(abs(u1 - 0.5), abs(v1 - 0.5));
    if (box1 < 0.475 && z1 > 0.0 && z1 < 0.998) {
        float shF = tentShadow9(float2(0.5 + u1 * 0.5, v1), z1, 0.502, 0.999);
        return lerp(shF, 1.0, saturate((box1 - 0.39) * 11.76));
    }
    return 1.0;
}

float4 main(float4 n : TEXCOORD0, float2 uv : TEXCOORD1, float3 wp : TEXCOORD2) : COLOR {
    float4 tex = tex2D(Albedo, uv);
    clip(tex.a - (0.42 * Tint.w));
    float3 nrm = normalize(n.xyz);
    float tagV = n.w * 255.0;
    float tintIdx = floor(tagV * (1.0 / 16.0) + 0.03);
    float vao = saturate((tagV - tintIdx * 16.0) * (1.0 / 15.0));
    float tintHue = lerp(0.015 + tintIdx * 0.013, 0.40 + (tintIdx - 11.0) * 0.04, step(10.5, tintIdx));
    float3 tintRgb = saturate(abs(frac(tintHue + float3(0.0, 0.6666667, 0.3333333)) * 6.0 - 3.0) - 1.0);
    float3 tintMul = lerp(float3(1.0, 1.0, 1.0), lerp(float3(1.0, 1.0, 1.0), tintRgb, 0.17), step(tintIdx, 14.5));
    float3 albedo = tex.rgb * Tint.rgb;

    float3 groundBounce = Ambient.rgb * float3(0.82, 0.75, 0.68);
    float3 hemiAmb = lerp(groundBounce, Ambient.rgb, nrm.y * 0.5 + 0.5) * vao;

    float ndl = dot(nrm, LightDir.xyz);
    float sh = evalSunShadow(wp, nrm);
    float shadowFactor = lerp(0.24, 1.0, sh);
    float diff = saturate(ndl * 0.78 + 0.22) * shadowFactor * lerp(1.0, vao, 0.3);

    float3 toEye = EyeFog.xyz - wp;
    float dist = max(length(toEye), 0.001);

    float3 lit = albedo * (hemiAmb + LightCol.rgb * diff);
    float3 over = max(lit - 0.58, 0.0);
    float3 toned = min(lit, 0.58) + (over / (over + 0.42)) * 0.42;
    float3 punchyRaw = (toned - 0.38) * 1.10 + 0.38;
    float3 punchy = lerp(toned * 0.94, punchyRaw, saturate(toned * 4.5));
    float lum = dot(punchy, float3(0.299, 0.587, 0.114));
    float3 graded = saturate(lerp(float3(lum, lum, lum), punchy, 1.14));

    float fogDist = max(dist - FogHorizon.w, 0.0) * EyeFog.w;
    float fogAmt = clamp(fogDist / (1.0 + fogDist), 0.0, 0.82);
    float3 rayDir = (wp - EyeFog.xyz) * (1.0 / dist);
    float sunAlign = saturate(dot(rayDir, LightDir.xyz));
    float sa2 = sunAlign * sunAlign;
    float sa4 = sa2 * sa2;
    float3 fogCol = FogHorizon.rgb + LightCol.rgb * (sa4 * 0.14);
    float outAlpha = (Tint.w > 0.5) ? saturate((tex.a - 0.38) * 4.0) : tex.a;
    return float4(lerp(graded, fogCol, fogAmt), outAlpha);
}
