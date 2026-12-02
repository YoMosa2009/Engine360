// Engine360 2D: a batched sprite/rectangle/line/text renderer on the D3D9 subset, plus the built-in pixel font and
// .e3f font loading. (Made by Claude Opus 5.5, 2026-11-29.)
#include "e360/draw.h"
#include "internal.h"
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <map>
#include <memory>
#include <string>

namespace e360 {

struct Glyph {
    float u0 = 0, v0 = 0, u1 = 0, v1 = 0;
    float w = 0, h = 0, xoff = 0, yoff = 0, advance = 0;
    bool present = false;
};
struct Font {
    IDirect3DTexture9* texture = nullptr;
    Glyph glyphs[256];
    float lineHeight = 0, drawScale = 1;
    bool pixel = false;  // point sampling
};

namespace {

// Built-in font: 95 glyphs (ASCII 32-126), 5x7 pixels each, '#' = ink. Drawn for Engine360 (public domain, CC0).
const char* const kFont5x7[95] = {
    "..... ..... ..... ..... ..... ..... .....", "..#.. ..#.. ..#.. ..#.. ..#.. ..... ..#..",  //   !
    ".#.#. .#.#. ..... ..... ..... ..... .....", ".#.#. .#.#. ##### .#.#. ##### .#.#. .#.#.",  // " #
    "..#.. .#### #.#.. .###. ..#.# ####. ..#..", "##... ##..# ...#. ..#.. .#... #..## ...##",  // $ %
    ".##.. #..#. #.#.. .#... #.#.# #..#. .##.#", "..#.. ..#.. ..... ..... ..... ..... .....",  // & '
    "...#. ..#.. .#... .#... .#... ..#.. ...#.", ".#... ..#.. ...#. ...#. ...#. ..#.. .#...",  // ( )
    "..... ..#.. #.#.# .###. #.#.# ..#.. .....", "..... ..#.. ..#.. ##### ..#.. ..#.. .....",  // * +
    "..... ..... ..... ..... .##.. ..#.. .#...", "..... ..... ..... ##### ..... ..... .....",  // , -
    "..... ..... ..... ..... ..... .##.. .##..", "..... ....# ...#. ..#.. .#... #.... .....",  // . /
    ".###. #...# #..## #.#.# ##..# #...# .###.", "..#.. .##.. ..#.. ..#.. ..#.. ..#.. .###.",  // 0 1
    ".###. #...# ....# ...#. ..#.. .#... #####", "##### ...#. ..#.. ...#. ....# #...# .###.",  // 2 3
    "...#. ..##. .#.#. #..#. ##### ...#. ...#.", "##### #.... ####. ....# ....# #...# .###.",  // 4 5
    "..##. .#... #.... ####. #...# #...# .###.", "##### ....# ...#. ..#.. .#... .#... .#...",  // 6 7
    ".###. #...# #...# .###. #...# #...# .###.", ".###. #...# #...# .#### ....# ...#. .##..",  // 8 9
    "..... .##.. .##.. ..... .##.. .##.. .....", "..... .##.. .##.. ..... .##.. ..#.. .#...",  // : ;
    "...#. ..#.. .#... #.... .#... ..#.. ...#.", "..... ..... ##### ..... ##### ..... .....",  // < =
    ".#... ..#.. ...#. ....# ...#. ..#.. .#...", ".###. #...# ....# ...#. ..#.. ..... ..#..",  // > ?
    ".###. #...# ....# .##.# #.#.# #.#.# .###.", ".###. #...# #...# ##### #...# #...# #...#",  // @ A
    "####. #...# #...# ####. #...# #...# ####.", ".###. #...# #.... #.... #.... #...# .###.",  // B C
    "###.. #..#. #...# #...# #...# #..#. ###..", "##### #.... #.... ####. #.... #.... #####",  // D E
    "##### #.... #.... ####. #.... #.... #....", ".###. #...# #.... #.### #...# #...# .####",  // F G
    "#...# #...# #...# ##### #...# #...# #...#", ".###. ..#.. ..#.. ..#.. ..#.. ..#.. .###.",  // H I
    "..### ...#. ...#. ...#. ...#. #..#. .##..", "#...# #..#. #.#.. ##... #.#.. #..#. #...#",  // J K
    "#.... #.... #.... #.... #.... #.... #####", "#...# ##.## #.#.# #.#.# #...# #...# #...#",  // L M
    "#...# #...# ##..# #.#.# #..## #...# #...#", ".###. #...# #...# #...# #...# #...# .###.",  // N O
    "####. #...# #...# ####. #.... #.... #....", ".###. #...# #...# #...# #.#.# #..#. .##.#",  // P Q
    "####. #...# #...# ####. #.#.. #..#. #...#", ".#### #.... #.... .###. ....# ....# ####.",  // R S
    "##### ..#.. ..#.. ..#.. ..#.. ..#.. ..#..", "#...# #...# #...# #...# #...# #...# .###.",  // T U
    "#...# #...# #...# #...# #...# .#.#. ..#..", "#...# #...# #...# #.#.# #.#.# #.#.# .#.#.",  // V W
    "#...# #...# .#.#. ..#.. .#.#. #...# #...#", "#...# #...# .#.#. ..#.. ..#.. ..#.. ..#..",  // X Y
    "##### ....# ...#. ..#.. .#... #.... #####", ".###. .#... .#... .#... .#... .#... .###.",  // Z [
    "..... #.... .#... ..#.. ...#. ....# .....", ".###. ...#. ...#. ...#. ...#. ...#. .###.",  // \ ]
    "..#.. .#.#. #...# ..... ..... ..... .....", "..... ..... ..... ..... ..... ..... #####",  // ^ _
    ".#... ..#.. ..... ..... ..... ..... .....", "..... ..... .###. ....# .#### #...# .####",  // ` a
    "#.... #.... #.##. ##..# #...# #...# ####.", "..... ..... .###. #.... #.... #...# .###.",  // b c
    "....# ....# .##.# #..## #...# #...# .####", "..... ..... .###. #...# ##### #.... .###.",  // d e
    "..##. .#..# .#... ###.. .#... .#... .#...", "..... .#### #...# #...# .#### ....# .###.",  // f g
    "#.... #.... #.##. ##..# #...# #...# #...#", "..#.. ..... .##.. ..#.. ..#.. ..#.. .###.",  // h i
    "...#. ..... ..##. ...#. ...#. #..#. .##..", "#.... #.... #..#. #.#.. ##... #.#.. #..#.",  // j k
    ".##.. ..#.. ..#.. ..#.. ..#.. ..#.. .###.", "..... ..... ##.#. #.#.# #.#.# #...# #...#",  // l m
    "..... ..... #.##. ##..# #...# #...# #...#", "..... ..... .###. #...# #...# #...# .###.",  // n o
    "..... ..... ####. #...# ####. #.... #....", "..... ..... .##.# #..## .#### ....# ....#",  // p q
    "..... ..... #.##. ##..# #.... #.... #....", "..... ..... .###. #.... .###. ....# ####.",  // r s
    ".#... .#... ###.. .#... .#... .#..# ..##.", "..... ..... #...# #...# #...# #..## .##.#",  // t u
    "..... ..... #...# #...# #...# .#.#. ..#..", "..... ..... #...# #...# #.#.# #.#.# .#.#.",  // v w
    "..... ..... #...# .#.#. ..#.. .#.#. #...#", "..... ..... #...# #...# .#### ....# .###.",  // x y
    "..... ..... ##### ...#. ..#.. .#... #####", "...#. ..#.. ..#.. .#... ..#.. ..#.. ...#.",  // z {
    "..#.. ..#.. ..#.. ..#.. ..#.. ..#.. ..#..", ".#... ..#.. ..#.. ...#. ..#.. ..#.. .#...",  // | }
    "..... ..... .#... #.#.# ...#. ..... .....",                                                // ~
};
constexpr int kAtlasW = 128, kAtlasH = 64;     // 16 x 6 slots of 8x8; a solid white 8x8 block at (120, 56)
constexpr float kWhiteU = 124.0f / kAtlasW, kWhiteV = 60.0f / kAtlasH;

struct Vertex { float x, y, r, g, b, a, u, v; };
constexpr unsigned kMaxQuads = 1024;

struct State {
    bool ready = false, failed = false, open = false;
    IDirect3DVertexDeclaration9* decl = nullptr;
    IDirect3DVertexShader9* vs = nullptr;
    IDirect3DPixelShader9* ps = nullptr;
    IDirect3DVertexBuffer9* vb = nullptr;
    IDirect3DIndexBuffer9* ib = nullptr;
    unsigned cursor = 0;                 // quads already used in vb since the last DISCARD
    Vertex quads[kMaxQuads * 4];
    unsigned draws = 0;
    unsigned count = 0;                  // quads waiting in `quads`
    IDirect3DTexture9* texture = nullptr;
    bool batchPoint = false;
    Blend batchBlend = Blend::Alpha;
    Blend blend = Blend::Alpha;
    bool linear = true;
    Font builtin;
    std::map<std::string, std::unique_ptr<Font>> fonts;
};
State* g = nullptr;

void buildDefaultFont(Font& f) {
    std::vector<uint32_t> texels(size_t(kAtlasW) * kAtlasH, 0x00FFFFFFu);
    for (int i = 0; i < 95; i++) {
        int sx = (i % 16) * 8, sy = (i / 16) * 8, n = 0;
        for (const char* p = kFont5x7[i]; *p; p++) {
            if (*p == ' ') continue;
            if (*p == '#') texels[size_t(sy + n / 5) * kAtlasW + sx + n % 5] = 0xFFFFFFFFu;
            n++;
        }
        if (n != 35) log("e360: built-in font glyph %d has %d pixels (expected 35)", i + 32, n);
        Glyph& gl = f.glyphs[32 + i];
        gl.u0 = float(sx) / kAtlasW, gl.v0 = float(sy) / kAtlasH;
        gl.u1 = float(sx + 6) / kAtlasW, gl.v1 = float(sy + 8) / kAtlasH;
        gl.w = 6, gl.h = 8, gl.advance = 6, gl.present = true;
    }
    for (int y = 56; y < 64; y++)
        for (int x = 120; x < 128; x++) texels[size_t(y) * kAtlasW + x] = 0xFFFFFFFFu;
    f.texture = createTexture(kAtlasW, kAtlasH, texels.data());
    f.lineHeight = 8, f.drawScale = 2, f.pixel = true;
}

bool ensure() {
    if (g && g->ready) return true;
    if (g && g->failed) return false;
    if (!g) g = new State();
    IDirect3DDevice9* d = device();
    D3DVERTEXELEMENT9 elements[] = {
        {0, 0, D3DDECLTYPE_FLOAT2, 0, D3DDECLUSAGE_POSITION, 0},
        {0, 8, D3DDECLTYPE_FLOAT4, 0, D3DDECLUSAGE_COLOR, 0},
        {0, 24, D3DDECLTYPE_FLOAT2, 0, D3DDECLUSAGE_TEXCOORD, 0},
        D3DDECL_END()};
    d->CreateVertexDeclaration(elements, &g->decl);
    g->vs = vertexShader("e360_sprite");
    g->ps = pixelShader("e360_sprite");
    d->CreateVertexBuffer(kMaxQuads * 4 * sizeof(Vertex), D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY, 0, D3DPOOL_DEFAULT, &g->vb,
                          nullptr);
    std::vector<uint16_t> idx(kMaxQuads * 6);
    for (unsigned q = 0; q < kMaxQuads; q++) {
        uint16_t b = uint16_t(q * 4);
        uint16_t six[6] = {b, uint16_t(b + 1), uint16_t(b + 2), b, uint16_t(b + 2), uint16_t(b + 3)};
        memcpy(&idx[q * 6], six, sizeof six);
    }
    g->ib = createIndexBuffer(idx.data(), unsigned(idx.size()));
    buildDefaultFont(g->builtin);
    if (!g->decl || !g->vs || !g->ps || !g->vb || !g->ib || !g->builtin.texture) {
        log("e360: 2D renderer could not be created (decl %p vs %p ps %p vb %p ib %p font %p)", (void*)g->decl,
            (void*)g->vs, (void*)g->ps, (void*)g->vb, (void*)g->ib, (void*)g->builtin.texture);
        g->failed = true;
        return false;
    }
    g->ready = true;
    return true;
}

void applyBatchState() {
    IDirect3DDevice9* d = device();
    switch (g->batchBlend) {
        case Blend::Alpha:
            d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
            d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
            d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
            break;
        case Blend::Additive:
            d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
            d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
            d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
            break;
        case Blend::Opaque: d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE); break;
    }
    D3DTEXTUREFILTERTYPE f = g->batchPoint ? D3DTEXF_POINT : D3DTEXF_LINEAR;
    d->SetSamplerState(0, D3DSAMP_MINFILTER, f);
    d->SetSamplerState(0, D3DSAMP_MAGFILTER, f);
    d->SetTexture(0, g->texture);
}

void flush() {
    if (!g || !g->count) return;
    IDirect3DDevice9* d = device();
    DWORD flags = D3DLOCK_NOOVERWRITE;
    if (g->cursor + g->count > kMaxQuads) g->cursor = 0, flags = D3DLOCK_DISCARD;
    void* p = nullptr;
    UINT offset = g->cursor * 4 * sizeof(Vertex), bytes = g->count * 4 * sizeof(Vertex);
    if (SUCCEEDED(g->vb->Lock(offset, bytes, &p, flags)) && p) {
        memcpy(p, g->quads, bytes);
        g->vb->Unlock();
        applyBatchState();
        d->SetStreamSource(0, g->vb, 0, sizeof(Vertex));
        d->SetIndices(g->ib);
        d->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, INT(g->cursor * 4), 0, g->count * 4, 0, g->count * 2);
        ++g->draws;
        g->cursor += g->count;
    }
    g->count = 0;
}

