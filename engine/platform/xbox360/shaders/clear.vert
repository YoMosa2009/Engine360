// match: (360 internal: Clear)
// Full-screen triangle for IDirect3DDevice9::Clear at depth c0.x.
#version 450
layout(location = 0) in vec4 inPos;
layout(location = 0) uniform vec4 Depth;
void main() { gl_Position = vec4(inPos.xy, Depth.x, 1.0); }
