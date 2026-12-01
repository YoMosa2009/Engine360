// Leonida_X360: Engine360 Xbox 360 port.
//   Streams a real Leonida district as 512 m tiles (tools/district_export.py -> data/tiles/*.e3i),
//   keeps a 3x3 tile window resident, and draws it as compact 16-byte world-space batches:
//   material batches use 64 m cells, close-range 64 m HD/LOD terrain merges by material around
//   the player over continuous 1024-texel stitched ground, and outer far proxies batch by 256 m quadrants.
//
//   Left stick / WASD: drive across the district      Right stick / arrows: orbit
//   A / Space: jump (sound + rumble)      X: cycle the HUD       Back / Esc: quit
#include <e360/draw.h>  // e360.h + math.h + 2D/text/model helpers
#include <e360/util/sphere_cull_tree.h>
#include <e360/util/world_lod.h>

#include <algorithm>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>

using namespace e360;

namespace {

// ---- Tunables -------------------------------------------------------------
constexpr float kTileSize = 512.0f;       // <GridAtlasInfo> grid step
constexpr int kTileRadius = 1;            // 3x3 resident window
constexpr int kTileBias = 1024;           // stableWorldTile indexes from 0; the map uses negative tiles
constexpr unsigned kDrawBudget = 900;     // docs/XBOX360_OPTIMIZATION_PLAN.md: <= 900 draws/frame
constexpr unsigned kLodCount = 3;
constexpr float kFarPlane = 900.0f;
constexpr float kCellSize = 64.0f;        // fallback ground grid step
constexpr float kBoxCellSize = 192.0f;    // coarse cell size for untextured fallback boxes
constexpr float kOuterFarCellSize = 256.0f;// quadrant size for outer (!inNearWindow) far proxy boxes
constexpr float kTexCellSize = 64.0f;     // cell width for mesh and proxy LOD
constexpr int kNearCellRadius = 2;        // 5x5 cells resident around the player
constexpr int kCloseTerrainRadius = 1;    // 3x3 64 m HD/LOD terrain cells merged around the player
constexpr float kSmallLodDist = 60.0f;    // untextured boxes at or below this lodDist batch separately
constexpr size_t kBatchMaxVerts = 65535;  // 16-bit indices
constexpr float kMeshLodDist = 76.0f;     // cell-center distance for full materials
constexpr float kDefaultUvScale = 16.0f;


struct Vertex { float px, py, pz, nx, ny, nz, u, v; };

// 16-byte GPU vertex for all world batches (50% smaller than 32-byte float8; matches Xenos ENDIAN_8IN32 & D3D11):
//   w[0..1]: SHORT4N position in [-1, 1] relative to batch centre/halfExt
//   w[2]:    UBYTE4N world-space normal (n * 0.5 + 0.5)
//   w[3]:    SHORT2N UV divided by per-batch uvScale (BatchCenter.w)
struct CompactVertex { uint32_t w[4]; };
static_assert(sizeof(CompactVertex) == 16, "CompactVertex must be 16 bytes");

inline uint16_t packSnorm16(float x) {
    float c = x < -1.0f ? -1.0f : (x > 1.0f ? 1.0f : x);
    int v = int(c >= 0.0f ? c * 32767.0f + 0.5f : c * 32767.0f - 0.5f);
    return uint16_t(int16_t(v));
}

inline uint8_t packUnorm8(float x) {
    float c = x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x);
    return uint8_t(c * 255.0f + 0.5f);
}

inline CompactVertex packCompactVertex(const Vertex& v, Vec3 center, Vec3 invHalf, float invUvScale) {
    uint16_t px = packSnorm16((v.px - center.x) * invHalf.x);
    uint16_t py = packSnorm16((v.py - center.y) * invHalf.y);
    uint16_t pz = packSnorm16((v.pz - center.z) * invHalf.z);
    uint8_t nx = packUnorm8(v.nx * 0.5f + 0.5f);
    uint8_t ny = packUnorm8(v.ny * 0.5f + 0.5f);
    uint8_t nz = packUnorm8(v.nz * 0.5f + 0.5f);
    uint16_t tu = packSnorm16(v.u * invUvScale);
    uint16_t tv = packSnorm16(v.v * invUvScale);
    CompactVertex out;
    out.w[0] = uint32_t(px) | (uint32_t(py) << 16);
    out.w[1] = uint32_t(pz);
    out.w[2] = uint32_t(nx) | (uint32_t(ny) << 8) | (uint32_t(nz) << 16) | 0xFF000000u;
    out.w[3] = uint32_t(tu) | (uint32_t(tv) << 16);
    return out;
}

struct Mesh {
    IDirect3DVertexBuffer9* vb = nullptr;
    IDirect3DIndexBuffer9* ib = nullptr;
    unsigned vertices = 0, triangles = 0;
    void create(const std::vector<Vertex>& v, const std::vector<uint16_t>& i) {
        vb = createVertexBuffer(v.data(), unsigned(v.size() * sizeof(Vertex)));
        ib = createIndexBuffer(i.data(), unsigned(i.size()));
        vertices = unsigned(v.size()), triangles = unsigned(i.size() / 3);
    }
};

void addQuad(std::vector<Vertex>& v, std::vector<uint16_t>& idx, Vec3 c, Vec3 du, Vec3 dv, Vec3 n, float uvScale) {
    uint16_t base = uint16_t(v.size());
    Vec3 corners[4] = {c - du - dv, c - du + dv, c + du + dv, c + du - dv};
    float uv[4][2] = {{0, uvScale}, {0, 0}, {uvScale, 0}, {uvScale, uvScale}};
    for (int i = 0; i < 4; i++) v.push_back({corners[i].x, corners[i].y, corners[i].z, n.x, n.y, n.z, uv[i][0], uv[i][1]});
    uint16_t q[6] = {0, 1, 2, 0, 2, 3};
    for (uint16_t i : q) idx.push_back(uint16_t(base + i));
}

struct BoxFace { Vec3 c, du, dv, n; };
const BoxFace kBoxFaces[6] = {
    {{0.5f, 1.0f, 0.5f}, {0.5f, 0, 0}, {0, 0, 0.5f}, {0, 1, 0}},
    {{0.5f, 0.0f, 0.5f}, {-0.5f, 0, 0}, {0, 0, 0.5f}, {0, -1, 0}},
    {{1.0f, 0.5f, 0.5f}, {0, 0, 0.5f}, {0, 0.5f, 0}, {1, 0, 0}},
    {{0.0f, 0.5f, 0.5f}, {0, 0, -0.5f}, {0, 0.5f, 0}, {-1, 0, 0}},
    {{0.5f, 0.5f, 1.0f}, {-0.5f, 0, 0}, {0, 0.5f, 0}, {0, 0, 1}},
    {{0.5f, 0.5f, 0.0f}, {0.5f, 0, 0}, {0, 0.5f, 0}, {0, 0, -1}},
};

void buildUnitBox(std::vector<Vertex>& v, std::vector<uint16_t>& i, bool perFaceNormals) {
    if (perFaceNormals) {
        for (const BoxFace& f : kBoxFaces) addQuad(v, i, f.c, f.du, f.dv, f.n, 1);
        return;
    }
    for (int k = 0; k < 8; k++) {
        float x = float(k & 1), y = float((k >> 1) & 1), z = float((k >> 2) & 1);
        Vec3 n = normalize({x - 0.5f, y - 0.5f, z - 0.5f});
        v.push_back({x, y, z, n.x, n.y, n.z, x, z});
    }
    auto cornerIndex = [](Vec3 p) {
        int x = p.x > 0.5f ? 1 : 0, y = p.y > 0.5f ? 1 : 0, z = p.z > 0.5f ? 1 : 0;
        return uint16_t(x + 2 * y + 4 * z);
    };
    for (const BoxFace& f : kBoxFaces) {
        Vec3 q[4] = {f.c - f.du - f.dv, f.c - f.du + f.dv, f.c + f.du + f.dv, f.c + f.du - f.dv};
        uint16_t c[4] = {cornerIndex(q[0]), cornerIndex(q[1]), cornerIndex(q[2]), cornerIndex(q[3])};
        const int order[6] = {0, 1, 2, 0, 2, 3};
        for (int k = 0; k < 6; k++) i.push_back(c[order[k]]);
    }
}

void buildCard(std::vector<Vertex>& v, std::vector<uint16_t>& i) {
    addQuad(v, i, {0.5f, 0.5f, 0.5f}, {0.5f, 0, 0}, {0, 0.5f, 0}, {0, 0, -1}, 1);
}

// ---- District data --------------------------------------------------------
struct ArchDef {
    float lo[3], hi[3], lodDist;
    uint32_t nameHash;
    Mat4 boxToLocal;
};

