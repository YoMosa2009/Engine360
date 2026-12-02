// Smooth per-pixel Vice City coastal sky dome + Mie solar aureole + sun disc + anti-banding dither.
float4 LightDir   : register(c0);
float4 LightCol   : register(c1);
float4 SkyZenith  : register(c2);
float4 SkyHorizon : register(c3);
float4 main(float2 uv : TEXCOORD0, float3 ray : TEXCOORD1) : COLOR {
    float3 d = normalize(ray);
    float up = saturate(d.y);
    float t1 = sqrt(up);
    float3 sky = lerp(SkyHorizon.rgb, SkyZenith.rgb, saturate(t1 * 1.08));
    // Warm tropical coastal mist right along the horizon line
    float hz = 1.0 - up;
    float hz2 = hz * hz;
    float hz4 = hz2 * hz2;
    sky = lerp(sky, float3(0.76, 0.84, 0.92), hz4 * 0.42);
    // Below-horizon ground bounce fallback
    float below = saturate((0.0 - d.y) * 6.0);
    sky = lerp(sky, float3(0.46, 0.50, 0.55), below);
    // Solar Mie glow + crisp sun disc
    float sunDot = saturate(dot(d, LightDir.xyz));
    float sd2 = sunDot * sunDot;
    float sd8 = (sd2 * sd2) * (sd2 * sd2);
    float sd64 = (sd8 * sd8) * (sd8 * sd8);
    sky = sky + LightCol.rgb * (sd8 * 0.22 + sd64 * 0.65);
    // Sub-LSB ordered hash dither to eliminate 8-bit sky gradient banding completely
    float n = frac(sin(dot(uv, float2(12.9898, 78.233))) * 43758.5453);
    sky = sky + (n - 0.5) * (1.5 / 255.0);
    return float4(saturate(sky), 1.0);
}
