# Shaders

Each shader is written twice, once per shading language, under the game's `shaders/` folder:

| Stage | HLSL (PC, Direct3D 11, Xbox Series) | GLSL 4.50 (Xbox 360, browser) |
|---|---|---|
| vertex | `<name>.vs.hlsl` | `<name>.vert` |
| pixel | `<name>.ps.hlsl` | `<name>.frag` |

Load them with `e360::vertexShader("<name>")` and `e360::pixelShader("<name>")`. The build fails if a file is missing
its twin. Keep the two versions computing the same thing.

The engine adds its own shaders from `engine/shaders/` to every game (`e360_sprite` for 2D and text, `e360_model` for
`drawModel`). Names starting with `e360_` are reserved for them; they are also good small examples of a pair.

## Binding rules (both languages must agree)

| Thing | HLSL | GLSL |
|---|---|---|
| constant register N (float4) | `float4 X : register(cN);` | `layout(location = N) uniform vec4 X;` |
| matrix in registers N..N+3 | `row_major float4x4 M : register(cN);` | `layout(location = N) uniform mat4 M;` |
| texture on sampler stage N | `sampler2D T : register(sN);` + `tex2D(T, uv)` | `layout(binding = N) uniform sampler2D T;` + `texture(T, uv)` |
| transform a point | `mul(float4(p, 1), M)` | `vec4(p, 1.0) * M` |

Set constants from C++ with `e360::setVertexConstants(N, data, count)` / `setPixelConstants`. Matrices from
`e360/math.h` are row-major with row vectors, so `setVertexConstants(0, m.m, 4)` uploads them directly.

Only `vec4` and `mat4` uniforms are supported in GLSL (the browser converter enforces this). Uniform blocks are not
supported. Use up to 16 samplers.

## Vertex inputs

HLSL uses semantics. GLSL uses fixed locations that follow the D3D9 declaration usage:

| D3DDECLUSAGE | HLSL semantic | GLSL location |
|---|---|---|
| POSITION | `POSITION` | 0 |
| COLOR (index 0) | `COLOR0` | 1 |
| TEXCOORD n | `TEXCOORDn` | 2 + n |
| NORMAL | `NORMAL` | 10 |

Prefer `D3DDECLTYPE_FLOAT1..4` attributes. They read the same on every platform. Byte-packed attributes
(`D3DCOLOR`, `UBYTE4N`) arrive byte-swapped on the Xbox 360: read them as `.zyxw` (D3DCOLOR) in GLSL. On Direct3D 11,
`UBYTE4` and `SHORT2/4` are read as normalized values (0..1 / -1..1), not raw integers.

## Varyings (vertex outputs -> pixel inputs)

- HLSL: the vertex shader returns a struct with `POSITION` plus `TEXCOORDn` members. The pixel shader takes the same
  `TEXCOORDn` values **in the same order**, starting from the first one. Direct3D 11 links them by register.
  The build tool moves the POSITION member to the end of the vertex output struct for you. If the pixel inputs are
  not a prefix of the vertex outputs, the D3D11 backend logs an error naming both shaders and skips the draw.
- GLSL: `layout(location = K) out` in the vertex shader matches `layout(location = K) in` in the fragment shader.

## Pixel output

HLSL returns `float4 : COLOR`. GLSL writes `layout(location = 0) out vec4 outColor;`.

## Xbox 360 specifics

- The compiler is xsdk's xost with this project's math repair. It accepts an SSA-style subset of GLSL: write
  straight-line code with plain functions. Very complex control flow may fail to compile; the build prints the error.
- Add `// e360: conservative` anywhere in a GLSL file to compile it with the optimiser off. Use it for long chains of
  dependent texture reads (post-processing), which showed corruption on hardware in Fortnite360.
- The backend adds the clear shaders (`engine/platform/xbox360/shaders/clear.*`) to every bundle.

## Example pair (samples/hello360/shaders/lit.*)

```hlsl
// lit.vs.hlsl
row_major float4x4 WorldViewProj : register(c0);
row_major float4x4 World : register(c4);
struct I { float3 p : POSITION; float3 n : NORMAL; float2 uv : TEXCOORD0; };
struct O { float4 p : POSITION; float3 n : TEXCOORD0; float2 uv : TEXCOORD1; };
O main(I i) { O o; o.p = mul(float4(i.p, 1), WorldViewProj); o.n = mul(float4(i.n, 0), World).xyz; o.uv = i.uv; return o; }
```

```glsl
// lit.vert
#version 450
layout(location = 0) in vec3 inPos;
layout(location = 10) in vec3 inNormal;
layout(location = 2) in vec2 inUV;
layout(location = 0) uniform mat4 WorldViewProj;
layout(location = 4) uniform mat4 World;
layout(location = 0) out vec3 vN;
layout(location = 1) out vec2 vUV;
void main() { gl_Position = vec4(inPos, 1.0) * WorldViewProj; vN = (vec4(inNormal, 0.0) * World).xyz; vUV = inUV; }
```