struct RawInst {
    float x, y, z, yaw, scaleXY, scaleZ;
    uint32_t arch, flags;
    bool hasRot = false;
    float rot[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
};

struct Tile {
    int tx = 0, tz = 0;
    bool loaded = false;
    std::vector<ArchDef> archs;
    std::vector<RawInst> insts;
};

struct Inst {
    Vec3 center;
    float radius = 0;
    float lodDist = 0;
    Mat4 world;
    Mat4 meshWorld;
    float baseY = 0;
    uint32_t nameHash = 0;
    uint32_t arch = 0;
    uint8_t lod = 0xFF;
};

// Real archetype mesh (`E3P3` multi-part: positions + normals + UVs + per-part u64 colour texture hash; `E3P2`/`E3P1` fallback).
struct MeshPart {
    uint32_t firstIdx = 0;
    uint32_t idxCount = 0;
    uint32_t vFirst = 0;
    uint32_t vCount = 0;
    uint64_t texHash = 0;
};

struct ArchMesh {
    std::vector<Vertex> v;
    std::vector<uint16_t> i;
    std::vector<MeshPart> parts;
};

enum BatchLodMode : uint8_t { kBatchAlways = 0, kBatchNearMesh = 1, kBatchFarBox = 2 };

struct CellBatch {
    IDirect3DVertexBuffer9* vb = nullptr;
    IDirect3DIndexBuffer9* ib = nullptr;
    IDirect3DTexture9* tex = nullptr;
    unsigned vertices = 0, triangles = 0, instances = 0;
    Vec3 center;             // world bounding sphere
    float radius = 0;
    float reach = 0;         // draw distance: largest (lodDist * 4 + 24) in the batch
    float lodX = 0, lodZ = 0;// cell centre for seamless near-mesh <-> far-box switching
    float meshRange = kMeshLodDist;
    bool blended = false;
    BatchLodMode lodMode = kBatchAlways;
    bool cutout = false;     // true for DXT5 alpha-cutout batches (foliage, fences, decals)
    Vec4 centerScale{0, 0, 0, kDefaultUvScale}; // VS c4: xyz = AABB centre, w = uvScale
    Vec4 halfExt{1, 1, 1, 0};                   // VS c5: xyz = AABB half-extent
    Vec4 tint{1, 1, 1, 1};
};

inline Vec3 transformDir(Vec3 d, const Mat4& m) {
    return {d.x * m.m[0] + d.y * m.m[4] + d.z * m.m[8],
            d.x * m.m[1] + d.y * m.m[5] + d.z * m.m[9],
            d.x * m.m[2] + d.y * m.m[6] + d.z * m.m[10]};
}

#if defined(E360_XBOX360)
constexpr bool kSwapBytes = true;
#else
constexpr bool kSwapBytes = false;
#endif

inline uint32_t bswap32(uint32_t v) {
    return (v >> 24) | ((v >> 8) & 0x0000FF00u) | ((v << 8) & 0x00FF0000u) | (v << 24);
}
inline uint32_t rdU32(const uint8_t* p) {
    uint32_t v;
    memcpy(&v, p, 4);
    return kSwapBytes ? bswap32(v) : v;
}
inline uint64_t rdU64(const uint8_t* p) {
    return uint64_t(rdU32(p)) | (uint64_t(rdU32(p + 4)) << 32);
}
inline int32_t rdI32(const uint8_t* p) { return int32_t(rdU32(p)); }
inline float rdF32(const uint8_t* p) {
    uint32_t v = rdU32(p);
    float f;
    memcpy(&f, &v, 4);
    return f;
}

bool loadArchMesh(const char* relative, ArchMesh& m) {
    std::vector<uint8_t> bytes;
    if (!readFile(relative, bytes) || bytes.size() < 36) return false;
    const bool v3 = memcmp(bytes.data(), "E3P3", 4) == 0;
    const bool v2 = !v3 && memcmp(bytes.data(), "E3P2", 4) == 0;
    if (!v3 && !v2 && memcmp(bytes.data(), "E3P1", 4) != 0) return false;
    const uint8_t* b = bytes.data();
    const uint32_t nv = rdU32(b + 4), ni = rdU32(b + 8);
    const uint32_t np = v3 ? rdU32(b + 12) : 1u;
    const size_t hdrBytes = v3 ? (40 + size_t(np) * 16) : (v2 ? 44 : 36);
    const size_t vStride = (v3 || v2) ? 32 : 24;
    const size_t need = hdrBytes + size_t(nv) * vStride + size_t(ni) * 2;
    if (nv == 0 || nv > 65535 || np == 0 || np > 256 || ni % 3 || need > bytes.size()) return false;

    m.parts.clear();
    m.parts.reserve(np);
    if (v3) {
        const uint8_t* pp = b + 40;
        for (uint32_t k = 0; k < np; k++, pp += 16) {
            MeshPart mp;
            mp.firstIdx = rdU32(pp);
            mp.idxCount = rdU32(pp + 4);
            mp.texHash = rdU64(pp + 8);
            if (mp.idxCount == 0 || mp.idxCount % 3 || mp.firstIdx + mp.idxCount > ni) return false;
            m.parts.push_back(mp);
        }
    } else {
        MeshPart mp;
        mp.firstIdx = 0;
        mp.idxCount = ni;
        mp.texHash = v2 ? rdU64(b + 36) : 0;
        m.parts.push_back(mp);
    }

    m.v.resize(nv);
    const uint8_t* p = b + hdrBytes;
    const bool hasUv = v3 || v2;
    for (uint32_t k = 0; k < nv; k++, p += vStride) {
        float u = hasUv ? rdF32(p + 24) : 0.0f;
        float v = hasUv ? rdF32(p + 28) : 0.0f;
        if (!isfinite(u)) u = 0.0f;
        if (!isfinite(v)) v = 0.0f;
        m.v[k] = {rdF32(p), rdF32(p + 4), rdF32(p + 8), rdF32(p + 12), rdF32(p + 16), rdF32(p + 20), u, v};
    }

    m.i.resize(ni);
    for (uint32_t k = 0; k < ni; k++, p += 2) {
        uint16_t s;
        memcpy(&s, p, 2);
        m.i[k] = kSwapBytes ? uint16_t((s >> 8) | (s << 8)) : s;
        if (m.i[k] >= nv) return false;
    }

    for (MeshPart& mp : m.parts) {
        uint16_t vmin = 65535, vmax = 0;
        for (uint32_t k = 0; k < mp.idxCount; k++) {
            uint16_t vi = m.i[mp.firstIdx + k];
            if (vi < vmin) vmin = vi;
            if (vi > vmax) vmax = vi;
        }
        mp.vFirst = vmin;
        mp.vCount = uint32_t(vmax) - uint32_t(vmin) + 1u;
        if (v2 && mp.vCount > 0) {
            double uSum = 0, vSum = 0;
            for (uint32_t k = 0; k < mp.vCount; k++) {
                uSum += m.v[mp.vFirst + k].u;
                vSum += m.v[mp.vFirst + k].v;
            }
            float uShift = floorf(float(uSum / double(mp.vCount)));
            float vShift = floorf(float(vSum / double(mp.vCount)));
            for (uint32_t k = 0; k < mp.vCount; k++) {
                m.v[mp.vFirst + k].u -= uShift;
                m.v[mp.vFirst + k].v -= vShift;
            }
        }
    }
    return true;
}

bool loadTile(const char* relative, Tile& t) {
    std::vector<uint8_t> bytes;
    if (!readFile(relative, bytes) || bytes.size() < 32) return false;
    const bool v2 = memcmp(bytes.data(), "E3I2", 4) == 0;
    if (!v2 && memcmp(bytes.data(), "E3I1", 4) != 0) {
        log("leonida: %s is not an E3I1/E3I2 tile", relative);
        return false;
    }
    const size_t instStride = v2 ? 64 : 32;
    const uint8_t* b = bytes.data();
    const uint32_t nArch = rdU32(b + 4), nInst = rdU32(b + 8);
    const int32_t tx = rdI32(b + 24), tz = rdI32(b + 28);
    size_t p = 32;
    const size_t archBytes = size_t(nArch) * 32, instBytes = size_t(nInst) * instStride;
    if (nArch > (1u << 20) || nInst > (1u << 22) || p + archBytes + instBytes > bytes.size()) {
        log("leonida: %s truncated (%u archetypes, %u instances, %u B)",
            relative, nArch, nInst, unsigned(bytes.size()));
        return false;
    }
    t.tx = tx, t.tz = tz;
    t.archs.resize(nArch);
    for (uint32_t k = 0; k < nArch; k++, p += 32) {
        ArchDef& a = t.archs[k];
        for (int c = 0; c < 3; c++) a.lo[c] = rdF32(b + p + c * 4);
        for (int c = 0; c < 3; c++) a.hi[c] = rdF32(b + p + 12 + c * 4);
        a.lodDist = rdF32(b + p + 24);
        a.nameHash = rdU32(b + p + 28);
        Vec3 ext{a.hi[0] - a.lo[0], a.hi[1] - a.lo[1], a.hi[2] - a.lo[2]};
        if (ext.x < 0.02f) ext.x = 0.02f;
        if (ext.y < 0.02f) ext.y = 0.02f;
        if (ext.z < 0.02f) ext.z = 0.02f;
        a.boxToLocal = scaling(ext) * translation({a.lo[0], a.lo[1], a.lo[2]});
        if (!(a.lodDist > 1.0f)) a.lodDist = 60.0f;
    }
    t.insts.resize(nInst);
    for (uint32_t k = 0; k < nInst; k++, p += instStride) {
        RawInst& ri = t.insts[k];
        ri.x = rdF32(b + p), ri.y = rdF32(b + p + 4), ri.z = rdF32(b + p + 8);
        if (v2) {
            for (int c = 0; c < 9; c++) ri.rot[c] = rdF32(b + p + 12 + c * 4);
            ri.hasRot = true;
            ri.yaw = 0;
            ri.scaleXY = rdF32(b + p + 48), ri.scaleZ = rdF32(b + p + 52);
            ri.arch = rdU32(b + p + 56), ri.flags = rdU32(b + p + 60);
        } else {
            ri.yaw = rdF32(b + p + 12);
            ri.scaleXY = rdF32(b + p + 16), ri.scaleZ = rdF32(b + p + 20);
            ri.arch = rdU32(b + p + 24), ri.flags = rdU32(b + p + 28);
        }
    }
    t.loaded = true;
    return true;
}

void frustumPlanes(const Mat4& vp, float planes[6][4]) {
    const float* m = vp.m;
    auto col = [&](int j, int k) { return m[k * 4 + j]; };
    for (int p = 0; p < 6; p++) {
        int axis = p / 2;
        float sign = (p & 1) ? -1.0f : 1.0f;
        for (int k = 0; k < 4; k++) {
            float w = col(3, k);
            planes[p][k] = (p < 4) ? (w + sign * col(axis, k))
                                   : ((p == 4) ? col(2, k) : (w - col(2, k)));
        }
        float n = sqrtf(planes[p][0] * planes[p][0] + planes[p][1] * planes[p][1] + planes[p][2] * planes[p][2]);
        if (n > 1e-8f)
            for (int k = 0; k < 4; k++) planes[p][k] /= n;
    }
}

}  // namespace

class LeonidaGame : public Game {
    Mesh cube, lodMesh[kLodCount];
    Model* playerModel = nullptr;

    IDirect3DVertexDeclaration9* decl = nullptr;
    IDirect3DVertexDeclaration9* batchDecl = nullptr;
    IDirect3DVertexShader9* vs = nullptr;
    IDirect3DPixelShader9* ps = nullptr;
    IDirect3DVertexShader9* batchVs = nullptr;
    IDirect3DPixelShader9* batchPs = nullptr;
    IDirect3DPixelShader9* batchCutoutPs = nullptr;
    IDirect3DTexture9* white = nullptr;
    Sound* jumpSound = nullptr;

    std::vector<Tile> tiles;
    std::vector<Inst> resident;
    std::vector<uint32_t> groupSource, groupOffsets;
    std::vector<const ArchDef*> residentArchs;
    std::vector<CellBatch> batches;
    std::unordered_map<uint32_t, ArchMesh*> meshCache;
    std::unordered_set<uint32_t> meshManifest;
    std::unordered_map<uint64_t, IDirect3DTexture9*> worldTexCache;
    std::unordered_set<uint64_t> texManifest;
    std::unordered_set<uint64_t> cutoutTexSet;
    bool manifestRead = false, manifestOk = false;
    bool texManifestRead = false, texManifestOk = false;

    // Close-range 64 m HD / LOD fallback terrain patches & cached base sheets
    std::unordered_map<uint64_t, std::vector<std::string>> closePatchFiles;
    std::unordered_map<std::string, ArchMesh*> closePatchMeshCache;
    std::unordered_map<uint64_t, IDirect3DTexture9*> closeTexCache;
    std::unordered_set<uint64_t> closeTexManifest;
    std::unordered_set<uint64_t> closeCutoutSet;
    std::unordered_map<uint64_t, IDirect3DTexture9*> terrainSheetTexCache;
    bool closeTerrainRead = false;

    IDirect3DTexture9* proxyPalette = nullptr;
    std::unordered_map<uint64_t, unsigned> proxySlots;
    unsigned paletteWidth = 1;

    void loadProxyPalette() {
        std::vector<uint8_t> bytes;
        if (!readFile("textures/world/proxy_colors.bin", bytes) || bytes.empty() ||
            bytes.size() % 11 || bytes.size() / 11 >= 65536) return;
        while (paletteWidth * paletteWidth <= bytes.size() / 11) paletteWidth *= 2;
        std::vector<uint32_t> colors(paletteWidth * paletteWidth, 0xffb0aba3u);
        for (size_t i = 0; i < bytes.size(); i += 11) {
            uint64_t hash = 0;
            for (int j = 0; j < 8; ++j) hash = (hash << 8) | bytes[i + j];
            unsigned slot = unsigned(i / 11 + 1);
            proxySlots[hash] = slot;
            colors[slot] = 0xff000000u | (uint32_t(bytes[i+8]) << 16) |
                           (uint32_t(bytes[i+9]) << 8) | bytes[i+10];
        }
        proxyPalette = createTexture(paletteWidth, paletteWidth, colors.data());
    }