// Adds one quad: corners in drawing order top-left, top-right, bottom-right, bottom-left.
void quad(IDirect3DTexture9* tex, bool point, const float* xs, const float* ys, float u0, float v0, float u1, float v1,
          uint32_t color) {
    if (!g || !g->open) {
        static bool warned = false;
        if (!warned) log("e360: 2D draw outside begin2D()/end2D() ignored"), warned = true;
        return;
    }
    if (!tex) tex = g->builtin.texture, point = true, u0 = u1 = kWhiteU, v0 = v1 = kWhiteV;
    if (g->count && (tex != g->texture || point != g->batchPoint || g->blend != g->batchBlend)) flush();
    if (g->count == kMaxQuads) flush();
    g->texture = tex, g->batchPoint = point, g->batchBlend = g->blend;
    float a = float(color >> 24) / 255.0f, r = float((color >> 16) & 255) / 255.0f, gr = float((color >> 8) & 255) / 255.0f,
          b = float(color & 255) / 255.0f;
    Vertex* v = &g->quads[g->count * 4];
    const float us[4] = {u0, u1, u1, u0}, vs[4] = {v0, v0, v1, v1};
    for (int i = 0; i < 4; i++) v[i] = {xs[i], ys[i], r, gr, b, a, us[i], vs[i]};
    g->count++;
}

