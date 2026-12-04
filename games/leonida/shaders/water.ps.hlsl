// M61 realistic tropical Atlantic / Biscayne Bay water shader (HLSL twin of water.frag).
// True linear sky reflections (no sRGB double-brightening), deep Atlantic navy-teal body, crisp multi-scale wave normals, sun glitter.
float4 LightDir   : register(c0);
float4 LightCol   : register(c1);
float4 Ambient    : register(c2);
float4 Tint       : register(c3);
float4 EyeFog     : register(c4);
float4 FogHorizon : register(c5);
float4 WaterParam : register(c12);  // z = animation time

float4 main(float3 n : TEXCOORD0, float2 uv : TEXCOORD1, float3 wp : TEXCOORD2) : COLOR {
    float t = WaterParam.z;
    float3 toEye = EyeFog.xyz - wp;
    float dist = max(length(toEye), 0.001);
    float invDist = 1.0 / dist;
    float3 V = toEye * invDist;

    // 5 multi-scale directional wave octaves (visible swells from 120m aerial view + fine wind chop up close)
    float midFade  = 1.0 / (1.0 + dist * 0.0022);
    float fineFade = 1.0 / (1.0 + dist * 0.010);

    float p1 = wp.x * 0.048 + wp.z * 0.031 + t * 0.45;
    float p2 = wp.x * -0.038 + wp.z * 0.064 - t * 0.38;
    float p3 = wp.x * 0.14 - wp.z * 0.11 + t * 0.85;
    float p4 = wp.x * -0.26 - wp.z * 0.22 + t * 1.15;
    float p5 = wp.x * 0.62 + wp.z * -0.49 - t * 1.50;

    float d1 = cos(p1) * 0.085;
    float d2 = cos(p2) * 0.072;
    float d3 = cos(p3) * (0.080 * midFade);
    float d4 = cos(p4) * (0.060 * midFade);
    float d5 = cos(p5) * (0.040 * fineFade);

    float gx = d1 * 0.84 - d2 * 0.51 + d3 * 0.80 - d4 * 0.76 + d5 * 0.78;
    float gz = d1 * 0.54 + d2 * 0.86 - d3 * 0.60 - d4 * 0.65 - d5 * 0.63;
    float3 N = normalize(float3(-gx, 1.0, -gz));

    // True Schlick Fresnel for water (F0 = 0.02)
    float ndv = saturate(dot(N, V));
    float f1 = 1.0 - ndv;
    float f2 = f1 * f1;
    float fresnel = saturate(0.02 + 0.86 * (f2 * f2 * f1));

    // True LINEAR-space sky dome reflection (deep ocean blue zenith -> soft coastal horizon, never neon cyan!)
    float3 R = normalize(N * (2.0 * dot(N, V)) - V);
    float ry = saturate(R.y);
    float3 skyZenith = float3(0.012, 0.048, 0.155);
    float3 skyMid    = float3(0.042, 0.115, 0.245);
    float3 skyHoriz  = float3(0.155, 0.245, 0.355);
    float3 reflSky = lerp(lerp(skyHoriz, skyMid, saturate(ry * 2.8)), skyZenith, saturate((ry - 0.25) * 1.35));
    float rSun = saturate(dot(R, LightDir.xyz));
    float rSun2 = rSun * rSun;
    float rSun4 = rSun2 * rSun2;
    reflSky += float3(0.32, 0.22, 0.11) * (rSun4 * (1.0 - ry * 0.65));

    // Deep Atlantic / Biscayne Bay water body colour (linear space: rich navy-slate with subtle emerald crest scatter)
    float waveCrest = saturate((sin(p1) + sin(p2)) * 0.25 + 0.5);
    float3 deepCol = float3(0.004, 0.020, 0.038);
    float3 shallowScatter = float3(0.010, 0.056, 0.072);
    float sss = saturate(dot(V, -LightDir.xyz) * 0.5 + 0.5) * waveCrest * (1.0 - ndv * 0.45);
    float3 bodyCol = deepCol + shallowScatter * (0.22 + 0.48 * sss) * (Ambient.rgb * 1.1 + LightCol.rgb * 0.16);

    // Crisp sun specular sparkle + warm glitter trail across wave facets
    float3 H = normalize(LightDir.xyz + V);
    float nh = saturate(dot(N, H));
    float nh2 = nh * nh;
    float nh4 = nh2 * nh2;
    float nh8 = nh4 * nh4;
    float nh16 = nh8 * nh8;
    float nh32 = nh16 * nh16;
    float nh128 = (nh32 * nh32) * (nh32 * nh32);
    float3 sunSpec = LightCol.rgb * (nh128 * 3.2 + nh32 * 0.26) * saturate(LightDir.y * 3.0);

    float3 linCol = lerp(bodyCol, reflSky, fresnel) + sunSpec;

    // Exact ACES filmic + sRGB encoding matching batch.ps / sky.ps
    float3 x = linCol * 0.56;
    float3 toned = saturate((x * (x * 2.51 + 0.03)) / (x * (x * 2.43 + 0.59) + 0.14));
    float lum = dot(toned, float3(0.299, 0.587, 0.114));
    float3 graded = sqrt(saturate(lerp(float3(lum, lum, lum), toned, 1.06)));

    // Smooth coastal atmospheric haze blending water cleanly into horizon
    float fogDist = max(dist - FogHorizon.w, 0.0) * EyeFog.w;
    float fogAmt = clamp(fogDist / (1.0 + fogDist), 0.0, 0.72);
    float3 rayDir = (wp - EyeFog.xyz) * invDist;
    float sa = saturate(dot(rayDir, LightDir.xyz));
    float sa2 = sa * sa;
    float3 fogCol = FogHorizon.rgb + float3(0.24, 0.18, 0.10) * (sa2 * sa2);
    return float4(lerp(graded, fogCol, fogAmt), 0.96);
}