    static int hexDigit(char c) {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    }

    void readMeshManifest() {
        manifestRead = true;
        std::vector<uint8_t> bytes;
        if (!readFile("meshes/meshes.txt", bytes)) return;
        manifestOk = true;
        size_t i = 0;
        while (i < bytes.size()) {
            size_t e = i;
            while (e < bytes.size() && bytes[e] != '\n') e++;
            if (e - i >= 12 && bytes[i] != '#' && memcmp(&bytes[i + 8], ".e3p", 4) == 0) {
                uint32_t h = 0;
                bool ok = true;
                for (size_t k = i; k < i + 8 && ok; k++) {
                    int d = hexDigit(char(bytes[k]));
                    if (d < 0) ok = false;
                    else h = (h << 4) | uint32_t(d);
                }
                if (ok) meshManifest.insert(h);
            }
            i = e + 1;
        }
    }

    void readTexManifest() {
        texManifestRead = true;
        std::vector<uint8_t> bytes;
        if (!readFile("textures/world/textures.txt", bytes)) return;
        texManifestOk = true;
        size_t i = 0;
        while (i < bytes.size()) {
            size_t e = i;
            while (e < bytes.size() && bytes[e] != '\n' && bytes[e] != '\r') e++;
            if (e - i >= 16 && bytes[i] != '#') {
                uint64_t h = 0;
                bool ok = true;
                for (size_t k = i; k < i + 16 && ok; k++) {
                    int d = hexDigit(char(bytes[k]));
                    if (d < 0) ok = false;
                    else h = (h << 4) | uint64_t(d);
                }
                if (ok) {
                    texManifest.insert(h);
                    size_t c = i + 16;
                    while (c < e && (bytes[c] == ' ' || bytes[c] == '\t')) c++;
                    if (c < e && bytes[c] == '1') cutoutTexSet.insert(h);
                }
            }
            i = e + 1;
            if (i < bytes.size() && bytes[i - 1] == '\r' && bytes[i] == '\n') i++;
        }
    }

    void readCloseTerrainManifests() {
        closeTerrainRead = true;
        std::vector<uint8_t> tbytes;
        if (readFile("terrain/close_textures.txt", tbytes)) {
            size_t i = 0;
            while (i < tbytes.size()) {
                size_t e = i;
                while (e < tbytes.size() && tbytes[e] != '\n' && tbytes[e] != '\r') e++;
                if (e - i >= 16 && tbytes[i] != '#') {
                    uint64_t h = 0;
                    bool ok = true;
                    for (size_t k = i; k < i + 16 && ok; k++) {
                        int d = hexDigit(char(tbytes[k]));
                        if (d < 0) ok = false;
                        else h = (h << 4) | uint64_t(d);
                    }
                    if (ok) {
                        closeTexManifest.insert(h);
                        size_t c = i + 16;
                        while (c < e && (tbytes[c] == ' ' || tbytes[c] == '\t')) c++;
                        if (c < e && tbytes[c] == '1') closeCutoutSet.insert(h);
                    }
                }
                i = e + 1;
                if (i < tbytes.size() && tbytes[i - 1] == '\r' && tbytes[i] == '\n') i++;
            }
        }
        std::vector<uint8_t> pbytes;
        if (readFile("terrain/close_patches.txt", pbytes)) {
            size_t i = 0;
            while (i < pbytes.size()) {
                size_t e = i;
                while (e < pbytes.size() && pbytes[e] != '\n' && pbytes[e] != '\r') e++;
                if (e > i && pbytes[i] != '#') {
                    std::string line(reinterpret_cast<const char*>(&pbytes[i]), e - i);
                    int cx = 0, cz = 0, isHd = 0;
                    char fname[96] = {};
                    if (sscanf(line.c_str(), "%d %d %95s %d", &cx, &cz, fname, &isHd) >= 3) {
                        closePatchFiles[solidKey(cx, cz)].push_back(std::string("terrain/") + fname);
                    }
                }
                i = e + 1;
                if (i < pbytes.size() && pbytes[i - 1] == '\r' && pbytes[i] == '\n') i++;
            }
        }
    }

    IDirect3DTexture9* closeTexFor(uint64_t texHash) {
        if (!texHash) return nullptr;
        auto it = closeTexCache.find(texHash);
        if (it != closeTexCache.end()) return it->second;
        if (!closeTerrainRead) readCloseTerrainManifests();
        if (!closeTexManifest.count(texHash)) {
            closeTexCache[texHash] = nullptr;
            return nullptr;
        }
        char path[80];
        snprintf(path, sizeof path, "terrain/close_tex/%08x%08x.dds",
                 unsigned(texHash >> 32), unsigned(texHash & 0xFFFFFFFFu));
        IDirect3DTexture9* t = loadTexture(path);
        if (t) texturesLoaded++;
        closeTexCache[texHash] = t;
        return t;
    }

    const ArchMesh* closePatchMeshFor(const std::string& relPath) {
        auto it = closePatchMeshCache.find(relPath);
        if (it != closePatchMeshCache.end()) return it->second;
        ArchMesh* m = new ArchMesh;
        if (!loadArchMesh(relPath.c_str(), *m)) {
            delete m;
            m = nullptr;
        }
        closePatchMeshCache[relPath] = m;
        return m;
    }

    IDirect3DTexture9* worldTexFor(uint64_t texHash) {
        if (!texHash) return nullptr;
        auto it = worldTexCache.find(texHash);
        if (it != worldTexCache.end()) return it->second;
        if (!texManifestRead) readTexManifest();
        if (texManifestOk && !texManifest.count(texHash)) {
            worldTexCache[texHash] = nullptr;
            return nullptr;
        }
        char path[64];
        snprintf(path, sizeof path, "textures/world/%08x%08x.dds",
                 unsigned(texHash >> 32), unsigned(texHash & 0xFFFFFFFFu));
        IDirect3DTexture9* t = loadTexture(path);
        if (t) texturesLoaded++;
        worldTexCache[texHash] = t;
        return t;
    }

    unsigned meshesLoaded = 0, texturesLoaded = 0, meshInstances = 0, boxInstances = 0, texturedInstances = 0;
    float groundY = 0;
    std::vector<float> groundH;
    int groundM = 0;
    float groundX0 = 0, groundZ0 = 0;

    struct Solid { float lo[3], hi[3]; };
    std::unordered_map<uint64_t, std::vector<Solid>> solids;
    static uint64_t solidKey(int cx, int cz) { return (uint64_t(uint32_t(cx + 0x8000)) << 32) | uint32_t(cz + 0x8000); }
    static constexpr float kSolidCell = 16.0f;
    static constexpr float kPlayerRadius = 0.5f, kPlayerHalfH = 1.0f, kStepUp = 0.6f;

    static constexpr int kHeightSide = 129;
    std::unordered_map<uint64_t, std::vector<float>> terrainHeights;

    float groundAt(float x, float z) const {
        const int tx = int(floorf(x / kTileSize)), tz = int(floorf(z / kTileSize));
        auto tile = terrainHeights.find(solidKey(tx, tz));
        if (tile != terrainHeights.end()) {
            const float fx = (x - tx*kTileSize)*0.25f, fz = (z - tz*kTileSize)*0.25f;
            const int ix = std::min(int(fx), kHeightSide-2), iz = std::min(int(fz), kHeightSide-2);
            const float* h = &tile->second[size_t(iz)*kHeightSide + ix];
            const float a = h[0], b = h[kHeightSide], c = h[kHeightSide+1], d = h[1];
            if (isfinite(a) && isfinite(b) && isfinite(c) && isfinite(d)) {
                const float u = fx-ix, v = fz-iz;
                return v >= u ? a+(c-b)*u+(b-a)*v : a+(d-a)*u+(c-d)*v;
            }
        }
        if (groundM < 2) return groundY;
        float fx = (x - groundX0) / kCellSize, fz = (z - groundZ0) / kCellSize;
        int gx = int(floorf(fx)), gz = int(floorf(fz));
        if (gx < 0 || gz < 0 || gx >= groundM - 1 || gz >= groundM - 1) return groundY;
        fx -= gx;
        fz -= gz;
        auto H = [&](int ix, int iz) { return groundH[size_t(iz) * groundM + ix]; };
        const float a = H(gx, gz), b = H(gx, gz + 1), c = H(gx + 1, gz + 1), d = H(gx + 1, gz);
        return (fz >= fx) ? a + (c - b) * fx + (b - a) * fz : a + (d - a) * fx + (c - d) * fz;
    }

    void addSolid(const Mat4& world) {
        Solid sd{{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}};
        for (int k = 0; k < 8; k++) {
            Vec3 c = transformPoint({float(k & 1), float((k >> 1) & 1), float((k >> 2) & 1)}, world);
            sd.lo[0] = fminf(sd.lo[0], c.x), sd.lo[1] = fminf(sd.lo[1], c.y), sd.lo[2] = fminf(sd.lo[2], c.z);
            sd.hi[0] = fmaxf(sd.hi[0], c.x), sd.hi[1] = fmaxf(sd.hi[1], c.y), sd.hi[2] = fmaxf(sd.hi[2], c.z);
        }
        const float w = sd.hi[0] - sd.lo[0], h = sd.hi[1] - sd.lo[1], dpt = sd.hi[2] - sd.lo[2];
        if (h < 0.4f || (w < 0.4f && dpt < 0.4f) || (w > 200.0f && dpt > 200.0f)) return;
        const int x0 = int(floorf(sd.lo[0] / kSolidCell)), x1 = int(floorf(sd.hi[0] / kSolidCell));
        const int z0 = int(floorf(sd.lo[2] / kSolidCell)), z1 = int(floorf(sd.hi[2] / kSolidCell));
        if ((x1 - x0 + 1) * (z1 - z0 + 1) > 64) return;
        for (int cz = z0; cz <= z1; cz++)
            for (int cx = x0; cx <= x1; cx++) solids[solidKey(cx, cz)].push_back(sd);
    }

