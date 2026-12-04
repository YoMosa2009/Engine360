// Compact 16-byte world-space batch vertex shader (HLSL twin of batch.vert).
// c0-c3 ViewProj (row-major, row vectors: v * M), c4 BatchCenter (xyz = centre, w = uvScale), c5 BatchHalfExt (xyz = halfExt).
row_major float4x4 ViewProj : register(c0);
float4 BatchCenter : register(c4);
float4 BatchHalfExt : register(c5);
struct I { float4 p : POSITION; float4 n : NORMAL; float2 uv : TEXCOORD0; };
struct O { float4 p : POSITION; float4 n : TEXCOORD0; float2 uv : TEXCOORD1; float3 wp : TEXCOORD2; };
O main(I i) {
    O o;
    float3 wp = BatchCenter.xyz + i.p.xyz * BatchHalfExt.xyz;
    o.p = mul(float4(wp, 1.0), ViewProj);
    o.p.z = min(o.p.z + BatchHalfExt.w * o.p.w, o.p.w * 0.99999);
    o.n = float4(i.n.xyz * 2.0 - 1.0, i.n.w);  // M42: w = baked vertex AO
    o.uv = i.uv * BatchCenter.w;
    o.wp = wp;
    return o;
}