void axisQuad(IDirect3DTexture9* tex, bool point, float x, float y, float w, float h, float u0, float v0, float u1,
              float v1, uint32_t color) {
    const float xs[4] = {x, x + w, x + w, x}, ys[4] = {y, y, y + h, y + h};
    quad(tex, point, xs, ys, u0, v0, u1, v1, color);
}

const Glyph* glyphFor(const Font* f, unsigned char c) {
    if (f->glyphs[c].present) return &f->glyphs[c];
    return f->glyphs['?'].present ? &f->glyphs['?'] : nullptr;
}

}  // namespace

// ---- Public 2D API

void begin2D() {
    if (!ensure()) return;
    if (g->open) flush();
    g->open = true;
    g->blend = Blend::Alpha, g->linear = true;
    IDirect3DDevice9* d = device();
    d->SetRenderState(D3DRS_ZENABLE, FALSE);
    d->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    d->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    d->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    d->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    d->SetVertexDeclaration(g->decl);
    d->SetVertexShader(g->vs);
    d->SetPixelShader(g->ps);
    Mat4 proj = orthoPixels(float(width()), float(height()));
#if defined(E360_PC)
    // Direct3D 9 samples pixel centres at integer coordinates; shift by half a pixel so texels map 1:1.
    proj.m[12] -= 1.0f / float(width()), proj.m[13] += 1.0f / float(height());
#endif
    setVertexConstants(0, proj.m, 4);
}

