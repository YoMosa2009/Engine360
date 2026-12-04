// M61 FXAA 3.11 Quality (HLSL twin of fxaa.frag): full 3x3 neighborhood + subpixel AA + bidirectional edge search.
// Smooths stair-stepped building silhouettes, railings, highway barriers, and subpixel facade shimmer.
// c0.xy = (1.0 / width, 1.0 / height).
float4 InvScreen : register(c0);
sampler2D SceneTex : register(s0);

float lumaOf(float3 c) { return dot(c, float3(0.299, 0.587, 0.114)); }


float3 viceFilmicGrade(float3 c, float3 bloomNb, float2 uv) {
    // 1) Soft sunlit atmospheric bloom on bright highlights (zero extra fetches: reuses 4 FXAA neighbors!)
    float3 bHi = max(bloomNb - float3(0.76, 0.76, 0.76), float3(0.0, 0.0, 0.0));
    c = c + bHi * float3(0.20, 0.17, 0.12);
    // 2) Filmic S-curve contrast (deepens stale shadows, makes sunlit architecture pop!)
    float3 sc = c * c * (3.0 - 2.0 * c);
    c = lerp(c, sc, 0.24);
    // 3) GTA V/VI Miami warm-highlight / cool-shadow split-toning
    float lum = dot(c, float3(0.299, 0.587, 0.114));
    float hiW = saturate((lum - 0.42) * 1.8);
    float shW = saturate((0.46 - lum) * 2.1);
    c *= lerp(float3(1.0, 1.0, 1.0), float3(1.045, 1.015, 0.955), hiW);
    c *= lerp(float3(1.0, 1.0, 1.0), float3(0.935, 0.975, 1.055), shW);
    // 4) Natural vibrance (boosts dull greys/foliage/water without clipping vivid reds!)
    float cMax = max(c.r, max(c.g, c.b));
    float cMin = min(c.r, min(c.g, c.b));
    float sat = cMax - cMin;
    float vib = (1.0 - sat) * 0.18;
    float lum2 = dot(c, float3(0.299, 0.587, 0.114));
    c = lerp(float3(lum2, lum2, lum2), c, 1.0 + vib);
    // 5) Subtle cinematic Miami lens vignette
    float2 vp = uv * 2.0 - 1.0;
    float vig = 1.0 - saturate(dot(vp, vp) * 0.065);
    return saturate(c * vig);
}

