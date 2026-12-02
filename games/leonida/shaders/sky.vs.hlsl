// Fullscreen quad vertex shader for smooth procedural sky dome and FXAA post-process.
// Input: POSITION (inPos.xy in [-1..1]), TEXCOORD0 (inUV.xy in [0..1]).
// For sky pass: c0..c2 = CamRight*tanHalfFov*aspect, CamUp*tanHalfFov, CamFwd.
float4 SkyBasisX : register(c0);
float4 SkyBasisY : register(c1);
float4 SkyBasisZ : register(c2);
struct I { float3 p : POSITION; float2 uv : TEXCOORD0; };
struct O { float4 p : POSITION; float2 uv : TEXCOORD0; float3 ray : TEXCOORD1; };
O main(I i) {
    O o;
    o.p = float4(i.p.xy, 0.9999, 1.0);
    o.uv = i.uv;
    float sx = i.uv.x * 2.0 - 1.0;
    float sy = 1.0 - i.uv.y * 2.0;
    o.ray = SkyBasisZ.xyz + SkyBasisX.xyz * sx + SkyBasisY.xyz * sy;
    return o;
}
