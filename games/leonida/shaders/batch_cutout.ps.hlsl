// Alpha-cutout twin of batch.ps.hlsl for DXT5 foliage, fences, railings, and decals.
float4 LightDir : register(c0);
float4 LightCol : register(c1);
float4 Ambient : register(c2);
float4 Tint : register(c3);
sampler2D Albedo : register(s0);
float4 main(float3 n : TEXCOORD0, float2 uv : TEXCOORD1) : COLOR {
    float4 tex = tex2D(Albedo, uv);
    clip(tex.a - (0.42 * Tint.w));
    float diffuse = saturate(dot(normalize(n), LightDir.xyz));
    float3 albedo = tex.rgb * Tint.rgb;
    return float4(albedo * (Ambient.rgb + LightCol.rgb * diffuse), tex.a);
}
