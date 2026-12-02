// M42 far-skyline atlas pixel shader (HLSL twin of batch_atlas.frag).
// Per-vertex atlas slot in n.w; tiled UVs wrapped per slot with a seam-free choice between frac(uv) and
// frac(uv + 0.5) - 0.5 per axis (the one with the smaller fwidth), so hardware mip selection stays correct.
// Tint.w: 0 = opaque, 1 = cutout (alpha test 0.42). No shadow taps: skyline is outside both cascades.
float4 LightDir   : register(c0);
float4 LightCol   : register(c1);
float4 Ambient    : register(c2);
float4 Tint       : register(c3);
float4 EyeFog     : register(c4);
float4 FogHorizon : register(c5);
float4 AtlasGrid  : register(c12);  // x slots per row, yz slot size in atlas UV
float4 AtlasInner : register(c13);  // xy gutter offset in atlas UV, zw inner size in atlas UV
sampler2D Albedo  : register(s0);

float4 main(float4 n : TEXCOORD0, float2 uv : TEXCOORD1, float3 wp : TEXCOORD2) : COLOR {
    float slotF = floor(n.w * 255.0 + 0.5);
    float rowF = floor((slotF + 0.5) / AtlasGrid.x);
    float colF = slotF - rowF * AtlasGrid.x;
    float2 uA = frac(uv);
    float2 uB = frac(uv + 0.5) - 0.5;
    float2 fA = fwidth(uA);
    float2 fB = fwidth(uB);
    float2 pickB = step(fB + 0.000001, fA);
    float2 uT = lerp(uA, uB, pickB);
    float2 auv = float2(colF, rowF) * AtlasGrid.yz + AtlasInner.xy + uT * AtlasInner.zw;
    float4 tex = tex2D(Albedo, auv);
    clip(tex.a - (0.42 * Tint.w));

    float3 nrm = normalize(n.xyz);
    float3 albedo = tex.rgb * Tint.rgb;
    float3 toEye = EyeFog.xyz - wp;
    float dist = max(length(toEye), 0.001);
    float invDist = 1.0 / dist;
    float isCut = step(0.5, Tint.w);

    float3 groundBounce = Ambient.rgb * float3(0.82, 0.75, 0.68);
    float cavAO = lerp(0.86, 1.0, saturate(nrm.y * 0.45 + 0.55));
    float3 hemiAmb = lerp(groundBounce, Ambient.rgb, nrm.y * 0.5 + 0.5) * lerp(cavAO, 1.0, isCut);

    float ndl = dot(nrm, LightDir.xyz);
    float diffOpaque = saturate(ndl * 0.88 + 0.12) * saturate(ndl * 3.2 + 0.22);
    float diffCut = saturate(ndl * 0.78 + 0.22);
    float diff = lerp(diffOpaque, diffCut, isCut);

    float3 halfDir = LightDir.xyz + toEye * invDist;
    float nh = saturate(dot(nrm, halfDir * (1.0 / max(length(halfDir), 0.001))));
    float nh2 = nh * nh;
    float nh4 = nh2 * nh2;
    float nh8 = nh4 * nh4;
    float spec = (nh8 * nh8) * LightDir.w * saturate(ndl) * (1.0 - isCut);

    float3 lit = albedo * (hemiAmb + LightCol.rgb * diff) + LightCol.rgb * spec;
    float3 over = max(lit - 0.58, 0.0);
    float3 toned = min(lit, 0.58) + (over / (over + 0.42)) * 0.42;
    float3 punchyRaw = (toned - 0.38) * 1.10 + 0.38;
    float3 punchy = lerp(toned * 0.94, punchyRaw, saturate(toned * 4.5));
    float lum = dot(punchy, float3(0.299, 0.587, 0.114));
    float3 graded = saturate(lerp(float3(lum, lum, lum), punchy, 1.14));

    float fogDist = max(dist - FogHorizon.w, 0.0) * EyeFog.w;
    float fogAmt = clamp(fogDist / (1.0 + fogDist), 0.0, 0.82);
    float3 rayDir = (wp - EyeFog.xyz) * invDist;
    float sunAlign = saturate(dot(rayDir, LightDir.xyz));
    float sa2 = sunAlign * sunAlign;
    float sa4 = sa2 * sa2;
    float3 fogCol = FogHorizon.rgb + LightCol.rgb * (sa4 * 0.14);
    float isBlend = step(0.01, Tint.w) * step(Tint.w, 0.25);
    return float4(lerp(graded, fogCol, fogAmt), lerp(1.0, tex.a, isBlend));
}