    Vec3 clipCamera(Vec3 target, Vec3 desiredEye) const {
        Vec3 pivot{target.x, target.y + 0.45f, target.z};
        Vec3 dir = desiredEye - pivot;
        float dist = length(dir);
        if (dist < 0.5f) return desiredEye;

        const float minX = fminf(pivot.x, desiredEye.x), maxX = fmaxf(pivot.x, desiredEye.x);
        const float minZ = fminf(pivot.z, desiredEye.z), maxZ = fmaxf(pivot.z, desiredEye.z);
        const int cx0 = int(floorf(minX / kSolidCell)), cx1 = int(floorf(maxX / kSolidCell));
        const int cz0 = int(floorf(minZ / kSolidCell)), cz1 = int(floorf(maxZ / kSolidCell));

        float bestT = 1.0f;
        const float origin[3] = {pivot.x, pivot.y, pivot.z};
        const float ray[3] = {dir.x, dir.y, dir.z};

        for (int cz = cz0; cz <= cz1; cz++) {
            for (int cx = cx0; cx <= cx1; cx++) {
                auto it = solids.find(solidKey(cx, cz));
                if (it == solids.end()) continue;
                for (const Solid& sd : it->second) {
                    const float w = sd.hi[0] - sd.lo[0], h = sd.hi[1] - sd.lo[1], dpt = sd.hi[2] - sd.lo[2];
                    // Only clip against substantial walls/buildings; ignore thin poles and low props
                    if (h < 1.8f || fmaxf(w, dpt) < 2.0f) continue;
                    float t0 = 0.0f, t1 = bestT;
                    bool hit = true;
                    for (int a = 0; a < 3; a++) {
                        if (fabsf(ray[a]) < 1e-6f) {
                            if (origin[a] < sd.lo[a] || origin[a] > sd.hi[a]) { hit = false; break; }
                        } else {
                            float inv = 1.0f / ray[a];
                            float ta = (sd.lo[a] - origin[a]) * inv;
                            float tb = (sd.hi[a] - origin[a]) * inv;
                            if (ta > tb) { float tmp = ta; ta = tb; tb = tmp; }
                            if (ta > t0) t0 = ta;
                            if (tb < t1) t1 = tb;
                            if (t0 > t1) { hit = false; break; }
                        }
                    }
                    // Ignore boxes that already enclose the player pivot
                    if (hit && t0 > 0.03f && t0 < bestT) bestT = t0;
                }
            }
        }
        if (bestT < 1.0f) {
            float pullT = fmaxf(0.14f, bestT - 0.35f / dist);
            return pivot + dir * pullT;
        }
        return desiredEye;
    }

    float collide(Vec3& p) {
        float floorY = groundAt(p.x, p.z);
        const float feet = p.y - kPlayerHalfH;
        const int cx = int(floorf(p.x / kSolidCell)), cz = int(floorf(p.z / kSolidCell));
        for (int dz = -1; dz <= 1; dz++)
            for (int dx = -1; dx <= 1; dx++) {
                auto it = solids.find(solidKey(cx + dx, cz + dz));
                if (it == solids.end()) continue;
                for (const Solid& sd : it->second) {
                    if (p.x + kPlayerRadius <= sd.lo[0] || p.x - kPlayerRadius >= sd.hi[0] ||
                        p.z + kPlayerRadius <= sd.lo[2] || p.z - kPlayerRadius >= sd.hi[2])
                        continue;
                    if (feet >= sd.hi[1] - kStepUp) {
                        if (p.x >= sd.lo[0] && p.x <= sd.hi[0] && p.z >= sd.lo[2] && p.z <= sd.hi[2])
                            floorY = fmaxf(floorY, sd.hi[1]);
                        continue;
                    }
                    if (p.y + kPlayerHalfH <= sd.lo[1]) continue;
                    const float pushL = (p.x + kPlayerRadius) - sd.lo[0], pushR = sd.hi[0] - (p.x - kPlayerRadius);
                    const float pushB = (p.z + kPlayerRadius) - sd.lo[2], pushF = sd.hi[2] - (p.z - kPlayerRadius);
                    const float m = fminf(fminf(pushL, pushR), fminf(pushB, pushF));
                    if (m == pushL) p.x -= pushL;
                    else if (m == pushR) p.x += pushR;
                    else if (m == pushB) p.z -= pushB;
                    else p.z += pushF;
                }
            }
        return floorY;
    }

    SphereCullTree cullTree;
    std::vector<uint32_t> visible;
    std::vector<std::pair<float, uint32_t>> drawOrder;
    int tileX = -9999, tileZ = -9999, windowX = -9999, windowZ = -9999;
    int nearCellX = -9999, nearCellZ = -9999;
    int tilesLoaded = 0, tilesMissing = 0;
    unsigned statCandidates = 0, statDraws = 0, statTexDraws = 0, statCulledDist = 0, statInstances = 0, statTriangles = 0;
    unsigned statBudgetSkipped = 0, statFarLod = 0;
    size_t statNodes = 0, batchBytes = 0;
    int hudMode = 1;
    float fpsSmoothed = 30.0f;

    Vec3 pos{-1118.0f, 6.0f, -86.0f}, vel{};
    float yaw = 0, camYaw = 0.0f, camPitch = 0.18f, rumbleLeft = 0;
    Vec3 autoWalkVel{0, 0, 0};
    bool hasAutoWalk = false;

    Tile* tileAt(int tx, int tz) {
        for (Tile& t : tiles)
            if (t.tx == tx && t.tz == tz) return &t;
        return nullptr;
    }

    Tile* ensureTile(int tx, int tz) {
        if (Tile* existing = tileAt(tx, tz)) return existing->loaded ? existing : nullptr;
        char path[64];
        snprintf(path, sizeof path, "tiles/tile_%d_%d.e3i", tx, tz);
        Tile t;
        t.tx = tx, t.tz = tz;
        if (!loadTile(path, t)) {
            t.loaded = false;
            tiles.push_back(t);
            tilesMissing++;
            return nullptr;
        }
        tilesLoaded++;
        log("leonida: %s -> %u archetypes, %u instances", path, unsigned(t.archs.size()), unsigned(t.insts.size()));
        tiles.push_back(t);
        return &tiles.back();
    }

    void rebuildCullTree() {
        groupSource.resize(batches.size());
        for (uint32_t i = 0; i < groupSource.size(); i++) groupSource[i] = i;
        groupOffsets.assign({0u, uint32_t(batches.size())});
        const std::vector<CellBatch>& bs = batches;
        cullTree.build(groupSource, groupOffsets, [&bs](uint32_t id) {
            const CellBatch& b = bs[id];
            std::array<float, 4> s{b.center.x, b.center.y, b.center.z, b.radius};
            return s;
        });
    }

    void rebuildNearCells(int ncx, int ncz) {
        nearCellX = ncx, nearCellZ = ncz;
        buildBatches(false);
        rebuildCullTree();
        log("leonida: nearCell (%d,%d) pos=(%.1f,%.2f,%.1f) -> %u batches, %u KiB geom",
            ncx, ncz, pos.x, pos.y, pos.z, unsigned(batches.size()), unsigned(batchBytes / 1024));
    }

    void rebuildWindow(int cx, int cz) {
        windowX = cx, windowZ = cz;
        nearCellX = int(floorf(pos.x / kTexCellSize));
        nearCellZ = int(floorf(pos.z / kTexCellSize));
        resident.clear();
        residentArchs.clear();
        groupSource.clear();
        groupOffsets.clear();
        groupOffsets.push_back(0);
        for (int dz = -kTileRadius; dz <= kTileRadius; dz++) {
            for (int dx = -kTileRadius; dx <= kTileRadius; dx++) {
                Tile* t = ensureTile(cx + dx, cz + dz);
                if (t) appendTile(*t);
                groupOffsets.push_back(uint32_t(resident.size()));
            }
        }
        buildBatches(true);
        rebuildCullTree();
        log("leonida: window (%d,%d) resident=%u instances (%u real meshes [%u textured], %u boxes; %u meshes, %u textures loaded), "
            "%u archetypes -> %u batches, %u KiB geometry (16 B/v), tree=%u KiB",
            cx, cz, unsigned(resident.size()), meshInstances, texturedInstances, boxInstances,
            meshesLoaded, texturesLoaded, unsigned(residentArchs.size()), unsigned(batches.size()),
            unsigned(batchBytes / 1024), unsigned(cullTree.bytes() / 1024));
    }

    const ArchMesh* meshFor(uint32_t nameHash) {
        auto it = meshCache.find(nameHash);
        if (it != meshCache.end()) return it->second;
        if (!manifestRead) readMeshManifest();
        if (manifestOk && !meshManifest.count(nameHash)) {
            meshCache[nameHash] = nullptr;
            return nullptr;
        }
        char path[48];
        snprintf(path, sizeof path, "meshes/%08x.e3p", unsigned(nameHash));
        ArchMesh* m = new ArchMesh;
        if (!loadArchMesh(path, *m)) {
            delete m;
            m = nullptr;
        } else {
            meshesLoaded++;
        }
        meshCache[nameHash] = m;
        return m;
    }

    void releaseBatches() {
        for (size_t i = 0; i < batches.size(); ++i) {
            CellBatch& b = batches[i];
            if (b.vb) b.vb->Release();
            if (b.ib) b.ib->Release();
        }
        batches.clear();
        batchBytes = 0;
    }

    void emitCompactBatch(const std::vector<Vertex>& v, const std::vector<uint16_t>& idx,
                          Vec3 lo, Vec3 hi, float reach, unsigned instCount,
                          IDirect3DTexture9* tex, Vec4 tint, BatchLodMode lodMode, float lodX, float lodZ,
                          bool cutout = false, float meshRange = kMeshLodDist) {
        if (v.empty() || idx.empty()) return;
        Vec3 center = (lo + hi) * 0.5f;
        Vec3 half = (hi - lo) * 0.5f;
        if (half.x < 0.01f) half.x = 0.01f;
        if (half.y < 0.01f) half.y = 0.01f;
        if (half.z < 0.01f) half.z = 0.01f;
        Vec3 invHalf{1.0f / half.x, 1.0f / half.y, 1.0f / half.z};

        float maxAbsUv = 1.0f;
        for (size_t k = 0; k < v.size(); k++) {
            float au = fabsf(v[k].u), av = fabsf(v[k].v);
            if (au > maxAbsUv) maxAbsUv = au;
            if (av > maxAbsUv) maxAbsUv = av;
        }
        float uvScale = ceilf(maxAbsUv * 1.002f);
        if (uvScale < 1.0f) uvScale = 1.0f;
        if (uvScale > 1024.0f) uvScale = 1024.0f;
        const float invUvScale = 1.0f / uvScale;

        std::vector<CompactVertex> cv(v.size());
        for (size_t k = 0; k < v.size(); k++) cv[k] = packCompactVertex(v[k], center, invHalf, invUvScale);

        CellBatch b;
        b.vb = createVertexBuffer(cv.data(), unsigned(cv.size() * sizeof(CompactVertex)));
        b.ib = createIndexBuffer(idx.data(), unsigned(idx.size()));
        b.tex = tex ? tex : white;
        b.vertices = unsigned(cv.size());
        b.triangles = unsigned(idx.size() / 3);
        b.instances = instCount;
        b.center = center;
        b.radius = length(half);
        b.reach = reach;
        b.lodMode = lodMode;
        b.meshRange = meshRange;
        b.cutout = cutout;
        b.lodX = lodX, b.lodZ = lodZ;
        b.centerScale = {center.x, center.y, center.z, uvScale};
        b.halfExt = {half.x, half.y, half.z, 0.0f};
        b.tint = tint;
        batchBytes += cv.size() * sizeof(CompactVertex) + idx.size() * sizeof(uint16_t);
        batches.push_back(b);
    }

    void ensureTerrainTileData(int x, int z) {
        const uint64_t tkey = solidKey(x, z);
        if (terrainHeights.count(tkey)) return;
        char path[96];
        snprintf(path, sizeof path, "terrain/surface_%d_%d.hgt", x, z);
        std::vector<uint8_t> heightData;
        if (!readFile(path, heightData) || heightData.size() != kHeightSide * kHeightSide * 4) return;
        std::vector<float>& heights = terrainHeights[tkey];
        heights.resize(kHeightSide * kHeightSide);
        for (size_t i = 0; i < heights.size(); ++i) heights[i] = rdF32(heightData.data() + 4 * i);

        uint64_t sheetHash = (uint64_t(0x74330000u) << 32) |
                             (uint64_t(uint32_t(x) & 0xFFFFu) << 16) |
                             uint64_t(uint32_t(z) & 0xFFFFu);
        snprintf(path, sizeof path, "terrain/%08x%08x.dds", unsigned(sheetHash >> 32), unsigned(sheetHash));
        terrainSheetTexCache[tkey] = loadTexture(path);
    }

