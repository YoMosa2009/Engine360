// match: (360 internal: Clear)
#version 450
layout(location = 0) out vec4 outColor;
layout(location = 0) uniform vec4 Colour;
void main() { outColor = Colour; }
