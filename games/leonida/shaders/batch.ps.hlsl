// M61 Leonida world pixel shader (HLSL twin of batch.frag):
// - True linear-space Vice City golden afternoon sunlight + cool coastal sky ambient
// - Continuous 9-tap tent PCF sun shadows + authentic normal & ground detail maps + glass sky reflection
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
sampler2D NormalMap : register(s2);
sampler2D DetailMap : register(s3);
float4 DetailParams : register(c15);
float4 NrmParams  : register(c14);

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
        float3 wpM = wp + nrm * 0.25;
        float4 pm = float4(wpM, 1.0);
        float um = dot(pm, ShFar0), vm = dot(pm, ShFar1), zm = dot(pm, ShFar2) - 0.0055;
        float shM = tentShadow9(float2(0.5 + um * 0.5, vm), zm, 0.502, 0.999);
        return lerp(shN, shM, saturate((box0 - 0.38) * 11.76));
    }
    float3 wpF = wp + nrm * 0.25;
    float4 pf = float4(wpF, 1.0);
    float u1 = dot(pf, ShFar0);
    float v1 = dot(pf, ShFar1);
    float z1 = dot(pf, ShFar2) - 0.0055;
    float box1 = max(abs(u1 - 0.5), abs(v1 - 0.5));
    if (box1 < 0.475 && z1 > 0.0 && z1 < 0.998) {
        float shF = tentShadow9(float2(0.5 + u1 * 0.5, v1), z1, 0.502, 0.999);
        return lerp(shF, 1.0, saturate((box1 - 0.39) * 11.76));
    }
    return 1.0;
}

float hash21(float2 p) {
    float2 q = frac(p * float2(123.34, 456.21));
    q = q + dot(q, q + 45.32);
    return frac(q.x * q.y);
}

float valueNoise(float2 p) {
    float2 i = floor(p);
    float2 f = p - i;
    float2 u = f * f * (3.0 - 2.0 * f);
    float a = hash21(i);
    float b = hash21(i + float2(1.0, 0.0));
    float c = hash21(i + float2(0.0, 1.0));
    float d = hash21(i + float2(1.0, 1.0));
    return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}