void end2D() {
    if (!g || !g->open) return;
    flush();
    g->open = false;
}

unsigned draw2DCallCount() { return g ? g->draws : 0; }

void setBlend(Blend mode) { if (g) g->blend = mode; }
void setSpriteFilter(bool linear) { if (g) g->linear = linear; }

void drawSprite(IDirect3DTexture9* texture, const Sprite& s) {
    if (!g) return;
    if (s.rotation == 0) {
        axisQuad(texture, !g->linear, s.x, s.y, s.w, s.h, s.u0, s.v0, s.u1, s.v1, s.color);
        return;
    }
    float ox = s.x + s.w * s.originX, oy = s.y + s.h * s.originY, c = cosf(s.rotation), sn = sinf(s.rotation);
    const float lx[4] = {s.x, s.x + s.w, s.x + s.w, s.x}, ly[4] = {s.y, s.y, s.y + s.h, s.y + s.h};
    float xs[4], ys[4];
    for (int i = 0; i < 4; i++) {
        float dx = lx[i] - ox, dy = ly[i] - oy;
        xs[i] = ox + dx * c - dy * sn, ys[i] = oy + dx * sn + dy * c;
    }
    quad(texture, !g->linear, xs, ys, s.u0, s.v0, s.u1, s.v1, s.color);
}