float4 main(float2 uv : TEXCOORD0) : COLOR {
    float2 rcp = InvScreen.xy;
    float3 rgbM  = tex2D(SceneTex, uv).rgb;
    float3 rgbN  = tex2D(SceneTex, uv + float2(0.0, -rcp.y)).rgb;
    float3 rgbS  = tex2D(SceneTex, uv + float2(0.0,  rcp.y)).rgb;
    float3 rgbW  = tex2D(SceneTex, uv + float2(-rcp.x, 0.0)).rgb;
    float3 rgbE  = tex2D(SceneTex, uv + float2( rcp.x, 0.0)).rgb;
    float3 bloomNb = (rgbN + rgbS + rgbW + rgbE) * 0.25;

    float lM = lumaOf(rgbM);
    float lN = lumaOf(rgbN);
    float lS = lumaOf(rgbS);
    float lW = lumaOf(rgbW);
    float lE = lumaOf(rgbE);

    float lMin = min(lM, min(min(lN, lS), min(lW, lE)));
    float lMax = max(lM, max(max(lN, lS), max(lW, lE)));
    float range = lMax - lMin;
    if (range < max(0.0312, lMax * 0.063)) {
        return float4(viceFilmicGrade(rgbM, bloomNb, uv), 1.0);
    }

    float lNW = lumaOf(tex2D(SceneTex, uv + float2(-rcp.x, -rcp.y)).rgb);
    float lNE = lumaOf(tex2D(SceneTex, uv + float2( rcp.x, -rcp.y)).rgb);
    float lSW = lumaOf(tex2D(SceneTex, uv + float2(-rcp.x,  rcp.y)).rgb);
    float lSE = lumaOf(tex2D(SceneTex, uv + float2( rcp.x,  rcp.y)).rgb);

    // Subpixel aliasing blend (kills 1-pixel shimmer on cranes, railings, window grids)
    float lAvg = (2.0 * (lN + lS + lW + lE) + (lNW + lNE + lSW + lSE)) * (1.0 / 12.0);
    float subA = saturate(abs(lAvg - lM) / max(range, 0.0001));
    float subB = (-2.0 * subA + 3.0) * (subA * subA);
    float subBlend = subB * subB * 0.72;

    // Edge orientation (horizontal vs vertical)
    float edgeH = abs(lNW - 2.0 * lW + lSW) + 2.0 * abs(lN - 2.0 * lM + lS) + abs(lNE - 2.0 * lE + lSE);
    float edgeV = abs(lNW - 2.0 * lN + lNE) + 2.0 * abs(lW - 2.0 * lM + lE) + abs(lSW - 2.0 * lS + lSE);
    bool isHoriz = (edgeH >= edgeV);

    float l1 = isHoriz ? lN : lW;
    float l2 = isHoriz ? lS : lE;
    float g1 = abs(l1 - lM);
    float g2 = abs(l2 - lM);
    bool steep1 = (g1 >= g2);
    float gradScaled = 0.25 * max(g1, g2);
    float stepLen = isHoriz ? rcp.y : rcp.x;
    if (steep1) stepLen = -stepLen;
    float lLocalAvg = 0.5 * ((steep1 ? l1 : l2) + lM);

    float2 curUv = uv;
    if (isHoriz) curUv.y += stepLen * 0.5;
    else         curUv.x += stepLen * 0.5;
    float2 off = isHoriz ? float2(rcp.x, 0.0) : float2(0.0, rcp.y);

    // 4-step bidirectional edge-end search (span up to 10 px for smooth diagonals)
    float2 uv1 = curUv - off;
    float2 uv2 = curUv + off;
    float d1 = lumaOf(tex2D(SceneTex, uv1).rgb) - lLocalAvg;
    float d2 = lumaOf(tex2D(SceneTex, uv2).rgb) - lLocalAvg;
    bool done1 = abs(d1) >= gradScaled;
    bool done2 = abs(d2) >= gradScaled;
    if (!done1) { uv1 -= off * 1.5; d1 = lumaOf(tex2D(SceneTex, uv1).rgb) - lLocalAvg; done1 = abs(d1) >= gradScaled; }
    if (!done2) { uv2 += off * 1.5; d2 = lumaOf(tex2D(SceneTex, uv2).rgb) - lLocalAvg; done2 = abs(d2) >= gradScaled; }
    if (!done1) { uv1 -= off * 2.0; d1 = lumaOf(tex2D(SceneTex, uv1).rgb) - lLocalAvg; done1 = abs(d1) >= gradScaled; }
    if (!done2) { uv2 += off * 2.0; d2 = lumaOf(tex2D(SceneTex, uv2).rgb) - lLocalAvg; done2 = abs(d2) >= gradScaled; }
    if (!done1) { uv1 -= off * 4.0; d1 = lumaOf(tex2D(SceneTex, uv1).rgb) - lLocalAvg; }
    if (!done2) { uv2 += off * 4.0; d2 = lumaOf(tex2D(SceneTex, uv2).rgb) - lLocalAvg; }

    float dist1 = isHoriz ? (uv.x - uv1.x) : (uv.y - uv1.y);
    float dist2 = isHoriz ? (uv2.x - uv.x) : (uv2.y - uv.y);
    bool isDir1 = (dist1 < dist2);
    float distFinal = min(dist1, dist2);
    float span = max(dist1 + dist2, 0.0001);
    float edgeBlend = 0.5 - distFinal / span;
    bool mSmaller = (lM < lLocalAvg);
    bool goodSpan = ((isDir1 ? d1 : d2) < 0.0) != mSmaller;
    float finalBlend = max(goodSpan ? edgeBlend : 0.0, subBlend);

    float2 finalUv = uv;
    if (isHoriz) finalUv.y += stepLen * finalBlend;
    else         finalUv.x += stepLen * finalBlend;
    float3 aaCol = tex2D(SceneTex, finalUv).rgb;
    return float4(viceFilmicGrade(aaCol, bloomNb, uv), 1.0);
}
