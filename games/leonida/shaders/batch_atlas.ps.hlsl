// M61 mid-range & skyline atlas pixel shader (HLSL twin of batch_atlas.frag).
// Adds: baked vertex AO (wp.w), 4-tap far-cascade sun shadow, true linear sRGB lighting,
// warm Vice City golden sun vs cool coastal skylight, and Fresnel sky reflection on glass facades.
float4 LightDir   : register(c0);
float4 LightCol   : register(c1);
float4 Ambient    : register(c2);
float4 Tint       : register(c3);
float4 EyeFog     : register(c4);
float4 FogHorizon : register(c5);
float4 ShFar0     : register(c9);
float4 ShFar1     : register(c10);
float4 ShFar2     : register(c11);
float4 AtlasGrid  : register(c12);
float4 AtlasInner : register(c13);
sampler2D Albedo       : register(s0);
sampler2D ShadowMap    : register(s1);
sampler2D GroundDetail : register(s3);

float tapCmp(float2 uv, float cmpZ) {
    float2 rg = tex2D(ShadowMap, uv).rg;
    return (cmpZ <= (rg.x + rg.y * (1.0 / 255.0))) ? 1.0 : 0.0;
}

float4 main(float4 n : TEXCOORD0, float2 uv : TEXCOORD1, float4 wp4 : TEXCOORD2) : COLOR {
    float slotF = floor(n.w * 255.0 + 0.5);
    float rowF = floor((slotF + 0.5) / AtlasGrid.x);
    float colF = slotF - rowF * AtlasGrid.x;
    float2 uA = frac(uv);
    float2 uB = frac(uv + 0.5) - 0.5;
    float2 fA = fwidth(uA);
    float2 fB = fwidth(uB);
    float2 nearSeam = step(abs(uB), float2(0.085, 0.085));
    float2 pickB = step(fB + 0.000001, fA) * nearSeam;
    float2 uT = lerp(uA, uB, pickB);
    float2 auv = float2(colF, rowF) * AtlasGrid.yz + AtlasInner.xy + uT * AtlasInner.zw;
    float4 tex = tex2D(Albedo, auv);
    clip(tex.a - (0.42 * Tint.w));

    float3 nrm = normalize(n.xyz);
    float3 wp = wp4.xyz;
    float vao = clamp(wp4.w, 0.22, 1.0);
    float3 toEye = EyeFog.xyz - wp;
    float dist = max(length(toEye), 0.001);
    float invDist = 1.0 / dist;
    float3 viewDir = toEye * invDist;
    float isCut = step(0.5, Tint.w);
    float isBlend = step(0.01, Tint.w) * step(Tint.w, 0.25);

    // M61: apply authentic asphalt/concrete micro-grain on mid-range roads & horizontal highway decks
    float flatUp = saturate((nrm.y - 0.72) * 3.6) * (1.0 - isCut) * (1.0 - isBlend);
    float detFade = saturate((280.0 - dist) * (1.0 / 240.0));
    float detS = tex2D(GroundDetail, float2(wp.x, wp.z) * 0.24).g;
    float detMod = 1.0 + (detS - 0.5) * (0.72 * flatUp * detFade);
    float3 albedo = saturate(tex.rgb * Tint.rgb * detMod);
    float3 albLin = albedo * albedo;

    // M61: 4-tap bilinear PCF far-cascade sun shadow on mid-range & city buildings
    float3 wpF = wp + nrm * 0.35 + LightDir.xyz * 0.15;
    float4 pf = float4(wpF, 1.0);
    float u1 = dot(pf, ShFar0);
    float v1 = dot(pf, ShFar1);
    float z1 = dot(pf, ShFar2) - 0.0055;
    float box1 = max(abs(u1 - 0.5), abs(v1 - 0.5));
    float sh = 1.0;
    if (Ambient.w > 0.0001 && box1 < 0.475 && z1 > 0.00001 && z1 < 0.998) {
        float2 stF = float2(0.5 + u1 * 0.5, v1) * float2(1280.0, 720.0) - 0.5;
        float2 bsF = floor(stF);
        float2 frF = stF - bsF;
        float uaF = clamp((bsF.x + 0.5) * (1.0 / 1280.0), 0.502, 0.999);
        float ubF = clamp((bsF.x + 1.5) * (1.0 / 1280.0), 0.502, 0.999);
        float vaF = clamp((bsF.y + 0.5) * (1.0 / 720.0), 0.001, 0.999);
        float vbF = clamp((bsF.y + 1.5) * (1.0 / 720.0), 0.001, 0.999);
        float s00 = tapCmp(float2(uaF, vaF), z1);
        float s10 = tapCmp(float2(ubF, vaF), z1);
        float s01 = tapCmp(float2(uaF, vbF), z1);
        float s11 = tapCmp(float2(ubF, vbF), z1);
        float shRaw = lerp(lerp(s00, s10, frF.x), lerp(s01, s11, frF.x), frF.y);
        sh = lerp(shRaw, 1.0, saturate((box1 - 0.39) * 11.76));
    }

    float3 groundBounce = Ambient.rgb * float3(1.52, 0.98, 0.50);
    float cavAO = lerp(0.68, 1.0, saturate(nrm.y * 0.5 + 0.5));
    float aoEff = lerp(vao * cavAO, lerp(0.65, 1.0, vao), isCut);
    float3 hemiAmb = lerp(groundBounce, Ambient.rgb, nrm.y * 0.5 + 0.5) * aoEff;

    float ndl = dot(nrm, LightDir.xyz);
    float shFac = lerp(0.06, 1.0, sh);
    float diffOpaque = saturate(ndl) * shFac * lerp(1.0, vao, 0.40);
    float diffCut = saturate(ndl * 0.72 + 0.28) * lerp(0.14, 1.0, sh) * lerp(1.0, vao, 0.30);
    float diff = lerp(diffOpaque, diffCut, isCut);

    float3 halfDir = LightDir.xyz + viewDir;
    float nh = saturate(dot(nrm, halfDir * (1.0 / max(length(halfDir), 0.001))));
    float nh2 = nh * nh;
    float nh4 = nh2 * nh2;
    float nh8 = nh4 * nh4;
    float nh16 = nh8 * nh8;
    float nh32 = nh16 * nh16;

    float ndv = saturate(dot(nrm, viewDir));
    float f1 = 1.0 - ndv;
    float f2 = f1 * f1;
    float f3 = f2 * f1;
    float f4 = f2 * f2;
    float wallVert = saturate((0.45 - abs(nrm.y)) * 3.0) * (1.0 - isCut) * (1.0 - isBlend);
    float albLum = dot(albedo, float3(0.299, 0.587, 0.114));
    float coolTone = saturate((albedo.b - albedo.r * 0.88) * 5.0 + 0.28);
    float glassMask = saturate((0.54 - albLum) * 2.4) * coolTone * wallVert;

    float3 reflDir = nrm * (2.0 * dot(nrm, viewDir)) - viewDir;
    float3 skyRefl = lerp(float3(0.36, 0.62, 0.90), float3(0.06, 0.24, 0.66), saturate(reflDir.y * 1.4));
    float reflSun = saturate(dot(reflDir, LightDir.xyz));
    float rs2 = reflSun * reflSun;
    float rs4 = rs2 * rs2;
    float rs16 = (rs4 * rs4) * (rs4 * rs4);
    float3 envCol = lerp(float3(0.10, 0.12, 0.14), skyRefl, saturate(reflDir.y * 3.5 + 0.55)) + LightCol.rgb * (rs16 * 0.55 * sh);
    float reflWt = (f4 * 0.05 + glassMask * (0.20 + 0.56 * f3)) * vao * (1.0 - isCut) * (1.0 - isBlend);
    float spec = (nh16 * (LightDir.w * 0.40) + nh32 * (glassMask * 1.25)) * saturate(ndl) * sh * (1.0 - isCut);

    float3 linCol = albLin * (hemiAmb + LightCol.rgb * diff) + LightCol.rgb * spec + envCol * reflWt;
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
    return float4(lerp(graded, fogCol, fogAmt), lerp(1.0, tex.a, isBlend));
}