    void emitTerrainBatches() {
        if (!closeTerrainRead) readCloseTerrainManifests();

        // 1. Collect close-range 64 m HD / LOD fallback patches in the 3x3 cell window around the player,
        //    merging sub-parts across the window by (cutout, texHash) to preserve detail with minimal draws.
        struct ClosePartRef {
            bool cutout;
            uint64_t texHash;
            IDirect3DTexture9* tex;
            const ArchMesh* mesh;
            uint16_t partIdx;
        };
        std::vector<ClosePartRef> closeRefs;
        std::unordered_set<uint64_t> activeCloseCells;

        for (int dz = -kCloseTerrainRadius; dz <= kCloseTerrainRadius; ++dz) {
            for (int dx = -kCloseTerrainRadius; dx <= kCloseTerrainRadius; ++dx) {
                const int cx = nearCellX + dx, cz = nearCellZ + dz;
                const uint64_t ckey = solidKey(cx, cz);
                auto it = closePatchFiles.find(ckey);
                if (it == closePatchFiles.end()) continue;
                bool cellLoaded = false;
                for (const std::string& fpath : it->second) {
                    const ArchMesh* m = closePatchMeshFor(fpath);
                    if (!m || m->parts.empty()) continue;
                    cellLoaded = true;
                    for (size_t pi = 0; pi < m->parts.size(); ++pi) {
                        const MeshPart& mp = m->parts[pi];
                        IDirect3DTexture9* tex = closeTexFor(mp.texHash);
                        if (!tex) continue;
                        bool cut = closeCutoutSet.count(mp.texHash) > 0;
                        closeRefs.push_back({cut, mp.texHash, tex, m, uint16_t(pi)});
                    }
                }
                if (cellLoaded) activeCloseCells.insert(ckey);
            }
        }

        std::sort(closeRefs.begin(), closeRefs.end(), [](const ClosePartRef& a, const ClosePartRef& b) {
            if (a.cutout != b.cutout) return a.cutout < b.cutout;
            return a.texHash < b.texHash;
        });

        std::vector<Vertex> v;
        std::vector<uint16_t> idx;
        size_t ci = 0;
        while (ci < closeRefs.size()) {
            const bool cut = closeRefs[ci].cutout;
            const uint64_t th = closeRefs[ci].texHash;
            IDirect3DTexture9* tex = closeRefs[ci].tex;
            v.clear();
            idx.clear();
            Vec3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
            size_t cj = ci;
            for (; cj < closeRefs.size() && closeRefs[cj].cutout == cut && closeRefs[cj].texHash == th; ++cj) {
                const ArchMesh* m = closeRefs[cj].mesh;
                const MeshPart& mp = m->parts[closeRefs[cj].partIdx];
                if (v.size() + mp.vCount > kBatchMaxVerts) break;
                const uint16_t base = uint16_t(v.size());
                for (uint32_t vk = 0; vk < mp.vCount; ++vk) {
                    const Vertex& sv = m->v[mp.vFirst + vk];
                    v.push_back(sv);
                    lo = {fminf(lo.x, sv.px), fminf(lo.y, sv.py), fminf(lo.z, sv.pz)};
                    hi = {fmaxf(hi.x, sv.px), fmaxf(hi.y, sv.py), fmaxf(hi.z, sv.pz)};
                }
                for (uint32_t ik = 0; ik < mp.idxCount; ++ik) {
                    idx.push_back(uint16_t(base + (m->i[mp.firstIdx + ik] - mp.vFirst)));
                }
            }
            if (cj == ci) { ++ci; continue; }
            emitCompactBatch(v, idx, lo, hi, 260.0f, 0, tex, {1, 1, 1, 1}, kBatchAlways, 0, 0, cut);
            if (cut) {
                batches.back().blended = true;
                batches.back().tint.w = 0.05f;
            }
            ci = cj;
        }

        // 2. Emit continuous 4 m stitched base terrain sheets across the 3x3 resident tiles.
        //    Vertices strictly interior to active close-range 64 m cells depress by 0.55 m so coarse 4 m ramps
        //    never poke through 3D road curbs/gutters while still sealing any open building foundations underneath.
        for (int tz = windowZ - kTileRadius; tz <= windowZ + kTileRadius; ++tz) {
            for (int tx = windowX - kTileRadius; tx <= windowX + kTileRadius; ++tx) {
                const uint64_t tkey = solidKey(tx, tz);
                auto hit = terrainHeights.find(tkey);
                if (hit == terrainHeights.end()) continue;
                const std::vector<float>& h = hit->second;
                IDirect3DTexture9* sheetTex = terrainSheetTexCache[tkey];

                auto H = [&](int gx, int gz) {
                    gx = gx < 0 ? 0 : (gx >= kHeightSide ? kHeightSide - 1 : gx);
                    gz = gz < 0 ? 0 : (gz >= kHeightSide ? kHeightSide - 1 : gz);
                    return h[size_t(gz) * kHeightSide + gx];
                };

                for (int qz = 0; qz <= 64; qz += 64) {
                    for (int qx = 0; qx <= 64; qx += 64) {
                        v.clear();
                        idx.clear();
                        v.reserve(65 * 65);
                        idx.reserve(64 * 64 * 6);
                        Vec3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
                        for (int lz = 0; lz <= 64; ++lz) {
                            const int iz = qz + lz;
                            const float wz = float(tz) * kTileSize + 4.0f * float(iz);
                            const int cz0 = int(floorf((wz - 0.1f) / kTexCellSize));
                            const int cz1 = int(floorf((wz + 0.1f) / kTexCellSize));
                            for (int lx = 0; lx <= 64; ++lx) {
                                const int ix = qx + lx;
                                const float wx = float(tx) * kTileSize + 4.0f * float(ix);
                                float wy = h[size_t(iz) * kHeightSide + ix];
                                if (!activeCloseCells.empty()) {
                                    const int cx0 = int(floorf((wx - 0.1f) / kTexCellSize));
                                    const int cx1 = int(floorf((wx + 0.1f) / kTexCellSize));
                                    if (activeCloseCells.count(solidKey(cx0, cz0)) &&
                                        activeCloseCells.count(solidKey(cx1, cz0)) &&
                                        activeCloseCells.count(solidKey(cx0, cz1)) &&
                                        activeCloseCells.count(solidKey(cx1, cz1))) {
                                        wy -= 0.55f;
                                    }
                                }
                                const float ddx = (H(ix + 1, iz) - H(ix - 1, iz)) * 0.125f;
                                const float ddz = (H(ix, iz + 1) - H(ix, iz - 1)) * 0.125f;
                                const float invLen = 1.0f / sqrtf(ddx * ddx + 1.0f + ddz * ddz);
                                v.push_back({wx, wy, wz, -ddx * invLen, invLen, -ddz * invLen,
                                             float(ix) * (1.0f / 128.0f), 1.0f - float(iz) * (1.0f / 128.0f)});
                                lo = {fminf(lo.x, wx), fminf(lo.y, wy), fminf(lo.z, wz)};
                                hi = {fmaxf(hi.x, wx), fmaxf(hi.y, wy), fmaxf(hi.z, wz)};
                            }
                        }
                        for (int lz = 0; lz < 64; ++lz) {
                            for (int lx = 0; lx < 64; ++lx) {
                                uint16_t a = uint16_t(lz * 65 + lx);
                                uint16_t b = uint16_t(a + 65);
                                uint16_t c = uint16_t(b + 1);
                                uint16_t d = uint16_t(a + 1);
                                idx.push_back(a); idx.push_back(b); idx.push_back(c);
                                idx.push_back(a); idx.push_back(c); idx.push_back(d);
                            }
                        }
                        emitCompactBatch(v, idx, lo, hi, kFarPlane, 0, sheetTex, {1, 1, 1, 1}, kBatchAlways, 0, 0);
                    }
                }
            }
        }
    }

