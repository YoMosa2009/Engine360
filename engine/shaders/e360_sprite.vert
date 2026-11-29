// Engine360 built-in: GLSL twin of e360_sprite.vs.hlsl.
#version 450
layout(location = 0) in vec2 inPos;
layout(location = 1) in vec4 inColor;
layout(location = 2) in vec2 inUV;
layout(location = 0) uniform mat4 Projection;
layout(location = 0) out vec4 vColor;
layout(location = 1) out vec2 vUV;
void main() {
    gl_Position = vec4(inPos, 0.0, 1.0) * Projection;
    vColor = inColor;
    vUV = inUV;
}
