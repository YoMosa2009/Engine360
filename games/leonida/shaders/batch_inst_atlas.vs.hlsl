// M61 GPU-instanced atlas vertex shader (HLSL twin of batch_inst_atlas.vert).
// Preserves baked vertex AO from POSITION.w into TEXCOORD2.w for batch_atlas pixel shader.
row_major float4x4 ViewProj : register(c0);
float4 BatchCenter : register(c4);
float4 BatchHalfExt : register(c5);
struct I {
    float4 p  : POSITION;
    float4 n  : NORMAL;
    float2 uv : TEXCOORD0;
    float4 r0 : TEXCOORD1;
    float4 r1 : TEXCOORD2;
    float4 r2 : TEXCOORD3;
};
struct O { float4 p : POSITION; float4 n : TEXCOORD0; float2 uv : TEXCOORD1; float4 wp : TEXCOORD2; };
O main(I i) {
    O o;
    float3 lp = BatchCenter.xyz + i.p.xyz * BatchHalfExt.xyz;
    float4 lp4 = float4(lp, 1.0);
    float3 wp = float3(dot(lp4, i.r0), dot(lp4, i.r1), dot(lp4, i.r2));
    float3 ln = i.n.xyz * 2.0 - 1.0;
    float3 wn = normalize(float3(dot(ln, i.r0.xyz), dot(ln, i.r1.xyz), dot(ln, i.r2.xyz)));
    float vao = (i.p.w > 0.05) ? saturate(i.p.w) : 1.0;
    o.p = mul(float4(wp, 1.0), ViewProj);
    o.n = float4(wn, i.n.w);
    o.uv = i.uv * BatchCenter.w;
    o.wp = float4(wp, vao);
    return o;
}
