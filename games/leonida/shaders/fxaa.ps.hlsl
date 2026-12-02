// Console FXAA post-process pass (GTA V 360 style: preserves crisp interior texels, anti-aliases high-contrast edges).
// c0.xy = (1.0 / width, 1.0 / height).
float4 InvScreen : register(c0);
sampler2D SceneTex : register(s0);

float4 main(float2 uv : TEXCOORD0) : COLOR {
    float2 rcp = InvScreen.xy;
    float3 rgbM  = tex2D(SceneTex, uv).rgb;
    float3 rgbNW = tex2D(SceneTex, uv + float2(0.0 - rcp.x, 0.0 - rcp.y) * 0.75).rgb;
    float3 rgbNE = tex2D(SceneTex, uv + float2(rcp.x, 0.0 - rcp.y) * 0.75).rgb;
    float3 rgbSW = tex2D(SceneTex, uv + float2(0.0 - rcp.x, rcp.y) * 0.75).rgb;
    float3 rgbSE = tex2D(SceneTex, uv + float2(rcp.x, rcp.y) * 0.75).rgb;

    float3 lumaW = float3(0.299, 0.587, 0.114);
    float lumaM  = dot(rgbM, lumaW);
    float lumaNW = dot(rgbNW, lumaW);
    float lumaNE = dot(rgbNE, lumaW);
    float lumaSW = dot(rgbSW, lumaW);
    float lumaSE = dot(rgbSE, lumaW);

    float lumaMin = min(lumaM, min(min(lumaNW, lumaNE), min(lumaSW, lumaSE)));
    float lumaMax = max(lumaM, max(max(lumaNW, lumaNE), max(lumaSW, lumaSE)));
    float range = lumaMax - lumaMin;
    if (range < max(0.036, lumaMax * 0.125)) {
        return float4(rgbM, 1.0);
    }

    float dirX = 0.0 - ((lumaNW + lumaNE) - (lumaSW + lumaSE));
    float dirY = (lumaNW + lumaSW) - (lumaNE + lumaSE);
    float dirReduce = max((lumaNW + lumaNE + lumaSW + lumaSE) * (0.25 * 0.125), 1.0 / 128.0);
    float rcpDirMin = 1.0 / (min(abs(dirX), abs(dirY)) + dirReduce);
    float2 dir = clamp(float2(dirX, dirY) * rcpDirMin, float2(-8.0, -8.0), float2(8.0, 8.0)) * rcp;

    float3 rgbA = 0.5 * (
        tex2D(SceneTex, uv + dir * (0.0 - (1.0 / 6.0))).rgb +
        tex2D(SceneTex, uv + dir * (1.0 / 6.0)).rgb
    );
    float3 rgbB = rgbA * 0.5 + 0.25 * (
        tex2D(SceneTex, uv + dir * (0.0 - 0.5)).rgb +
        tex2D(SceneTex, uv + dir * 0.5).rgb
    );
    float lumaB = dot(rgbB, lumaW);
    float useA = (lumaB < lumaMin || lumaB > lumaMax) ? 1.0 : 0.0;
    return float4(lerp(rgbB, rgbA, useA), 1.0);
}
