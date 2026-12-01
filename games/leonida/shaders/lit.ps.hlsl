// GTA V-class character & vehicle shader: hemisphere bounce, sun specular, Fresnel sky clearcoat, and alpha support.
// Ambient.w = clearcoat Fresnel strength (0.06 for skin/cloth, 0.48 for car paint/glass).
float4 LightDir   : register(c0);
float4 LightCol   : register(c1);
float4 Ambient    : register(c2);
float4 Tint       : register(c3);
float4 EyeFog     : register(c4);
float4 FogHorizon : register(c5);
sampler2D Albedo  : register(s0);

float4 main(float3 n : TEXCOORD0, float2 uv : TEXCOORD1, float3 wp : TEXCOORD2) : COLOR {
    float3 nrm = normalize(n);
    float4 tex = tex2D(Albedo, uv);
    float3 albedo = tex.rgb * Tint.rgb;

    float3 groundBounce = Ambient.rgb * float3(0.76, 0.70, 0.64);
    float3 hemiAmb = lerp(groundBounce, Ambient.rgb, nrm.y * 0.5 + 0.5);

    float ndl = dot(nrm, LightDir.xyz);
    float diff = saturate(ndl * 0.82 + 0.18);

    float3 toEye = EyeFog.xyz - wp;
    float dist = max(length(toEye), 0.001);
    float3 viewDir = toEye * (1.0 / dist);
    float3 halfV = normalize(LightDir.xyz + viewDir);
    float nh = saturate(dot(nrm, halfV));
    float nh2 = nh * nh;
    float nh4 = nh2 * nh2;
    float nh8 = nh4 * nh4;
    float nh16 = nh8 * nh8;
    float spec = (nh16 * nh16) * LightDir.w * saturate(ndl);

    float ndv = saturate(dot(nrm, viewDir));
    float f1 = 1.0 - ndv;
    float f2 = f1 * f1;
    float fresnel = (f2 * f2) * Ambient.w;
    float3 reflSky = lerp(float3(0.45, 0.52, 0.60), float3(0.74, 0.86, 0.98), saturate(nrm.y * 0.65 + 0.35));

    float3 lit = albedo * (hemiAmb + LightCol.rgb * diff) + reflSky * fresnel + LightCol.rgb * spec;
    // M38 filmic shoulder + grade: linear toe below 0.58, rational roll-off above (no hard clip), mid-grey contrast lift, mild saturation.
    float3 over = max(lit - 0.58, 0.0);
    float3 toned = min(lit, 0.58) + (over / (over + 0.42)) * 0.42;
    float3 punchy = (toned - 0.42) * 1.12 + 0.42;
    float lum = dot(punchy, float3(0.299, 0.587, 0.114));
    float3 graded = saturate(lerp(float3(lum, lum, lum), punchy, 1.14));
    return float4(graded, tex.a * Tint.w);
}
