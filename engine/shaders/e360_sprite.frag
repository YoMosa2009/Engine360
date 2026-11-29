// Engine360 built-in: GLSL twin of e360_sprite.ps.hlsl.
#version 450
layout(location = 0) in vec4 vColor;
layout(location = 1) in vec2 vUV;
layout(binding = 0) uniform sampler2D Image;
layout(location = 0) out vec4 outColor;
void main() {
    outColor = texture(Image, vUV) * vColor;
}
