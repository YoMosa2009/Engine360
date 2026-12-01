// Leonida timecycle world pixel shader: hemisphere sky/ground bounce, warm sun + sheen, and coastal atmospheric haze.
float4 LightDir   : register(c0);
float4 LightCol   : register(c1);
float4 Ambient    : register(c2);
float4 Tint       : register(c3);
float4 EyeFog     : register(c4);
float4 FogHorizon : register(c5);
sampler2D Albedo  : register(s0);

float4 main(float3 n : TEXCOORD0, float2 uv : TEXCOORD1, float3 wp : TEXCOORD2) : COLOR {
    float3 nrm = normalize(n);
    float3 albedo = tex2D(Albedo, uv).rgb * Tint.rgb;

    float3 groundBounce = Ambient.rgb * float3(0.80, 0.72, 0.64);
    float3 hemiAmb = lerp(groundBounce, Ambient.rgb, nrm.y * 0.5 + 0.5);

    float ndl = dot(nrm, LightDir.xyz);
    float diff = saturate(ndl * 0.88 + 0.12) * saturate(ndl * 3.2 + 0.22);

    float3 toEye = EyeFog.xyz - wp;
    float dist = max(length(toEye), 0.001);
    float3 viewDir = toEye * (1.0 / dist);
    float3 halfV = normalize(LightDir.xyz + viewDir);
    float nh = saturate(dot(nrm, halfV));
    float nh2 = nh * nh;
    float nh4 = nh2 * nh2;
    float nh16 = nh4 * nh4;
    nh16 = nh16 * nh16;
    float spec = nh16 * LightDir.w * saturate(ndl);

    float3 lit = albedo * (hemiAmb + LightCol.rgb * diff) + LightCol.rgb * spec;
    // M38 filmic shoulder + grade: linear toe below 0.58, rational roll-off above (no hard clip), mid-grey contrast lift, mild saturation.
    float3 over = max(lit - 0.58, 0.0);
    float3 toned = min(lit, 0.58) + (over / (over + 0.42)) * 0.42;
    float3 punchy = (toned - 0.42) * 1.12 + 0.42;
    float lum = dot(punchy, float3(0.299, 0.587, 0.114));
    float3 graded = saturate(lerp(float3(lum, lum, lum), punchy, 1.14));

    float fogDist = max(dist - FogHorizon.w, 0.0) * EyeFog.w;
    float fogAmt = clamp(fogDist / (1.0 + fogDist), 0.0, 0.82);
    float3 rayDir = (wp - EyeFog.xyz) * (1.0 / dist);
    float sunAlign = saturate(dot(rayDir, LightDir.xyz));
    float sa2 = sunAlign * sunAlign;
    float sa4 = sa2 * sa2;
    float3 fogCol = FogHorizon.rgb + LightCol.rgb * (sa4 * 0.14);
    return float4(lerp(graded, fogCol, fogAmt), 1.0);
}