    void buildBatches(bool rebuildSolids) {
        releaseBatches();
        if (rebuildSolids) {
            for (int z = windowZ - kTileRadius; z <= windowZ + kTileRadius; ++z)
                for (int x = windowX - kTileRadius; x <= windowX + kTileRadius; ++x)
                    ensureTerrainTileData(x, z);
            solids.clear();
            for (const Inst& n : resident) addSolid(n.world);
        }
        emitTerrainBatches();
        meshInstances = boxInstances = texturedInstances = 0;

        struct MeshPartItem {
            uint64_t cellKey;
            uint64_t texKey;
            uint32_t id;
            uint16_t partIdx;
            bool cutout;
            const ArchMesh* am;
            IDirect3DTexture9* tex;
            float cellCx, cellCz;
        };
        struct FarInstItem {
            unsigned paletteSlot;
            uint64_t cellKey;
            uint32_t id;
            float cellCx, cellCz;
            float meshRange;
        };
        std::vector<MeshPartItem> meshItems;
        std::vector<FarInstItem> farItems;
        std::vector<std::pair<uint64_t, uint32_t>> boxOrder;
        meshItems.reserve(resident.size() / 2);
        farItems.reserve(resident.size());
        boxOrder.reserve(resident.size());

        for (uint32_t id = 0; id < resident.size(); id++) {
            const Inst& n = resident[id];
            const ArchMesh* am = meshFor(n.nameHash);
            if (am && !am->parts.empty()) {
                int tgx = int(floorf(n.center.x / kTexCellSize));
                int tgz = int(floorf(n.center.z / kTexCellSize));
                const bool inNearWindow = (abs(tgx - nearCellX) <= kNearCellRadius) &&
                                          (abs(tgz - nearCellZ) <= kNearCellRadius);
                uint64_t cellKey = (uint64_t(uint32_t(tgx + 0x8000)) << 32) | uint32_t(tgz + 0x8000);
                float cellCx = (float(tgx) + 0.5f) * kTexCellSize;
                float cellCz = (float(tgz) + 0.5f) * kTexCellSize;
                const bool nearLarge = inNearWindow && n.radius >= 18.0f;
                cellKey = (cellKey << 1) | uint64_t(nearLarge);

                bool anyTex = false;
                unsigned slot = 0, majorIndices = 0;
                for (size_t pi = 0; pi < am->parts.size(); pi++) {
                    const MeshPart& mp = am->parts[pi];
                    if (mp.idxCount > majorIndices) {
                        auto color = proxySlots.find(mp.texHash);
                        if (color != proxySlots.end()) {
                            majorIndices = mp.idxCount;
                            slot = color->second;
                        }
                    }
                    IDirect3DTexture9* tex = (inNearWindow && mp.texHash) ? worldTexFor(mp.texHash) : nullptr;
                    if (mp.texHash && (tex || (!inNearWindow && (!texManifestOk || texManifest.count(mp.texHash)))))
                        anyTex = true;
                    if (inNearWindow) {
                        uint64_t texKey = tex ? mp.texHash : 0;
                        bool cut = tex && cutoutTexSet.count(mp.texHash) > 0;
                        meshItems.push_back({cellKey, texKey, id, uint16_t(pi), cut, am, tex, cellCx, cellCz});
                    }
                }
                if (inNearWindow) {
                    farItems.push_back({slot, cellKey, id, cellCx, cellCz, nearLarge ? 160.0f : kMeshLodDist});
                } else {
                    // Outside the 5x5 resident near window, no kBatchNearMesh exists; batch proxy boxes by 256 m quadrants.
                    int qx = int(floorf(n.center.x / kOuterFarCellSize));
                    int qz = int(floorf(n.center.z / kOuterFarCellSize));
                    uint64_t outerKey = (1ULL << 62) |
                                        (uint64_t(uint32_t(qx + 0x8000)) << 32) |
                                        (uint64_t(uint32_t(qz + 0x8000)) << 2) |
                                        uint64_t(n.lodDist > 110.0f ? 1u : 0u);
                    float qCx = (float(qx) + 0.5f) * kOuterFarCellSize;
                    float qCz = (float(qz) + 0.5f) * kOuterFarCellSize;
                    farItems.push_back({slot, outerKey, id, qCx, qCz, 0.0f});
                }
                meshInstances++;
                if (anyTex) texturedInstances++;
            } else {
                const uint32_t gx = uint32_t(int(floorf(n.center.x / kBoxCellSize)) + 0x8000);
                const uint32_t gz = uint32_t(int(floorf(n.center.z / kBoxCellSize)) + 0x8000);
                const uint64_t cls = n.lodDist > kSmallLodDist ? 1 : 0;
                boxOrder.push_back({(uint64_t(gx) << 33) | (uint64_t(gz) << 1) | cls, id});
                boxInstances++;
            }
        }

        std::vector<Vertex> boxV, v;
        std::vector<uint16_t> boxI, idx;
        buildUnitBox(boxV, boxI, false);

        // 1a. Near real-mesh parts within the resident window, grouped by (cell, structure size, cutout, texture):
        std::sort(meshItems.begin(), meshItems.end(), [](const MeshPartItem& a, const MeshPartItem& b) {
            if (a.cellKey != b.cellKey) return a.cellKey < b.cellKey;
            if (a.cutout != b.cutout) return a.cutout < b.cutout;
            if (a.texKey != b.texKey) return a.texKey < b.texKey;
            if (a.id != b.id) return a.id < b.id;
            return a.partIdx < b.partIdx;
        });

        size_t i = 0;
        while (i < meshItems.size()) {
            const uint64_t cellKey = meshItems[i].cellKey;
            const bool cutout = meshItems[i].cutout;
            const uint64_t texKey = meshItems[i].texKey;
            IDirect3DTexture9* tex = meshItems[i].tex;
            const float cellCx = meshItems[i].cellCx, cellCz = meshItems[i].cellCz;
            v.clear();
            idx.clear();
            Vec3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
            float reach = 0;
            size_t j = i;
            for (; j < meshItems.size() && meshItems[j].cellKey == cellKey &&
                   meshItems[j].cutout == cutout && meshItems[j].texKey == texKey;
                 j++) {
                const Inst& n = resident[meshItems[j].id];
                const ArchMesh* am = meshItems[j].am;
                const MeshPart& mp = am->parts[meshItems[j].partIdx];
                if (v.size() + mp.vCount > kBatchMaxVerts) break;
                const uint16_t base = uint16_t(v.size());
                for (uint32_t vk = 0; vk < mp.vCount; vk++) {
                    const Vertex& c = am->v[mp.vFirst + vk];
                    Vec3 p = transformPoint({c.px, c.py, c.pz}, n.meshWorld);
                    Vec3 nn = normalize(transformDir({c.nx, c.ny, c.nz}, n.meshWorld));
                    v.push_back({p.x, p.y, p.z, nn.x, nn.y, nn.z, c.u, c.v});
                    lo = {fminf(lo.x, p.x), fminf(lo.y, p.y), fminf(lo.z, p.z)};
                    hi = {fmaxf(hi.x, p.x), fmaxf(hi.y, p.y), fmaxf(hi.z, p.z)};
                }
                for (uint32_t ik = 0; ik < mp.idxCount; ik++) {
                    uint16_t localVi = uint16_t(am->i[mp.firstIdx + ik] - mp.vFirst);
                    idx.push_back(uint16_t(base + localVi));
                }
                reach = fmaxf(reach, n.lodDist * 4.0f + 24.0f);
            }
            if (j == i) { i++; continue; }
            Vec4 tint{1.0f, 1.0f, 1.0f, 1.0f};
            if (!tex) {
                float shade = 0.72f + 0.18f * float((uint32_t(cellKey) * 2654435761u) >> 29) / 7.0f;
                tint = {shade, shade * 0.97f, shade * 0.92f, 1.0f};
            }
            emitCompactBatch(v, idx, lo, hi, reach, unsigned(j - i), tex, tint, kBatchNearMesh, cellCx, cellCz, cutout,
                             (cellKey & 1) ? 160.0f : kMeshLodDist);
            // This shared weathering layer uses continuous alpha on the wall and facade.
            if (texKey == 0x0e5350d3d7cbb68dULL && cutout) {
                batches.back().blended = true;
                batches.back().tint.w = 0.0f;
            }
            i = j;
        }

        // 1b. Shared far-LOD proxy-box batch (64 m cells inside near window; 256 m quadrants outside):
        std::sort(farItems.begin(), farItems.end(), [](const FarInstItem& a, const FarInstItem& b) {
            return a.cellKey != b.cellKey ? a.cellKey < b.cellKey : a.id < b.id;
        });
        size_t fi = 0;
        while (fi < farItems.size()) {
            const uint64_t cellKey = farItems[fi].cellKey;
            const float cellCx = farItems[fi].cellCx, cellCz = farItems[fi].cellCz;
            const float mRange = farItems[fi].meshRange;
            v.clear();
            idx.clear();
            Vec3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
            float reach = 0;
            size_t fj = fi;
            for (; fj < farItems.size() && farItems[fj].cellKey == cellKey; fj++) {
                if (v.size() + boxV.size() > kBatchMaxVerts) break;
                const Inst& n = resident[farItems[fj].id];
                const unsigned slot = farItems[fj].paletteSlot;
                const float u = (float(slot % paletteWidth) + 0.5f) / paletteWidth;
                const float uvY = (float(slot / paletteWidth) + 0.5f) / paletteWidth;
                const uint16_t base = uint16_t(v.size());
                for (const Vertex& c : boxV) {
                    Vec3 p = transformPoint({c.px, c.py, c.pz}, n.world);
                    Vec3 nn = normalize(transformDir({c.nx, c.ny, c.nz}, n.world));
                    v.push_back({p.x, p.y, p.z, nn.x, nn.y, nn.z, u, uvY});
                    lo = {fminf(lo.x, p.x), fminf(lo.y, p.y), fminf(lo.z, p.z)};
                    hi = {fmaxf(hi.x, p.x), fmaxf(hi.y, p.y), fmaxf(hi.z, p.z)};
                }
                for (uint16_t k : boxI) idx.push_back(uint16_t(base + k));
                reach = fmaxf(reach, n.lodDist * 4.0f + 24.0f);
            }
            if (fj == fi) { fi++; continue; }
            float shade = 0.70f + 0.20f * float((uint32_t(cellKey) * 2654435761u) >> 29) / 7.0f;
            emitCompactBatch(v, idx, lo, hi, reach, unsigned(fj - fi), proxyPalette,
                             proxyPalette ? Vec4{1, 1, 1, 1} : Vec4{shade, shade * 0.97f, shade * 0.92f, 1.0f},
                             kBatchFarBox, cellCx, cellCz, false, mRange);
            fi = fj;
        }

        // 2. Unmatched placements: untextured proxy boxes batched by (192 m cell, size class).
        std::sort(boxOrder.begin(), boxOrder.end());
        i = 0;
        while (i < boxOrder.size()) {
            const uint64_t key = boxOrder[i].first;
            v.clear();
            idx.clear();
            Vec3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
            float reach = 0;
            size_t j = i;
            for (; j < boxOrder.size() && boxOrder[j].first == key; j++) {
                if (v.size() + boxV.size() > kBatchMaxVerts) break;
                const Inst& n = resident[boxOrder[j].second];
                const uint16_t base = uint16_t(v.size());
                for (const Vertex& c : boxV) {
                    Vec3 p = transformPoint({c.px, c.py, c.pz}, n.world);
                    Vec3 nn = normalize(transformDir({c.nx, c.ny, c.nz}, n.world));
                    v.push_back({p.x, p.y, p.z, nn.x, nn.y, nn.z, c.u, c.v});
                    lo = {fminf(lo.x, p.x), fminf(lo.y, p.y), fminf(lo.z, p.z)};
                    hi = {fmaxf(hi.x, p.x), fmaxf(hi.y, p.y), fmaxf(hi.z, p.z)};
                }
                for (uint16_t k : boxI) idx.push_back(uint16_t(base + k));
                reach = fmaxf(reach, n.lodDist * 4.0f + 24.0f);
            }
            if (j == i) { i++; continue; }
            float shade = 0.70f + 0.20f * float((uint32_t(key) * 2654435761u) >> 29) / 7.0f;
            emitCompactBatch(v, idx, lo, hi, reach, unsigned(j - i), nullptr,
                             {shade, shade * 0.97f, shade * 0.92f, 1.0f}, kBatchAlways, 0, 0);
            i = j;
        }
        buildGround();
    }

