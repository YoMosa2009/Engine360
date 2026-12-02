// Opaque 16-bit RGBA8 shadow depth packer (zero byte-boundary wrap spikes: hi = floor(z*255)/255, lo = frac).
float4 main(float3 uvz : TEXCOORD0) : COLOR {
    float z = clamp(uvz.z, 0.0, 0.9999);
    float zs = z * 255.0;
    float hi = floor(zs);
    float lo = zs - hi;
    return float4(hi * (1.0 / 255.0), lo, z, 1.0);
}