void drawSprite(IDirect3DTexture9* texture, float x, float y, float w, float h, uint32_t color) {
    if (!g) return;
    axisQuad(texture, !g->linear, x, y, w, h, 0, 0, 1, 1, color);
}

void drawSpriteFrame(IDirect3DTexture9* sheet, int cols, int rows, int frame, float x, float y, float w, float h,
                     uint32_t color) {
    if (!g || cols <= 0 || rows <= 0) return;
    frame = ((frame % (cols * rows)) + cols * rows) % (cols * rows);
    float cw = 1.0f / float(cols), ch = 1.0f / float(rows);
    float u0 = float(frame % cols) * cw, v0 = float(frame / cols) * ch;
    axisQuad(sheet, !g->linear, x, y, w, h, u0, v0, u0 + cw, v0 + ch, color);
}

void drawRect(float x, float y, float w, float h, uint32_t color) {
    axisQuad(nullptr, true, x, y, w, h, 0, 0, 0, 0, color);
}

void drawRectOutline(float x, float y, float w, float h, float t, uint32_t color) {
    drawRect(x, y, w, t, color);
    drawRect(x, y + h - t, w, t, color);
    drawRect(x, y + t, t, h - 2 * t, color);
    drawRect(x + w - t, y + t, t, h - 2 * t, color);
}

void drawLine(float x0, float y0, float x1, float y1, float thickness, uint32_t color) {
    float dx = x1 - x0, dy = y1 - y0, len = sqrtf(dx * dx + dy * dy);
    if (len < 1e-4f) return;
    float nx = -dy / len * thickness * 0.5f, ny = dx / len * thickness * 0.5f;
    const float xs[4] = {x0 + nx, x1 + nx, x1 - nx, x0 - nx}, ys[4] = {y0 + ny, y1 + ny, y1 - ny, y0 - ny};
    quad(nullptr, true, xs, ys, 0, 0, 0, 0, color);
}

// ---- Fonts and text

Font* defaultFont() { return ensure() ? &g->builtin : nullptr; }

