// M61 Vice City coastal sky dome + perspective cumulus wisps + Mie sun glow + dither (HLSL twin of sky.frag).
float4 LightDir   : register(c0);
float4 LightCol   : register(c1);
float4 SkyZenith  : register(c2);
float4 SkyHorizon : register(c3);

float hash21(float2 p) {
    float2 q = frac(p * float2(123.34, 456.21));
    q = q + dot(q, q + 45.32);
    return frac(q.x * q.y);
}
float vnoise(float2 p) {
    float2 i = floor(p);
    float2 f = p - i;
    float2 u = f * f * (3.0 - 2.0 * f);
    float a = hash21(i);
    float b = hash21(i + float2(1.0, 0.0));
    float c = hash21(i + float2(0.0, 1.0));
    float d = hash21(i + float2(1.0, 1.0));
    return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}

float4 main(float2 uv : TEXCOORD0, float3 ray : TEXCOORD1) : COLOR {
    float3 d = normalize(ray);
    float up = saturate(d.y);
    float t1 = sqrt(up);
    float3 sky0 = lerp(SkyHorizon.rgb, SkyZenith.rgb, saturate(t1 * 1.12));
    float hz = 1.0 - up;
    float hz2 = hz * hz;
    float hz4 = hz2 * hz2;
    float sunDot = saturate(dot(d, LightDir.xyz));
    float sd2 = sunDot * sunDot;
    float sd4 = sd2 * sd2;
    float sd8 = sd4 * sd4;
    float sd16 = sd8 * sd8;
    float sd64 = (sd16 * sd16) * (sd16 * sd16);
    float3 warmHz = lerp(float3(0.76, 0.86, 0.95), float3(0.96, 0.87, 0.74), sd2 * 0.65);
    float3 sky1 = lerp(sky0, warmHz, hz4 * 0.48);

    float cDen = 1.0 / (up + 0.16);
    float2 cuv = float2(d.x * cDen, d.z * cDen) * 1.15;
    float cn0 = vnoise(cuv);
    float cn1 = vnoise(cuv * 2.35 + float2(3.7, 1.9));
    float cn2 = vnoise(cuv * 5.10 + float2(1.3, 6.4));
    float cf = cn0 * 0.56 + cn1 * 0.30 + cn2 * 0.14;
    float cBand = saturate((up - 0.03) * 5.0) * saturate(1.0 - hz4 * 0.85);
    float cMask = saturate((cf - 0.53) * 3.1) * cBand;
    float3 cShade = lerp(float3(0.74, 0.81, 0.90), float3(1.00, 0.96, 0.90), saturate(cn1 * 0.75 + sd2 * 0.45));
    float3 skyC = lerp(sky1, cShade, cMask * 0.62);

    float below = saturate((0.0 - d.y) * 6.0);
    float3 sky2 = lerp(skyC, float3(0.42, 0.48, 0.54), below);
    float3 sky3 = sky2 + float3(1.0, 0.90, 0.72) * (sd4 * 0.14 + sd16 * 0.24 + sd64 * 0.85);
    float n = frac(sin(dot(uv, float2(12.9898, 78.233))) * 43758.5453);
    return float4(saturate(sky3 + (n - 0.5) * (1.5 / 255.0)), 1.0);
}
