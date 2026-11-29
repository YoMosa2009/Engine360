// Lit, textured mesh. c0-c3 world*view*projection, c4-c7 world (both row-major, row vectors: v * M).
row_major float4x4 WorldViewProj : register(c0);
row_major float4x4 World : register(c4);
struct I { float3 p : POSITION; float3 n : NORMAL; float2 uv : TEXCOORD0; };
struct O { float4 p : POSITION; float3 n : TEXCOORD0; float2 uv : TEXCOORD1; };
O main(I i) {
    O o;
    o.p = mul(float4(i.p, 1), WorldViewProj);
    o.n = mul(float4(i.n, 0), World).xyz;
    o.uv = i.uv;
    return o;
}