float4 main(float4 n : TEXCOORD0, float2 uv : TEXCOORD1, float3 wp : TEXCOORD2) : COLOR {
    float3 nrm0 = normalize(n.xyz);
    float tagV = n.w * 255.0;
    float tintIdx = floor(tagV * (1.0 / 16.0) + 0.03);
    float vao = saturate((tagV - tintIdx * 16.0) * (1.0 / 15.0));
    float tintHue = lerp(0.06 + tintIdx * 0.008, 0.12 + (tintIdx - 11.0) * 0.02, step(10.5, tintIdx));
    float3 tintRgb = saturate(abs(frac(tintHue + float3(0.0, 0.6666667, 0.3333333)) * 6.0 - 3.0) - 1.0);
    float3 tintMul = lerp(float3(1.0, 1.0, 1.0), lerp(float3(1.0, 1.0, 1.0), tintRgb, 0.055), step(tintIdx, 14.5));
    float3 albedo0 = tex2D(Albedo, uv).rgb * Tint.rgb * tintMul;

    float3 toEye = EyeFog.xyz - wp;
    float dist = max(length(toEye), 0.001);
    float invDist = 1.0 / dist;

    float groundMask = saturate((nrm0.y - 0.75) * 4.0) * saturate(1.0 - dist * (1.0 / 76.0));
    float wallMask = saturate((0.65 - abs(nrm0.y)) * 2.5) * saturate(1.0 - dist * (1.0 / 54.0));
    float closeMask = saturate(1.0 - dist * (1.0 / 12.0));
    float2 rp1 = float2(wp.x * 0.80 - wp.z * 0.60, wp.x * 0.60 + wp.z * 0.80);
    float2 wuv = float2(wp.x + wp.z, wp.y);
    float n0 = valueNoise(wp.xz * 2.3) - 0.5;
    float n1 = valueNoise(rp1 * 9.5) - 0.5;
    float wn = (valueNoise(wuv * 6.5) - 0.5) * 0.55;

    float grassMask = saturate((albedo0.g - albedo0.b * 1.12) * 5.0) * groundMask;
    float grain = (n0 * 0.24 + n1 * 0.36 * closeMask) * groundMask;
    float grassTuft = (n0 * 0.30 + n1 * 0.38 * closeMask) * grassMask;
    float wallGrain = wn * wallMask;
    float3 albedoG = albedo0 * (1.0 + grain * 0.24 + grassTuft * 0.14 + wallGrain * 0.10);
    float dt1 = tex2D(DetailMap, wp.xz * DetailParams.y).g - 0.5;
    float3 albedo = lerp(albedoG, albedoG * float3(0.86, 1.04, 0.76), grassMask * 0.32) * (1.0 + dt1 * (DetailParams.x * groundMask * (1.0 - grassMask)));
    float3 albLin = albedo * albedo;
    float bumpGain = groundMask + grassMask * 0.35;
    float3 nrmP = normalize(nrm0 + float3(n1 * 0.10 * bumpGain + wallGrain * 0.06, wallGrain * 0.04, (n0 * 0.08 + n1 * 0.12 * closeMask) * bumpGain));

    float3 dpx = ddx(wp);
    float3 dpy = ddy(wp);
    float2 dux = ddx(uv);
    float2 duy = ddy(uv);
    float3 dp2p = dpy.yzx * nrm0.zxy - dpy.zxy * nrm0.yzx;
    float3 dp1p = nrm0.yzx * dpx.zxy - nrm0.zxy * dpx.yzx;
    float3 tT = dp2p * dux.x + dp1p * duy.x;
    float3 tB = dp2p * dux.y + dp1p * duy.y;
    float tInv = 1.0 / sqrt(max(max(dot(tT, tT), dot(tB, tB)), 1e-12));
    float3 tn = tex2D(NormalMap, uv).xyz * 2.0 - 1.0;
    float nmFade = NrmParams.x * saturate(1.0 - dist * (1.0 / 70.0));
    float3 nmW = (tT * tn.x + tB * (tn.y * NrmParams.y)) * tInv + nrm0 * tn.z;
    float3 nrm = normalize(nrmP + (normalize(nmW) - nrm0) * nmFade);

    float3 groundBounce = Ambient.rgb * float3(1.52, 0.98, 0.50);
    float cavAO = lerp(0.68, 1.0, saturate(nrm.y * 0.5 + 0.5));
    float3 hemiAmb = lerp(groundBounce, Ambient.rgb, nrm.y * 0.5 + 0.5) * (cavAO * vao);

    float ndl = dot(nrm, LightDir.xyz);
    float sh = (ndl > -0.05) ? evalSunShadow(wp, nrm) : 0.0;
    float shadowFactor = lerp(0.06, 1.0, sh);
    float diff = saturate(ndl) * shadowFactor * lerp(1.0, vao, 0.40);

    float3 viewDir = toEye * invDist;
    float3 halfV = normalize(LightDir.xyz + viewDir);
    float nh = saturate(dot(nrm, halfV));
    float nh2 = nh * nh;
    float nh4 = nh2 * nh2;
    float nh16 = (nh4 * nh4) * (nh4 * nh4);

    float ndv = saturate(dot(nrm, viewDir));
    float f1 = 1.0 - ndv;
    float f2 = f1 * f1;
    float f4 = f2 * f2;
    float albLum = dot(albedo, float3(0.299, 0.587, 0.114));
    float glassM = saturate((0.54 - albLum) * 2.4) * saturate((albedo.b - albedo.r * 0.88) * 5.0 + 0.28) * saturate((0.45 - abs(nrm.y)) * 3.0);
    float spec = (nh16 * (LightDir.w * 0.42 + groundMask * 0.16) + (nh16 * nh16) * (glassM * 1.15)) * saturate(ndl) * sh;
    float reflWt = (f4 * (0.04 + wallMask * 0.03) + glassM * (0.18 + 0.52 * f2 * f1)) * vao;
    float3 envSky = lerp(float3(0.36, 0.62, 0.90), float3(0.06, 0.24, 0.66), saturate(nrm.y * 0.5 + 0.45));
    float3 linCol = albLin * (hemiAmb + LightCol.rgb * diff) + LightCol.rgb * spec + envSky * reflWt;

    float3 x = linCol * 0.66;
    float3 toned = saturate((x * (x * 2.51 + 0.03)) / (x * (x * 2.43 + 0.59) + 0.14));
    float lum = dot(toned, float3(0.299, 0.587, 0.114));
    float3 graded = sqrt(saturate(lerp(float3(lum, lum, lum), toned, 1.20)));

    float fogDist = max(dist - FogHorizon.w, 0.0) * EyeFog.w;
    float fogAmt = clamp(fogDist / (1.0 + fogDist), 0.0, 0.62);
    float3 rayDir = (wp - EyeFog.xyz) * invDist;
    float sunAlign = saturate(dot(rayDir, LightDir.xyz));
    float sa2 = sunAlign * sunAlign;
    float sa4 = sa2 * sa2;
    float3 fogCol = FogHorizon.rgb + float3(0.32, 0.22, 0.08) * sa4;
    return float4(lerp(graded, fogCol, fogAmt), 1.0);
}
