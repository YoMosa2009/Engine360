// c0 light direction (towards the light), c1 light colour, c2 ambient, c3 tint. s0 albedo texture.
float4 LightDir : register(c0);
float4 LightCol : register(c1);
float4 Ambient : register(c2);
float4 Tint : register(c3);
sampler2D Albedo : register(s0);
float4 main(float3 n : TEXCOORD0, float2 uv : TEXCOORD1) : COLOR {
    float diffuse = saturate(dot(normalize(n), LightDir.xyz));
    float3 albedo = tex2D(Albedo, uv).rgb * Tint.rgb;
    return float4(albedo * (Ambient.rgb + LightCol.rgb * diffuse), 1);
}
