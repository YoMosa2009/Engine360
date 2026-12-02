// Engine360 drawing helpers (v0.2): textures and models from files, 2D sprites, text.
// Works on every platform (PC D3D9, Xbox 360, browser, Direct3D 11 / Xbox Series). See docs/API.md.
//
//   IDirect3DTexture9* logo = e360::loadTexture("textures/logo.dds");   // tools/e360_assets.py makes .dds
//   e360::Model* ship = e360::loadModel("models/ship.e3m");              // ... and .e3m from .obj / .gltf / .glb
//   // in Game::render():
//   e360::drawModel(ship, world, viewProj);
//   e360::begin2D();
//   e360::drawSprite(logo, 40, 40, 256, 128);
//   e360::drawText(40, 200, "SCORE 1200", e360::rgba(255, 220, 0));
//   e360::end2D();
#pragma once
#include <e360/e360.h>
#include <e360/math.h>

namespace e360 {

// ---- Colours: 0xAARRGGBB, the same as D3DCOLOR.
constexpr uint32_t rgba(unsigned r, unsigned g, unsigned b, unsigned a = 255) {
    return (uint32_t(a & 255) << 24) | (uint32_t(r & 255) << 16) | (uint32_t(g & 255) << 8) | uint32_t(b & 255);
}
constexpr uint32_t White = 0xFFFFFFFFu, Black = 0xFF000000u;

// ---- Textures from files.
// .dds files: DXT1, DXT5, 32-bit A8R8G8B8 / X8R8G8B8, L8 and A8L8, with their mipmaps. Make them from PNG/JPG/TGA
// with tools/e360_assets.py (tools/build.sh runs it on <game>/assets; or: e360_assets.py texture in.png out.dds).
// Results are cached by path, owned by the engine and released when the game exits; nullptr (and a log line) on error.
struct TextureInfo { int width = 0, height = 0, levels = 0; D3DFORMAT format = D3DFMT_UNKNOWN; };
IDirect3DTexture9* loadTexture(const char* relative, TextureInfo* info = nullptr);
IDirect3DTexture9* loadTextureFromMemory(const void* dds, size_t bytes, TextureInfo* info = nullptr);  // not cached
bool textureInfo(IDirect3DTexture9* texture, TextureInfo& info);  // for textures made by the engine's loaders
// Releases a texture made by loadTexture/loadTextureFromMemory now (texture streaming) and forgets its cache entry,
// so a later loadTexture of the same path reloads it. The caller must make sure the GPU no longer reads it.
void releaseTexture(IDirect3DTexture9* texture);
IDirect3DTexture9* whiteTexture();  // 4x4 opaque white

// ---- 2D: sprites, rectangles, lines and text in pixels, (0,0) = top-left of the screen.
// Call begin2D() in Game::render() after the 3D scene, draw, then end2D(). Draws are batched (one draw call per run
// of the same texture and blend mode); draw order is kept. begin2D sets render states (no depth, no culling, alpha
// blending) and does not restore them.
enum class Blend { Alpha, Additive, Opaque };
void begin2D();
void end2D();
unsigned draw2DCallCount();           // cumulative submitted 2D batches
void setBlend(Blend mode);           // default Alpha (reset by begin2D)
void setSpriteFilter(bool linear);   // default true; false = point sampling (pixel art); reset by begin2D

struct Sprite {
    float x = 0, y = 0, w = 0, h = 0;            // destination rectangle (before rotation)
    float u0 = 0, v0 = 0, u1 = 1, v1 = 1;        // source rectangle in texture coordinates (atlas frames)
    uint32_t color = White;                      // multiplies the texture
    float rotation = 0;                          // radians, clockwise on screen, about the origin below
    float originX = 0.5f, originY = 0.5f;        // pivot as a fraction of w/h
};
void drawSprite(IDirect3DTexture9* texture, const Sprite& sprite);
void drawSprite(IDirect3DTexture9* texture, float x, float y, float w, float h, uint32_t color = White);
// A frame of a sprite sheet: cols x rows equal cells, frame numbered left-to-right, top-to-bottom.
void drawSpriteFrame(IDirect3DTexture9* sheet, int cols, int rows, int frame, float x, float y, float w, float h,
                     uint32_t color = White);
void drawRect(float x, float y, float w, float h, uint32_t color);
void drawRectOutline(float x, float y, float w, float h, float thickness, uint32_t color);
void drawLine(float x0, float y0, float x1, float y1, float thickness, uint32_t color);

// ---- Text. defaultFont() is built in (ASCII 32-126, a 5x7 pixel font in a 6x8 cell, drawn 2x: each character is
// 12x16 pixels at scale 1, always point-sampled so it stays crisp). loadFont reads .e3f fonts that tools/e360_assets.py
// makes from a TrueType/OpenType file. Text is ASCII/Latin-1 bytes; '\n' starts a new line; missing characters
// draw as '?'. x, y is the top-left of the first line.
struct Font;
Font* defaultFont();
Font* loadFont(const char* relative);           // cached by path; nullptr (and a log line) on error
float lineHeight(const Font* font, float scale = 1);
Vec2 measureText(const Font* font, const char* text, float scale = 1);
void drawText(const Font* font, float x, float y, const char* text, uint32_t color = White, float scale = 1);
void drawText(float x, float y, const char* text, uint32_t color = White, float scale = 1);  // default font
void drawTextf(float x, float y, uint32_t color, const char* format, ...);                   // default font, printf

// ---- Static models (.e3m, made by tools/e360_assets.py from .obj, .gltf or .glb).
// One vertex/index buffer per model, one draw per part. Each part has a base-colour texture (or white) and colour.
struct ModelPart {
    unsigned firstIndex = 0, indexCount = 0;
    IDirect3DTexture9* texture = nullptr;  // never null (white when the material has no texture)
    Vec4 color{1, 1, 1, 1};                // material base colour (rgb used)
    bool alphaTest = false;                // texture alpha below 0.5 is cut out (leaves, fences)
};
struct Model {
    IDirect3DVertexBuffer9* vertices = nullptr;
    IDirect3DIndexBuffer9* indices = nullptr;
    unsigned vertexCount = 0, indexCount = 0;
    bool index32 = false;
    std::vector<ModelPart> parts;
    Vec3 boundsMin, boundsMax;                // model space
    Vec3 center; float radius = 0;            // bounding sphere, for culling
};
Model* loadModel(const char* relative);       // cached by path; nullptr (and a log line) on error

struct Light {
    Vec3 direction{0.45f, 0.8f, 0.4f};        // towards the light (normalised by setLight)
    Vec3 color{0.9f, 0.85f, 0.75f};
    Vec3 ambient{0.35f, 0.4f, 0.5f};
};
void setLight(const Light& light);
// Draws with the built-in lit shader. Sets depth test/write on, back-face culling, blending off, and its own vertex
// declaration and shaders (they stay set afterwards). tint multiplies each part's colour.
void drawModel(const Model* model, const Mat4& world, const Mat4& viewProj, Vec4 tint = {1, 1, 1, 1});
// The vertex layout of .e3m models, for games that draw them with their own shaders (stream 0, 32 bytes):
// POSITION float3 at 0, NORMAL float3 at 12, TEXCOORD0 float2 at 24.
struct ModelVertex { float px, py, pz, nx, ny, nz, u, v; };
IDirect3DVertexDeclaration9* modelVertexDeclaration();

}  // namespace e360
