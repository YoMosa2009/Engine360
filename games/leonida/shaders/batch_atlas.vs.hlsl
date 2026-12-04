// M61 compact batch vertex shader for atlas batches (HLSL twin of batch_atlas.vert).
// c0-c3 ViewProj, c4 BatchCenter (w = uvScale), c5 BatchHalfExt.
// NORMAL.w = atlas slot / 255; POSITION.w (SHORT4N high 16 bits of w[1]) = baked vertex AO.
row_major float4x4 ViewProj : register(c0);
float4 BatchCenter : register(c4);
float4 BatchHalfExt : register(c5);
struct I { float4 p : POSITION; float4 n : NORMAL; float2 uv : TEXCOORD0; };
struct O { float4 p : POSITION; float4 n : TEXCOORD0; float2 uv : TEXCOORD1; float4 wp : TEXCOORD2; };
O main(I i) {
    O o;
    float3 wp = BatchCenter.xyz + i.p.xyz * BatchHalfExt.xyz;
    float vao = (i.p.w > 0.05) ? saturate(i.p.w) : 1.0;
    o.p = mul(float4(wp, 1.0), ViewProj);
    o.p.z = min(o.p.z + BatchHalfExt.w * o.p.w, o.p.w * 0.99999);
    o.n = float4(i.n.xyz * 2.0 - 1.0, i.n.w);
    o.uv = i.uv * BatchCenter.w;
    o.wp = float4(wp, vao);
    return o;
}
