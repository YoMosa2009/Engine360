// Model/skinned-character shadow-caster vertex shader.
row_major float4x4 WorldLightVP : register(c0);
struct I { float3 p : POSITION; float3 n : NORMAL; float2 uv : TEXCOORD0; };
struct O { float4 p : POSITION; float3 uvz : TEXCOORD0; };
O main(I i) {
    O o;
    float4 cp = mul(float4(i.p, 1.0), WorldLightVP);
    o.p = cp;
    o.uvz = float3(i.uv, cp.z + i.n.x * 0.0);
    return o;
}
