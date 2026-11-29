// Engine360 built-in: 2D sprites and text (engine/src/draw2d.cpp). c0-c3 pixel-space projection (row-major).
row_major float4x4 Projection : register(c0);
struct I { float2 p : POSITION; float4 c : COLOR0; float2 uv : TEXCOORD0; };
struct O { float4 c : COLOR0; float2 uv : TEXCOORD0; float4 p : POSITION; };
O main(I i) {
    O o;
    o.p = mul(float4(i.p, 0, 1), Projection);
    o.c = i.c;
    o.uv = i.uv;
    return o;
}