    void buildGround() {
        if (resident.empty()) return;
        const int cellsPerTile = int(kTileSize / kCellSize);
        const int n = (2 * kTileRadius + 1) * cellsPerTile;
        const float x0 = float(windowX - kTileRadius) * kTileSize, z0 = float(windowZ - kTileRadius) * kTileSize;
        std::vector<std::vector<float>> heights(size_t(n) * n);
        std::vector<float> all;
        all.reserve(resident.size());
        for (const Inst& in : resident) {
            int gx = int(floorf((in.center.x - x0) / kCellSize)), gz = int(floorf((in.center.z - z0) / kCellSize));
            all.push_back(in.baseY);
            if (gx >= 0 && gz >= 0 && gx < n && gz < n) heights[size_t(gz) * n + gx].push_back(in.baseY);
        }
        std::sort(all.begin(), all.end());
        const float median = all[all.size() / 2];
        groundY = median;
        std::vector<float> ch(size_t(n) * n, 0.0f);
        std::vector<char> known(size_t(n) * n, 0);
        for (int i = 0; i < n * n; i++) {
            std::vector<float>& h = heights[size_t(i)];
            if (h.size() >= 3) {
                std::sort(h.begin(), h.end());
                ch[size_t(i)] = h[h.size() / 5];
                known[size_t(i)] = 1;
            }
        }
        for (int pass = 0; pass < n; pass++) {
            bool any = false;
            std::vector<char> next = known;
            for (int gz = 0; gz < n; gz++)
                for (int gx = 0; gx < n; gx++) {
                    size_t i = size_t(gz) * n + gx;
                    if (known[i]) continue;
                    float sum = 0;
                    int cnt = 0;
                    const int dx[4] = {1, -1, 0, 0}, dz[4] = {0, 0, 1, -1};
                    for (int k = 0; k < 4; k++) {
                        int x = gx + dx[k], z = gz + dz[k];
                        if (x < 0 || z < 0 || x >= n || z >= n || !known[size_t(z) * n + x]) continue;
                        sum += ch[size_t(z) * n + x];
                        cnt++;
                    }
                    if (cnt) { ch[i] = sum / cnt; next[i] = 1; any = true; }
                }
            known.swap(next);
            if (!any) break;
        }
        for (int i = 0; i < n * n; i++)
            if (!known[size_t(i)]) ch[size_t(i)] = median;
        const int m = n + 1;
        std::vector<float> hy(size_t(m) * m);
        for (int vz = 0; vz < m; vz++)
            for (int vx = 0; vx < m; vx++) {
                float sum = 0;
                int cnt = 0;
                for (int dz = -1; dz <= 0; dz++)
                    for (int dx = -1; dx <= 0; dx++) {
                        int x = vx + dx, z = vz + dz;
                        if (x < 0 || z < 0 || x >= n || z >= n) continue;
                        sum += ch[size_t(z) * n + x];
                        cnt++;
                    }
                hy[size_t(vz) * m + vx] = sum / cnt - 0.05f;
            }
        groundH = hy;
        for (float& h : groundH) h += 0.05f;
        groundM = m;
        groundX0 = x0;
        groundZ0 = z0;
        std::vector<Vertex> v;
        std::vector<uint16_t> idx;
        v.reserve(size_t(m) * m);
        Vec3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
        for (int vz = 0; vz < m; vz++)
            for (int vx = 0; vx < m; vx++) {
                auto H = [&](int x, int z) {
                    x = x < 0 ? 0 : (x >= m ? m - 1 : x);
                    z = z < 0 ? 0 : (z >= m ? m - 1 : z);
                    return hy[size_t(z) * m + x];
                };
                float ddx = (H(vx + 1, vz) - H(vx - 1, vz)) / (2 * kCellSize);
                float ddz = (H(vx, vz + 1) - H(vx, vz - 1)) / (2 * kCellSize);
                float len = sqrtf(ddx * ddx + 1 + ddz * ddz);
                Vec3 p{x0 + vx * kCellSize, hy[size_t(vz) * m + vx], z0 + vz * kCellSize};
                lo = {fminf(lo.x, p.x), fminf(lo.y, p.y), fminf(lo.z, p.z)};
                hi = {fmaxf(hi.x, p.x), fmaxf(hi.y, p.y), fmaxf(hi.z, p.z)};
                v.push_back({p.x, p.y, p.z, -ddx / len, 1 / len, -ddz / len,
                             float(vx) * 0.5f, float(vz) * 0.5f});
            }
        for (int gz = 0; gz < n; gz++)
            for (int gx = 0; gx < n; gx++) {
                if (terrainHeights.count(solidKey(windowX-kTileRadius+gx/cellsPerTile,
                                                windowZ-kTileRadius+gz/cellsPerTile))) continue;
                uint16_t a0 = uint16_t(gz * m + gx), b0 = uint16_t((gz + 1) * m + gx);
                uint16_t c0 = uint16_t((gz + 1) * m + gx + 1), d0 = uint16_t(gz * m + gx + 1);
                uint16_t q[6] = {a0, b0, c0, a0, c0, d0};
                for (uint16_t i : q) idx.push_back(i);
            }
        emitCompactBatch(v, idx, lo, hi, 1e9f, 0, nullptr, {0.42f, 0.46f, 0.36f, 1.0f}, kBatchAlways, 0, 0);
    }

    void appendTile(const Tile& t) {
        const uint32_t archBase = uint32_t(residentArchs.size());
        for (const ArchDef& a : t.archs) residentArchs.push_back(&a);
        for (const RawInst& ri : t.insts) {
            if (ri.arch >= t.archs.size()) continue;
            const ArchDef& a = t.archs[ri.arch];
            Inst n;
            n.arch = archBase + ri.arch;
            n.lodDist = a.lodDist;
            float sxy = (ri.scaleXY > 0.001f) ? ri.scaleXY : 1.0f;
            float sz = (ri.scaleZ > 0.001f) ? ri.scaleZ : 1.0f;
            Mat4 rot = rotationY(ri.yaw);
            if (ri.hasRot) {
                rot = Mat4::identity();
                for (int r = 0; r < 3; r++)
                    for (int c = 0; c < 3; c++) rot.m[r * 4 + c] = ri.rot[r * 3 + c];
            }
            n.meshWorld = scaling({sxy, sz, sxy}) * rot * translation({ri.x, ri.y, ri.z});
            n.world = a.boxToLocal * n.meshWorld;
            n.baseY = ri.y;
            n.nameHash = a.nameHash;
            Vec3 lo{a.lo[0] * sxy, a.lo[1] * sz, a.lo[2] * sxy};
            Vec3 hi{a.hi[0] * sxy, a.hi[1] * sz, a.hi[2] * sxy};
            Vec3 localCentre{(a.lo[0] + a.hi[0]) * 0.5f, (a.lo[1] + a.hi[1]) * 0.5f, (a.lo[2] + a.hi[2]) * 0.5f};
            n.center = transformPoint(localCentre, n.meshWorld);
            Vec3 half{(hi.x - lo.x) * 0.5f, (hi.y - lo.y) * 0.5f, (hi.z - lo.z) * 0.5f};
            n.radius = length(half);
            if (n.radius < 0.05f) n.radius = 0.05f;
            resident.push_back(n);
        }
    }

public:
    void configure(Config& c) override { c.title = "Leonida_X360"; }

    bool init() override {
        std::vector<Vertex> v;
        std::vector<uint16_t> i;
        const float h = 0.5f;
        addQuad(v, i, {0, h, 0}, {h, 0, 0}, {0, 0, h}, {0, 1, 0}, 1);
        addQuad(v, i, {0, -h, 0}, {-h, 0, 0}, {0, 0, h}, {0, -1, 0}, 1);
        addQuad(v, i, {h, 0, 0}, {0, 0, h}, {0, h, 0}, {1, 0, 0}, 1);
        addQuad(v, i, {-h, 0, 0}, {0, 0, -h}, {0, h, 0}, {-1, 0, 0}, 1);
        addQuad(v, i, {0, 0, h}, {-h, 0, 0}, {0, h, 0}, {0, 0, 1}, 1);
        addQuad(v, i, {0, 0, -h}, {h, 0, 0}, {0, h, 0}, {0, 0, -1}, 1);
        cube.create(v, i);

        for (unsigned lod = 0; lod < kLodCount; lod++) {
            std::vector<Vertex> bv;
            std::vector<uint16_t> bi;
            if (lod == 0) buildUnitBox(bv, bi, true);
            else if (lod == 1) buildUnitBox(bv, bi, false);
            else buildCard(bv, bi);
            lodMesh[lod].create(bv, bi);
        }

        D3DVERTEXELEMENT9 elements[] = {
            {0, 0, D3DDECLTYPE_FLOAT3, 0, D3DDECLUSAGE_POSITION, 0},
            {0, 12, D3DDECLTYPE_FLOAT3, 0, D3DDECLUSAGE_NORMAL, 0},
            {0, 24, D3DDECLTYPE_FLOAT2, 0, D3DDECLUSAGE_TEXCOORD, 0},
            D3DDECL_END()};
        device()->CreateVertexDeclaration(elements, &decl);

        D3DVERTEXELEMENT9 batchElements[] = {
            {0, 0, D3DDECLTYPE_SHORT4N, 0, D3DDECLUSAGE_POSITION, 0},
            {0, 8, D3DDECLTYPE_UBYTE4N, 0, D3DDECLUSAGE_NORMAL, 0},
            {0, 12, D3DDECLTYPE_SHORT2N, 0, D3DDECLUSAGE_TEXCOORD, 0},
            D3DDECL_END()};
        device()->CreateVertexDeclaration(batchElements, &batchDecl);

        vs = vertexShader("lit");
        ps = pixelShader("lit");
        batchVs = vertexShader("batch");
        batchPs = pixelShader("batch");
        batchCutoutPs = pixelShader("batch_cutout");
        if (!decl || !batchDecl || !vs || !ps || !batchVs || !batchPs || !batchCutoutPs) return false;

        const char* playerName = getenv("E360_PLAYER");
        playerModel = loadModel(playerName && strcmp(playerName, "jason") == 0
                                ? "models/characters/jason.e3m" : "models/characters/lucia.e3m");

        uint32_t one[16];
        for (uint32_t& t : one) t = 0xFFFFFFFFu;
        white = createTexture(4, 4, one);
        loadProxyPalette();

        std::vector<int16_t> pcm(48000 / 6);
        for (size_t n = 0; n < pcm.size(); n++) {
            float t = float(n) / 48000.0f, env = 1.0f - float(n) / float(pcm.size());
            pcm[n] = int16_t(sinf(2 * kPi * (330 + 660 * t) * t) * env * 9000);
        }
        jumpSound = makeSound(pcm.data(), pcm.size(), 1, 48000);

        if (const char* sp = getenv("E360_SPAWN")) {
            float sx = pos.x, sz = pos.z, syaw = camYaw, spitch = camPitch;
            if (sscanf(sp, "%f,%f,%f,%f", &sx, &sz, &syaw, &spitch) >= 3)
                pos.x = sx, pos.z = sz, camYaw = syaw, camPitch = spitch;
        }
        if (const char* wk = getenv("E360_WALK")) {
            float wx = 0.0f, wz = 0.0f, wspd = 60.0f;
            if (sscanf(wk, "%f,%f,%f", &wx, &wz, &wspd) >= 2) {
                Vec3 wd{wx, 0.0f, wz};
                if (length(wd) > 1e-4f) {
                    autoWalkVel = normalize(wd) * wspd;
                    hasAutoWalk = true;
                }
            }
        }
        tileX = int(floorf(pos.x / kTileSize));
        tileZ = int(floorf(pos.z / kTileSize));
        rebuildWindow(tileX, tileZ);
        pos.y = groundAt(pos.x, pos.z) + kPlayerHalfH;
        log("leonida ready: tiles=%d (missing %d), resident=%u, meshes=%u, textures=%u",
            tilesLoaded, tilesMissing, unsigned(resident.size()), meshesLoaded, texturesLoaded);
        return true;
    }

    void update(float dt) override {
        const Pad& p = pad(0);
        if (p.hit(Back)) quit();
        if (p.hit(X)) hudMode = (hudMode + 1) % 3;
        camYaw += p.rx * 2.5f * dt;
        camPitch = clampf(camPitch - p.ry * 1.5f * dt, 0.1f, 1.3f);
        Vec3 fwd{-sinf(camYaw), 0, -cosf(camYaw)}, right{fwd.z * -1, 0, fwd.x};
        Vec3 move = fwd * p.ly + right * p.lx;
        float speed = p.held(RB) ? 90.0f : 18.0f;
        if (hasAutoWalk && length(move) <= 0.05f) {
            pos += autoWalkVel * dt;
            yaw = atan2f(autoWalkVel.x, autoWalkVel.z);
        } else {
            pos += move * (speed * dt);
            if (length(move) > 0.1f) yaw = atan2f(move.x, move.z);
        }
        const float floorY = collide(pos) + kPlayerHalfH;
        bool grounded = pos.y <= floorY + 0.05f;
        if (grounded && p.hit(A)) {
            vel.y = 7.0f;
            play(jumpSound, 0.8f, 1.0f);
            rumble(0, 0.4f, 0.2f);
            rumbleLeft = 0.15f;
        }
        vel.y -= 18.0f * dt;
        pos.y += vel.y * dt;
        if (pos.y < floorY) pos.y = floorY, vel.y = 0;
        if (rumbleLeft > 0 && (rumbleLeft -= dt) <= 0) rumble(0, 0, 0);

        const float gridOrigin = -float(kTileBias) * kTileSize;
        tileX = stableWorldTile(pos.x, gridOrigin, kTileSize, 2 * kTileBias, tileX + kTileBias) - kTileBias;
        tileZ = stableWorldTile(pos.z, gridOrigin, kTileSize, 2 * kTileBias, tileZ + kTileBias) - kTileBias;
        if (tileX != windowX || tileZ != windowZ) {
            rebuildWindow(tileX, tileZ);
        } else {
            const float scOrigin = -float(2 * kTileBias) * kTexCellSize;  // origin bias must match the +2*kTileBias previous/subtraction below (same world extent as the tile grid)
            int scx = stableWorldTile(pos.x, scOrigin, kTexCellSize, 4 * kTileBias, nearCellX + 2 * kTileBias) - 2 * kTileBias;
            int scz = stableWorldTile(pos.z, scOrigin, kTexCellSize, 4 * kTileBias, nearCellZ + 2 * kTileBias) - 2 * kTileBias;
            if (scx != nearCellX || scz != nearCellZ) rebuildNearCells(scx, scz);
        }

        if (dt > 1e-5f) fpsSmoothed = lerpf(fpsSmoothed, 1.0f / dt, 0.08f);
    }

