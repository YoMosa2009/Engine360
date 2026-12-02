// GLSL twin of fxaa.ps.hlsl. M41c xost-clean: vector clamp bounds -> min/max, `||`/`?:` -> step() masks.
#version 450
layout(location = 0) in vec2 vUV;
layout(location = 0) uniform vec4 InvScreen;
layout(binding = 0) uniform sampler2D SceneTex;
layout(location = 0) out vec4 outColor;

void main() {
    vec2 rcp = InvScreen.xy;
    vec3 rgbM  = texture(SceneTex, vUV).rgb;
    vec3 rgbNW = texture(SceneTex, vUV + rcp * vec2(-0.75, -0.75)).rgb;
    vec3 rgbNE = texture(SceneTex, vUV + rcp * vec2(0.75, -0.75)).rgb;
    vec3 rgbSW = texture(SceneTex, vUV + rcp * vec2(-0.75, 0.75)).rgb;
    vec3 rgbSE = texture(SceneTex, vUV + rcp * vec2(0.75, 0.75)).rgb;

    vec3 lumaW = vec3(0.299, 0.587, 0.114);
    float lumaM  = dot(rgbM, lumaW);
    float lumaNW = dot(rgbNW, lumaW);
    float lumaNE = dot(rgbNE, lumaW);
    float lumaSW = dot(rgbSW, lumaW);
    float lumaSE = dot(rgbSE, lumaW);

    float lumaMin = min(lumaM, min(min(lumaNW, lumaNE), min(lumaSW, lumaSE)));
    float lumaMax = max(lumaM, max(max(lumaNW, lumaNE), max(lumaSW, lumaSE)));
    float edgeRange = lumaMax - lumaMin;

    float dirX = ((lumaSW + lumaSE) - (lumaNW + lumaNE));
    float dirY = ((lumaNW + lumaSW) - (lumaNE + lumaSE));
    float dirReduce = max((lumaNW + lumaNE + lumaSW + lumaSE) * (0.25 * 0.125), 1.0 / 128.0);
    float rcpDirMin = 1.0 / (min(abs(dirX), abs(dirY)) + dirReduce);
    vec2 rawDir = vec2(dirX, dirY) * rcpDirMin;
    vec2 dir = min(max(rawDir, vec2(-8.0)), vec2(8.0)) * rcp;

    vec3 rgbA = 0.5 * (
        texture(SceneTex, vUV - dir * (1.0 / 6.0)).rgb +
        texture(SceneTex, vUV + dir * (1.0 / 6.0)).rgb
    );
    vec3 rgbB = rgbA * 0.5 + 0.25 * (
        texture(SceneTex, vUV - dir * 0.5).rgb +
        texture(SceneTex, vUV + dir * 0.5).rgb
    );
    float lumaB = dot(rgbB, lumaW);
    float outOfBounds = max(1.0 - step(lumaMin, lumaB), 1.0 - step(lumaB, lumaMax));
    vec3 aaCol = mix(rgbB, rgbA, outOfBounds);
    float doAA = step(max(0.036, lumaMax * 0.125), edgeRange);
    outColor = vec4(mix(rgbM, aaCol, doAA), 1.0);
}
