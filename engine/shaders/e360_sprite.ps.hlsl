// Engine360 built-in: sprite/text pixel shader. s0 texture (white for solid rectangles), times the vertex colour.
sampler2D Image : register(s0);
float4 main(float4 c : COLOR0, float2 uv : TEXCOORD0) : COLOR {
    return tex2D(Image, uv) * c;
}