    void drawMesh(const Mesh& m, const Mat4& world, const Mat4& viewProj, IDirect3DTexture9* tex, Vec4 tint) {
        IDirect3DDevice9* d = device();
        d->SetVertexDeclaration(decl);
        d->SetVertexShader(vs);
        d->SetPixelShader(ps);
        Mat4 wvp = world * viewProj;
        setVertexConstants(0, wvp.m, 4);
        setVertexConstants(4, world.m, 4);
        setPixelConstants(3, &tint.x, 1);
        d->SetTexture(0, tex);
        d->SetStreamSource(0, m.vb, 0, sizeof(Vertex));
        d->SetIndices(m.ib);
        d->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, m.vertices, 0, m.triangles);
    }

    void render() override {
        IDirect3DDevice9* d = device();
        d->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, D3DCOLOR_ARGB(255, 120, 170, 225), 1.0f, 0);
        d->SetRenderState(D3DRS_ZENABLE, TRUE);
        d->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
        d->SetRenderState(D3DRS_CULLMODE, D3DCULL_CCW);
        d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);

        Vec3 desiredEye = pos + Vec3{sinf(camYaw) * cosf(camPitch), sinf(camPitch), cosf(camYaw) * cosf(camPitch)} * 11.0f;
        Vec3 eye = clipCamera(pos, desiredEye);
        Mat4 view = lookAtLH(eye, pos, {0, 1, 0});
        Mat4 proj = perspectiveLH(60 * kPi / 180, float(width()) / float(height()), 0.2f, kFarPlane);
        Mat4 viewProj = view * proj;

        d->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
        d->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
        d->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_LINEAR);
        d->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_WRAP);
        d->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_WRAP);

        Vec4 light{0.45f, 0.8f, 0.4f, 0}, lightCol{0.9f, 0.85f, 0.75f, 1}, ambient{0.35f, 0.4f, 0.5f, 1};
        Vec3 l = normalize({light.x, light.y, light.z});
        light = {l.x, l.y, l.z, 0};
        setPixelConstants(0, &light.x, 1);
        setPixelConstants(1, &lightCol.x, 1);
        setPixelConstants(2, &ambient.x, 1);

        drawDistrict(eye, viewProj);
        if (playerModel) {
            Vec3 origin = pos;
            origin.y -= kPlayerHalfH + playerModel->boundsMin.y;
            drawModel(playerModel, rotationY(yaw) * translation(origin), viewProj);
        } else {
            drawMesh(cube, rotationY(yaw) * translation(pos), viewProj, white, {1.0f, 0.55f, 0.15f, 1});
        }
        drawHud();
    }

    void drawDistrict(Vec3 eye, const Mat4& viewProj) {
        statCandidates = statDraws = statTexDraws = statCulledDist = statInstances = statTriangles = statBudgetSkipped = 0;
        statFarLod = 0;
        if (batches.empty()) return;

        float planes[6][4];
        frustumPlanes(viewProj, planes);
        cullTree.query(planes, [](size_t) { return true; }, visible);
        statNodes = cullTree.testedNodes;
        statCandidates = unsigned(visible.size());

        drawOrder.clear();
        for (uint32_t id : visible) {
            const CellBatch& b = batches[id];
            // The tree returns entire leaves. Test the actual batch bounds before submitting.
            bool outside = false;
            for (const auto& plane : planes) {
                float side = plane[0] * b.center.x + plane[1] * b.center.y +
                             plane[2] * b.center.z + plane[3];
                float extent = fabsf(plane[0]) * b.halfExt.x + fabsf(plane[1]) * b.halfExt.y +
                               fabsf(plane[2]) * b.halfExt.z;
                if (side + extent < -0.05f) { outside = true; break; }
            }
            if (outside) continue;
            float dist = length(b.center - eye) - b.radius;
            if (dist < 0) dist = 0;
            if (dist > b.reach) { statCulledDist++; continue; }
            if (b.lodMode != kBatchAlways) {
                const float dx = b.lodX - eye.x, dz = b.lodZ - eye.z;
                const bool farCell = (b.meshRange <= 0.0f) || ((dx * dx + dz * dz) > (b.meshRange * b.meshRange));
                if (b.lodMode == kBatchNearMesh && farCell) continue;
                if (b.lodMode == kBatchFarBox && !farCell) continue;
            }
            // Draw opaque geometry front-to-back first for early-Z, then alpha-cutout batches;
            // lightly prioritize multi-instance / architectural batches so tiny props never starve landmarks.
            float sortKey = dist + (b.cutout ? 10000.0f : 0.0f) - fminf(float(b.triangles) * 0.01f, 35.0f);
            if (b.blended) sortKey = 30000.0f - dist;
            drawOrder.push_back({sortKey, id});
        }
        std::sort(drawOrder.begin(), drawOrder.end());

        IDirect3DDevice9* d = device();
        d->SetVertexDeclaration(batchDecl);
        d->SetVertexShader(batchVs);
        d->SetPixelShader(batchPs);
        d->SetRenderState(D3DRS_CULLMODE, D3DCULL_CCW);
        setVertexConstants(0, viewProj.m, 4);

        IDirect3DTexture9* boundTex = nullptr;
        bool boundCutout = false, blending = false;
        for (const auto& e : drawOrder) {
            if (statDraws >= kDrawBudget) { statBudgetSkipped++; continue; }
            const CellBatch& b = batches[e.second];
            if (b.blended != blending) {
                blending = b.blended;
                d->SetRenderState(D3DRS_ALPHABLENDENABLE, blending);
                d->SetRenderState(D3DRS_ZWRITEENABLE, !blending);
                if (blending) {
                    d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
                    d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
                }
            }
            if (b.cutout != boundCutout) {
                boundCutout = b.cutout;
                d->SetPixelShader(boundCutout ? batchCutoutPs : batchPs);
                d->SetRenderState(D3DRS_CULLMODE, boundCutout ? D3DCULL_NONE : D3DCULL_CCW);
            }
            float boxConsts[8] = {b.centerScale.x, b.centerScale.y, b.centerScale.z, b.centerScale.w,
                                  b.halfExt.x, b.halfExt.y, b.halfExt.z, b.halfExt.w};
            setVertexConstants(4, boxConsts, 2);
            setPixelConstants(3, &b.tint.x, 1);
            if (b.tex != boundTex) {
                d->SetTexture(0, b.tex);
                boundTex = b.tex;
            }
            d->SetStreamSource(0, b.vb, 0, sizeof(CompactVertex));
            d->SetIndices(b.ib);
            d->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, b.vertices, 0, b.triangles);
            statDraws++;
            if (b.tex != white && (b.lodMode == kBatchNearMesh || (b.lodMode == kBatchAlways && b.instances == 0)))
                statTexDraws++;
            if (b.lodMode == kBatchFarBox) statFarLod++;
            statInstances += b.instances;
            statTriangles += b.triangles;
        }
        if (blending) {
            d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
            d->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
        }
        if (boundCutout) d->SetRenderState(D3DRS_CULLMODE, D3DCULL_CCW);
        if (frameIndex() % 60 == 0 || (hasAutoWalk && frameIndex() % 30 == 0))
            log("leonida: frame %u tile %d,%d pos %.1f,%.2f,%.1f resident %u batches %u cull %u distcull %u draws %u (tex %u) "
                "instances %u tris %u farlod %u budgetskip %u geom %u KiB",
                unsigned(frameIndex()), tileX, tileZ, pos.x, pos.y, pos.z, unsigned(resident.size()), unsigned(batches.size()),
                statCandidates, statCulledDist, statDraws, statTexDraws, statInstances, statTriangles,
                statFarLod, statBudgetSkipped, unsigned(batchBytes / 1024));
    }

    void drawHud() {
        begin2D();
        if (hudMode == 0) {
            end2D();
            return;
        }
        const float w = (hudMode == 2) ? 480.0f : 445.0f;
        const float h = (hudMode == 2) ? 182.0f : 128.0f;
        drawRect(16, 16, w, h, rgba(0, 0, 0, 150));
        drawText(28, 24, "Leonida_X360", rgba(255, 200, 80), 1.5f);
        drawTextf(28, 52, White, "%s  %.0f fps  tile %d,%d", platformName(), fpsSmoothed, tileX, tileZ);
        drawTextf(28, 70, White, "pos %.0f %.0f %.0f  meshes %u  tex %u", pos.x, pos.y, pos.z,
                  meshInstances, texturesLoaded);
        drawTextf(28, 88, (statDraws >= kDrawBudget) ? rgba(255, 140, 120) : rgba(160, 255, 160),
                  "draws %u / %u (tex %u)  inst %u", statDraws, kDrawBudget, statTexDraws, statInstances);
        drawTextf(28, 106, White, "tris %u  geom %u KiB  far %u", statTriangles,
                  unsigned(batchBytes / 1024), statFarLod);
        if (hudMode == 2) {
            drawTextf(28, 124, White, "batches %u  frustum %u  dist-culled %u", unsigned(batches.size()),
                      statCandidates, statCulledDist);
            drawTextf(28, 142, White, "archetypes %u  nodes %u", unsigned(residentArchs.size()), unsigned(statNodes));
            drawTextf(28, 160, White, "tiles loaded %d  missing %d  tree %u KiB",
                      tilesLoaded, tilesMissing, unsigned(cullTree.bytes() / 1024));
        }
        end2D();
    }

    void shutdown() override {
        rumble(0, 0, 0);
        releaseBatches();
        if (proxyPalette) proxyPalette->Release(), proxyPalette = nullptr;
        if (batchDecl) batchDecl->Release(), batchDecl = nullptr;
        if (decl) decl->Release(), decl = nullptr;
        for (auto& kv : meshCache) delete kv.second;
        meshCache.clear();
        for (auto& kv : closePatchMeshCache) delete kv.second;
        closePatchMeshCache.clear();
        worldTexCache.clear();
        closeTexCache.clear();
        terrainSheetTexCache.clear();
        log("leonida: bye (tiles loaded %d, resident %u)", tilesLoaded, unsigned(resident.size()));
    }
};

E360_GAME(LeonidaGame)
