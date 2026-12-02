// Alpha-cutout 16-bit RGBA8 shadow depth packer for palms, trees, awnings, and railings.
sampler2D Albedo : register(s0);
float4 main(float3 uvz : TEXCOORD0) : COLOR {
    float a = tex2D(Albedo, uvz.xy).a;
    clip(a - 0.42);
    float z = clamp(uvz.z, 0.0, 0.9999);
    float zs = z * 255.0;
    float hi = floor(zs);
    float lo = zs - hi;
    return float4(hi * (1.0 / 255.0), lo, z, 1.0);
}
