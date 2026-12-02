// M41b GTA V-class character & vehicle shader:
// - Continuous 9-tap sub-pixel tent PCF sun shadow (eliminates staircase self-shadowing on limbs & cars!)
// - Subsurface warm skin-wrap lighting + rim sheen for Lucia/Jason/NPCs (CharParams.x = skinWrap, CharParams.y = rimSheen)
// - Rich Vice City sky/horizon/street clearcoat reflection for vehicles (Ambient.w = clearcoat strength)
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
    // Offset curved character limbs along sun + normal so awnings/buildings cast smooth shade without coarse self-shadow acne!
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
    float3 nrm = normalize(n);
    float4 tex = tex2D(Albedo, uv);
    float3 albedo = tex.rgb * Tint.rgb;

    float3 groundBounce = Ambient.rgb * float3(0.84, 0.77, 0.71);
    float3 hemiAmb = lerp(groundBounce, Ambient.rgb, nrm.y * 0.5 + 0.5);

    float isChar = (CharParams.y > 0.05) ? 1.0 : 0.0;
    float ndl = dot(nrm, LightDir.xyz);
    float sh = evalNearShadow(wp, nrm, isChar);
    float shadowMin = lerp(0.38, 0.52, isChar);
    float shadowFactor = lerp(shadowMin, 1.0, sh);

    // Subsurface skin wrap (CharParams.x > 0 on skin/faces: warm peachy terminator scatter so faces look lifelike)
    float wrapAmt = CharParams.x;
    float diffStd = saturate(ndl * 0.80 + 0.20);
    float diffWrap = saturate((ndl + wrapAmt) / (1.0 + wrapAmt));
    float sssBand = saturate(1.0 - abs(ndl + 0.12) * 3.0) * wrapAmt;
    float3 diffCol = LightCol.rgb * (lerp(diffStd, diffWrap, wrapAmt) * shadowFactor) + float3(0.26, 0.10, 0.06) * sssBand;

    float3 toEye = EyeFog.xyz - wp;
    float dist = max(length(toEye), 0.001);
    float3 viewDir = toEye * (1.0 / dist);
    float3 halfV = normalize(LightDir.xyz + viewDir);
    float nh = saturate(dot(nrm, halfV));
    float nh2 = nh * nh;
    float nh4 = nh2 * nh2;
    float nh8 = nh4 * nh4;
    float nh16 = nh8 * nh8;
    float specTight = (nh16 * nh16) * LightDir.w * saturate(ndl + 0.1) * sh;
    float specBroad = nh8 * (CharParams.z) * saturate(ndl + 0.25) * sh;

    float ndv = saturate(dot(nrm, viewDir));
    float f1 = 1.0 - ndv;
    float f2 = f1 * f1;
    float fresnel = (f2 * f2) * Ambient.w + (f2 * f1) * CharParams.y;

    float3 reflDir = reflect(0.0 - viewDir, nrm);
    float ry = reflDir.y;
    float3 skyDome = lerp(float3(0.78, 0.86, 0.96), float3(0.26, 0.52, 0.88), saturate(ry * 1.6));
    float horizonLine = exp((0.0 - abs(ry - 0.06)) * 18.0);
    float3 envRefl = lerp(float3(0.16, 0.18, 0.22), skyDome, saturate(ry * 5.0 + 0.5)) + float3(0.32, 0.30, 0.26) * horizonLine;
    float reflSun = saturate(dot(reflDir, LightDir.xyz));
    float rs8 = (reflSun * reflSun) * (reflSun * reflSun);
    rs8 = rs8 * rs8;
    envRefl = envRefl + LightCol.rgb * (rs8 * 0.55 * sh);

    float3 lit = albedo * (hemiAmb + diffCol) + envRefl * fresnel + LightCol.rgb * (specTight + specBroad);
    float3 over = max(lit - 0.58, 0.0);
    float3 toned = min(lit, 0.58) + (over / (over + 0.42)) * 0.42;
    float3 punchyRaw = (toned - 0.38) * 1.10 + 0.38;
    float3 punchy = lerp(toned * 0.95, punchyRaw, saturate(toned * 4.5));
    float lum = dot(punchy, float3(0.299, 0.587, 0.114));
    float3 graded = saturate(lerp(float3(lum, lum, lum), punchy, 1.13));
    return float4(graded, tex.a * Tint.w);
}
