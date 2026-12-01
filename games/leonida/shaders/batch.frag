// GLSL twin of batch.ps.hlsl (Leonida timecycle world pixel shader, Xenos xost-clean).
#version 450
layout(location = 0) in vec3 vN;
layout(location = 1) in vec2 vUV;
layout(location = 2) in vec3 vWP;
layout(location = 0) uniform vec4 LightDir;
layout(location = 1) uniform vec4 LightCol;
layout(location = 2) uniform vec4 Ambient;
layout(location = 3) uniform vec4 Tint;
layout(location = 4) uniform vec4 EyeFog;
layout(location = 5) uniform vec4 FogHorizon;
layout(binding = 0) uniform sampler2D Albedo;
layout(location = 0) out vec4 outColor;
void main() {
    vec3 nrm = normalize(vN);
    vec3 albedo = texture(Albedo, vUV).rgb * Tint.rgb;

    vec3 groundBounce = Ambient.rgb * vec3(0.80, 0.72, 0.64);
    vec3 hemiAmb = mix(groundBounce, Ambient.rgb, nrm.y * 0.5 + 0.5);

    float ndl = dot(nrm, LightDir.xyz);
    float diff = clamp(ndl * 0.88 + 0.12, 0.0, 1.0) * clamp(ndl * 3.2 + 0.22, 0.0, 1.0);

    vec3 toEye = EyeFog.xyz - vWP;
    float dist = max(length(toEye), 0.001);
    float invDist = 1.0 / dist;
    vec3 halfDir = LightDir.xyz + toEye * invDist;
    float invHalfLen = 1.0 / max(length(halfDir), 0.001);
    float nh = clamp(dot(nrm, halfDir * invHalfLen), 0.0, 1.0);
    float nh2 = nh * nh;
    float nh4 = nh2 * nh2;
    float nh8 = nh4 * nh4;
    float spec = (nh8 * nh8) * LightDir.w * clamp(ndl, 0.0, 1.0);

    vec3 lit = albedo * (hemiAmb + LightCol.rgb * diff) + LightCol.rgb * spec;
    // M38 filmic shoulder + grade: linear toe below 0.58, rational roll-off above (no hard clip), mid-grey contrast lift, mild saturation.
    vec3 over = max(lit - 0.58, 0.0);
    vec3 toned = min(lit, vec3(0.58)) + (over / (over + 0.42)) * 0.42;
    vec3 punchy = (toned - 0.42) * 1.12 + 0.42;
    float lum = dot(punchy, vec3(0.299, 0.587, 0.114));
    vec3 graded = clamp(mix(vec3(lum), punchy, 1.14), 0.0, 1.0);

    float fogDist = max(dist - FogHorizon.w, 0.0) * EyeFog.w;
    float fogAmt = clamp(fogDist / (1.0 + fogDist), 0.0, 0.82);
    vec3 rayDir = (vWP - EyeFog.xyz) * invDist;
    float sunAlign = clamp(dot(rayDir, LightDir.xyz), 0.0, 1.0);
    float sa2 = sunAlign * sunAlign;
    float sa4 = sa2 * sa2;
    vec3 fogCol = FogHorizon.rgb + LightCol.rgb * (sa4 * 0.14);
    outColor = vec4(mix(graded, fogCol, fogAmt), 1.0);
}
