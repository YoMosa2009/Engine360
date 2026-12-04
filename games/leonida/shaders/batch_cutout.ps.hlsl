// M61 Alpha-cutout / blended decal pixel shader (HLSL twin of batch_cutout.frag).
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
        float3 wpM = wp + nrm * 0.22;
        float4 pm = float4(wpM, 1.0);
        float um = dot(pm, ShFar0), vm = dot(pm, ShFar1), zm = dot(pm, ShFar2) - 0.0052;
        float shM = tentShadow9(float2(0.5 + um * 0.5, vm), zm, 0.502, 0.999);
        return lerp(shN, shM, saturate((box0 - 0.38) * 11.76));
    }
    float3 wpF = wp + nrm * 0.22;
    float4 pf = float4(wpF, 1.0);
    float u1 = dot(pf, ShFar0);
    float v1 = dot(pf, ShFar1);
    float z1 = dot(pf, ShFar2) - 0.0052;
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
    float3 albedo = tex.rgb * Tint.rgb;
    float3 albLin = albedo * albedo;

    float3 groundBounce = Ambient.rgb * float3(1.12, 0.86, 0.62);
    float3 hemiAmb = lerp(groundBounce, Ambient.rgb, nrm.y * 0.5 + 0.5) * lerp(0.60, 1.0, vao);

    float ndl = dot(nrm, LightDir.xyz);
    float sh = evalSunShadow(wp, nrm);
    float shadowFactor = lerp(0.12, 1.0, sh);
    float diff = saturate(ndl * 0.72 + 0.28) * shadowFactor * lerp(1.0, vao, 0.30);

    float3 toEye = EyeFog.xyz - wp;
    float dist = max(length(toEye), 0.001);
    float invDist = 1.0 / dist;
    float3 rayDir = (wp - EyeFog.xyz) * invDist;
    float sunAlign = saturate(dot(rayDir, LightDir.xyz));
    float sa2 = sunAlign * sunAlign;
    float sa4 = sa2 * sa2;
    float isCut = step(0.5001, Tint.w);
    float leafBack = sa4 * 0.16 * sh * isCut;

    float3 linCol = albLin * (hemiAmb + LightCol.rgb * (diff + leafBack));
    float3 x = linCol * 0.56;
    float3 toned = saturate((x * (x * 2.51 + 0.03)) / (x * (x * 2.43 + 0.59) + 0.14));
    float lum = dot(toned, float3(0.299, 0.587, 0.114));
    float3 graded = sqrt(saturate(lerp(float3(lum, lum, lum), toned, 1.14)));

    float fogDist = max(dist - FogHorizon.w, 0.0) * EyeFog.w;
    float fogAmt = clamp(fogDist / (1.0 + fogDist), 0.0, 0.72);
    float3 fogCol = FogHorizon.rgb + float3(0.24, 0.18, 0.10) * sa4;
    float outAlpha = (Tint.w > 0.5) ? saturate((tex.a - 0.38) * 4.0) : tex.a;
    return float4(lerp(graded, fogCol, fogAmt), outAlpha);
}
