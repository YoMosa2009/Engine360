// Engine360 built-in: model pixel shader. c0 direction towards the light, c1 light colour, c2 ambient,
// c3 material colour (rgb) and alpha-test threshold (a; 0 = off). s0 base-colour texture.
float4 LightDir : register(c0);
float4 LightCol : register(c1);
float4 Ambient : register(c2);
float4 Material : register(c3);
sampler2D BaseColor : register(s0);
float4 main(float3 n : TEXCOORD0, float2 uv : TEXCOORD1) : COLOR {
    float4 albedo = tex2D(BaseColor, uv);
    clip(albedo.a - Material.a);
    float diffuse = saturate(dot(normalize(n), LightDir.xyz));
    return float4(albedo.rgb * Material.rgb * (Ambient.rgb + LightCol.rgb * diffuse), 1);
}
