// Compact 16-byte world-space batch shadow-caster vertex shader.
row_major float4x4 LightViewProj : register(c0);
float4 BatchCenter : register(c4);
float4 BatchHalfExt : register(c5);
struct I { float4 p : POSITION; float4 n : NORMAL; float2 uv : TEXCOORD0; };
struct O { float4 p : POSITION; float3 uvz : TEXCOORD0; };
O main(I i) {
    O o;
    float3 wp = BatchCenter.xyz + i.p.xyz * BatchHalfExt.xyz;
    float4 cp = mul(float4(wp, 1.0), LightViewProj);
    o.p = cp;
    o.uvz = float3(i.uv * BatchCenter.w, cp.z);
    return o;
}
