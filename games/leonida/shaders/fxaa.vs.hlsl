// Fullscreen FXAA vertex shader.
struct I { float3 p : POSITION; float2 uv : TEXCOORD0; };
struct O { float4 p : POSITION; float2 uv : TEXCOORD0; };
O main(I i) {
    O o;
    o.p = float4(i.p.xy, 0.0, 1.0);
    o.uv = i.uv;
    return o;
}
