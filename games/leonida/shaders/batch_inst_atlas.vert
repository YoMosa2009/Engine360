// M61 GPU-instanced atlas vertex shader (GLSL twin of batch_inst_atlas.vs.hlsl).
// Preserves baked vertex AO from inPos.w into vWP.w for batch_atlas pixel shader.
#version 450
layout(location = 0) in vec4 inPos;
layout(location = 10) in vec4 inNormal;
layout(location = 2) in vec2 inUV;
layout(location = 3) in vec4 instR0;
layout(location = 4) in vec4 instR1;
layout(location = 5) in vec4 instR2;
layout(location = 0) uniform mat4 ViewProj;
layout(location = 4) uniform vec4 BatchCenter;
layout(location = 5) uniform vec4 BatchHalfExt;
layout(location = 0) out vec4 vN;
layout(location = 1) out vec2 vUV;
layout(location = 2) out vec4 vWP;
void main() {
    vec3 lp = BatchCenter.xyz + inPos.xyz * BatchHalfExt.xyz;
    vec4 lp4 = vec4(lp, 1.0);
    vec3 wp = vec3(dot(lp4, instR0), dot(lp4, instR1), dot(lp4, instR2));
    vec3 ln = inNormal.xyz * 2.0 - 1.0;
    vec3 wn = normalize(vec3(dot(ln, instR0.xyz), dot(ln, instR1.xyz), dot(ln, instR2.xyz)));
    float vao = mix(1.0, clamp(inPos.w, 0.0, 1.0), step(0.05, inPos.w));
    gl_Position = vec4(wp, 1.0) * ViewProj;
    vN = vec4(wn, inNormal.w);
    vUV = inUV * BatchCenter.w;
    vWP = vec4(wp, vao);
}
