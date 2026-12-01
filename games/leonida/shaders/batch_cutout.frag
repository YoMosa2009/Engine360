// GLSL twin of batch_cutout.ps.hlsl (alpha-cutout / decal shader with Leonida timecycle lighting & haze).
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
    vec4 tex = texture(Albedo, vUV);
    if (tex.a < (0.42 * Tint.w)) discard;
    vec3 nrm = normalize(vN);
    vec3 albedo = tex.rgb * Tint.rgb;

    vec3 groundBounce = Ambient.rgb * vec3(0.80, 0.72, 0.64);
    vec3 hemiAmb = mix(groundBounce, Ambient.rgb, nrm.y * 0.5 + 0.5);

    float ndl = dot(nrm, LightDir.xyz);
    float diff = clamp(ndl * 0.88 + 0.12, 0.0, 1.0) * clamp(ndl * 3.2 + 0.22, 0.0, 1.0);

    vec3 toEye = EyeFog.xyz - vWP;
    float dist = max(length(toEye), 0.001);

    vec3 lit = albedo * (hemiAmb + LightCol.rgb * diff);
    // M38 filmic shoulder + grade: linear toe below 0.58, rational roll-off above (no hard clip), mid-grey contrast lift, mild saturation.
    vec3 over = max(lit - 0.58, 0.0);
    vec3 toned = min(lit, vec3(0.58)) + (over / (over + 0.42)) * 0.42;
    vec3 punchy = (toned - 0.42) * 1.12 + 0.42;
    float lum = dot(punchy, vec3(0.299, 0.587, 0.114));
    vec3 graded = clamp(mix(vec3(lum), punchy, 1.14), 0.0, 1.0);

    float fogDist = max(dist - FogHorizon.w, 0.0) * EyeFog.w;
    float fogAmt = clamp(fogDist / (1.0 + fogDist), 0.0, 0.82);
    vec3 rayDir = (vWP - EyeFog.xyz) * (1.0 / dist);
    float sunAlign = clamp(dot(rayDir, LightDir.xyz), 0.0, 1.0);
    float sa2 = sunAlign * sunAlign;
    float sa4 = sa2 * sa2;
    vec3 fogCol = FogHorizon.rgb + LightCol.rgb * (sa4 * 0.14);
    outColor = vec4(mix(graded, fogCol, fogAmt), tex.a);
}