Font* loadFont(const char* relative) {
    if (!ensure() || !relative) return nullptr;
    auto it = g->fonts.find(relative);
    if (it != g->fonts.end()) return it->second.get();
    std::vector<uint8_t> file;
    if (!readFile(relative, file)) { log("e360: loadFont: cannot read %s", relative); return nullptr; }
    // .e3f (tools/e360_assets.py font), little-endian: "E3F1", u16 lineHeight, u16 baseline, u16 glyphCount, u16 flags,
    // glyphCount x {u16 code, x, y, w, h; i16 xoff, yoff; u16 advance}, u32 ddsBytes, then a .dds atlas.
    using detail::loadLE16;
    using detail::loadLE32;
    if (file.size() < 16 || memcmp(file.data(), "E3F1", 4) != 0) { log("e360: loadFont: %s is not an .e3f font", relative); return nullptr; }
    auto f = std::make_unique<Font>();
    f->lineHeight = loadLE16(&file[4]);
    unsigned count = loadLE16(&file[8]), flags = loadLE16(&file[10]);
    size_t at = 12, glyphBytes = size_t(count) * 16;
    if (file.size() < at + glyphBytes + 4) { log("e360: loadFont: %s is truncated", relative); return nullptr; }
    size_t ddsAt = at + glyphBytes + 4, ddsBytes = loadLE32(&file[at + glyphBytes]);
    if (file.size() < ddsAt + ddsBytes) { log("e360: loadFont: %s atlas is truncated", relative); return nullptr; }
    TextureInfo info;
    f->texture = loadTextureFromMemory(&file[ddsAt], ddsBytes, &info);
    if (!f->texture || !info.width || !info.height) { log("e360: loadFont: %s atlas is not a usable .dds", relative); return nullptr; }
    for (unsigned i = 0; i < count; i++) {
        const uint8_t* p = &file[at + i * 16];
        unsigned code = loadLE16(p);
        if (code > 255) continue;
        float x = loadLE16(p + 2), y = loadLE16(p + 4), w = loadLE16(p + 6), h = loadLE16(p + 8);
        Glyph& gl = f->glyphs[code];
        gl.u0 = x / info.width, gl.v0 = y / info.height, gl.u1 = (x + w) / info.width, gl.v1 = (y + h) / info.height;
        gl.w = w, gl.h = h, gl.xoff = float(int16_t(loadLE16(p + 10))), gl.yoff = float(int16_t(loadLE16(p + 12)));
        gl.advance = loadLE16(p + 14), gl.present = true;
    }
    f->pixel = (flags & 1) != 0;
    Font* raw = f.get();
    g->fonts[relative] = std::move(f);
    log("e360: font %s: %u glyphs, line %.0f px", relative, count, raw->lineHeight);
    return raw;
}

float lineHeight(const Font* font, float scale) {
    return font ? font->lineHeight * font->drawScale * scale : 0;
}

Vec2 measureText(const Font* font, const char* text, float scale) {
    if (!font || !text) return {};
    float s = font->drawScale * scale, x = 0, widest = 0;
    int lines = 1;
    for (const unsigned char* p = (const unsigned char*)text; *p; p++) {
        if (*p == '\n') { widest = x > widest ? x : widest; x = 0; lines++; continue; }
        if (*p == '\t') { const Glyph* sp = glyphFor(font, ' '); x += sp ? sp->advance * s * 4 : 0; continue; }
        if (const Glyph* gl = glyphFor(font, *p)) x += gl->advance * s;
    }
    widest = x > widest ? x : widest;
    return {widest, float(lines) * font->lineHeight * s};
}

void drawText(const Font* font, float x, float y, const char* text, uint32_t color, float scale) {
    if (!font || !text || !g) return;
    float s = font->drawScale * scale, penX = x, penY = y;
    bool point = font->pixel;
    for (const unsigned char* p = (const unsigned char*)text; *p; p++) {
        if (*p == '\n') { penX = x; penY += font->lineHeight * s; continue; }
        if (*p == '\t') { const Glyph* sp = glyphFor(font, ' '); penX += sp ? sp->advance * s * 4 : 0; continue; }
        const Glyph* gl = glyphFor(font, *p);
        if (!gl) continue;
        if (*p != ' ' && gl->w > 0)
            axisQuad(font->texture, point, penX + gl->xoff * s, penY + gl->yoff * s, gl->w * s, gl->h * s, gl->u0, gl->v0,
                     gl->u1, gl->v1, color);
        penX += gl->advance * s;
    }
}

void drawText(float x, float y, const char* text, uint32_t color, float scale) {
    drawText(defaultFont(), x, y, text, color, scale);
}

void drawTextf(float x, float y, uint32_t color, const char* format, ...) {
    char buffer[1024];
    va_list args;
    va_start(args, format);
    vsnprintf(buffer, sizeof buffer, format, args);
    va_end(args);
    drawText(defaultFont(), x, y, buffer, color, 1);
}

namespace detail {
void drawFrameEnd() { end2D(); }
void drawShutdown() {
    assetsShutdown();
    if (!g) return;
    if (g->vb) g->vb->Release();
    if (g->ib) g->ib->Release();
    if (g->decl) g->decl->Release();
    if (g->builtin.texture) g->builtin.texture->Release();
    g->fonts.clear();  // their atlases belong to assets.cpp's list (loadTextureFromMemory results are tracked there)
    delete g;
    g = nullptr;
}
}  // namespace detail

}  // namespace e360
