// M61 FXAA 3.11 Quality (GLSL twin of fxaa.ps.hlsl): xost-clean (no unary negate, no helper functions).
#version 450
layout(location = 0) in vec2 vUV;
layout(location = 0) uniform vec4 InvScreen;
layout(binding = 0) uniform sampler2D SceneTex;
layout(location = 0) out vec4 fragColor;

void main() {
    float rx = dot(InvScreen, vec4(1.0, 0.0, 0.0, 0.0));
    float ry = dot(InvScreen, vec4(0.0, 1.0, 0.0, 0.0));
    float nrx = 0.0 - rx;
    float nry = 0.0 - ry;
    vec4 lW4 = vec4(0.299, 0.587, 0.114, 0.0);
    vec4 tM = texture(SceneTex, vUV);
    float lM = dot(tM, lW4);
    vec4 tN = texture(SceneTex, vUV + vec2(0.0, nry));
    vec4 tS = texture(SceneTex, vUV + vec2(0.0,  ry));
    vec4 tW = texture(SceneTex, vUV + vec2(nrx, 0.0));
    vec4 tE = texture(SceneTex, vUV + vec2( rx, 0.0));
    float lN = dot(tN, lW4);
    float lS = dot(tS, lW4);
    float lW = dot(tW, lW4);
    float lE = dot(tE, lW4);
    vec4 bloomNb4 = (tN + tS + tW + tE) * 0.25;

    float lMin = min(lM, min(min(lN, lS), min(lW, lE)));
    float lMax = max(lM, max(max(lN, lS), max(lW, lE)));
    float range = lMax - lMin;
    float doAA = step(max(0.0312, lMax * 0.063), range);

    float lNW = dot(texture(SceneTex, vUV + vec2(nrx, nry)), lW4);
    float lNE = dot(texture(SceneTex, vUV + vec2( rx, nry)), lW4);
    float lSW = dot(texture(SceneTex, vUV + vec2(nrx,  ry)), lW4);
    float lSE = dot(texture(SceneTex, vUV + vec2( rx,  ry)), lW4);

    float lAvg = (2.0 * (lN + lS + lW + lE) + (lNW + lNE + lSW + lSE)) * (1.0 / 12.0);
    float subA = clamp(abs(lAvg - lM) / max(range, 0.0001), 0.0, 1.0);
    float subB = (3.0 - 2.0 * subA) * (subA * subA);
    float subBlend = subB * subB * 0.72;

    float edgeH = abs(lNW - 2.0 * lW + lSW) + 2.0 * abs(lN - 2.0 * lM + lS) + abs(lNE - 2.0 * lE + lSE);
    float edgeV = abs(lNW - 2.0 * lN + lNE) + 2.0 * abs(lW - 2.0 * lM + lE) + abs(lSW - 2.0 * lS + lSE);
    float hFlag = step(edgeV, edgeH);

    float l1 = lW + (lN - lW) * hFlag;
    float l2 = lE + (lS - lE) * hFlag;
    float g1 = abs(l1 - lM);
    float g2 = abs(l2 - lM);
    float s1Flag = step(g2, g1);
    float gradScaled = 0.25 * max(g1, g2);
    float stepSign = 1.0 - 2.0 * s1Flag;
    float stepLen = (rx + (ry - rx) * hFlag) * stepSign;
    float lLocalAvg = 0.5 * ((l2 + (l1 - l2) * s1Flag) + lM);

    vec2 curUv = vUV + vec2(stepLen * 0.5 * (1.0 - hFlag), stepLen * 0.5 * hFlag);
    vec2 off = vec2(rx * hFlag, ry * (1.0 - hFlag));

    // Track scalar search distances directly (avoids vector->scalar extraction in xost)
    float s1 = 1.0;
    float s2 = 1.0;
    float d1 = dot(texture(SceneTex, curUv - off * s1), lW4) - lLocalAvg;
    float d2 = dot(texture(SceneTex, curUv + off * s2), lW4) - lLocalAvg;
    float done1 = step(gradScaled, abs(d1));
    float done2 = step(gradScaled, abs(d2));
    s1 = s1 + 1.5 * (1.0 - done1);
    s2 = s2 + 1.5 * (1.0 - done2);
    float d1b = dot(texture(SceneTex, curUv - off * s1), lW4) - lLocalAvg;
    float d2b = dot(texture(SceneTex, curUv + off * s2), lW4) - lLocalAvg;
    d1 = d1b + (d1 - d1b) * done1;
    d2 = d2b + (d2 - d2b) * done2;
    done1 = step(gradScaled, abs(d1));
    done2 = step(gradScaled, abs(d2));
    s1 = s1 + 2.0 * (1.0 - done1);
    s2 = s2 + 2.0 * (1.0 - done2);
    float d1c = dot(texture(SceneTex, curUv - off * s1), lW4) - lLocalAvg;
    float d2c = dot(texture(SceneTex, curUv + off * s2), lW4) - lLocalAvg;
    d1 = d1c + (d1 - d1c) * done1;
    d2 = d2c + (d2 - d2c) * done2;
    done1 = step(gradScaled, abs(d1));
    done2 = step(gradScaled, abs(d2));
    s1 = s1 + 4.0 * (1.0 - done1);
    s2 = s2 + 4.0 * (1.0 - done2);
    float d1d = dot(texture(SceneTex, curUv - off * s1), lW4) - lLocalAvg;
    float d2d = dot(texture(SceneTex, curUv + off * s2), lW4) - lLocalAvg;
    d1 = d1d + (d1 - d1d) * done1;
    d2 = d2d + (d2 - d2d) * done2;

    float isDir1 = step(s1, s2);
    float distFinal = min(s1, s2);
    float span = max(s1 + s2, 0.0001);
    float edgeBlend = 0.5 - distFinal / span;
    float mSmaller = step(lM, lLocalAvg);
    float dPick = d2 + (d1 - d2) * isDir1;
    float goodSpan = abs(step(dPick, 0.0) - mSmaller);
    float finalBlend = max(edgeBlend * goodSpan, subBlend) * doAA;

    vec2 finalUv = vUV + vec2(stepLen * finalBlend * (1.0 - hFlag), stepLen * finalBlend * hFlag);
    vec4 c4 = texture(SceneTex, finalUv);
    vec4 bHi4 = max(bloomNb4 - vec4(0.76), vec4(0.0));
    c4 = c4 + bHi4 * vec4(0.20, 0.17, 0.12, 0.0);
    vec4 sc4 = c4 * c4 * (vec4(3.0) - c4 * 2.0);
    c4 = mix(c4, sc4, 0.24);
    float gLum = dot(c4, lW4);
    float hiW = clamp((gLum - 0.42) * 1.8, 0.0, 1.0);
    float shW = clamp((0.46 - gLum) * 2.1, 0.0, 1.0);
    c4 = c4 * mix(vec4(1.0), vec4(1.045, 1.015, 0.955, 1.0), hiW);
    c4 = c4 * mix(vec4(1.0), vec4(0.935, 0.975, 1.055, 1.0), shW);
    float cr = dot(c4, vec4(1.0, 0.0, 0.0, 0.0));
    float cg = dot(c4, vec4(0.0, 1.0, 0.0, 0.0));
    float cb = dot(c4, vec4(0.0, 0.0, 1.0, 0.0));
    float cMax = max(cr, max(cg, cb));
    float cMin = min(cr, min(cg, cb));
    float vib = (1.0 - (cMax - cMin)) * 0.18;
    float gLum2 = dot(c4, lW4);
    c4 = mix(vec4(gLum2), c4, 1.0 + vib);
    vec2 vp = vUV * 2.0 - vec2(1.0);
    float vig = 1.0 - clamp(dot(vp, vp) * 0.065, 0.0, 1.0);
    vec4 outC = clamp(c4 * vig, 0.0, 1.0);
    fragColor = vec4(dot(outC, vec4(1.0, 0.0, 0.0, 0.0)),
                     dot(outC, vec4(0.0, 1.0, 0.0, 0.0)),
                     dot(outC, vec4(0.0, 0.0, 1.0, 0.0)), 1.0);
}
