// Leonida_X360: Engine360 Xbox 360 port.
//   Streams a real Leonida district as 512 m tiles (tools/district_export.py -> data/tiles/*.e3i),
//   keeps a 3x3 tile window resident, and draws it as static world-space batches: when the
//   window changes, every instance in a 64 m cell (split by small/large draw distance) is
//   pre-transformed into one vertex buffer, so a visible cell costs one draw call instead of one
//   per instance. Batches are frustum-culled with SphereCullTree and distance-culled by the
//   largest lodDist they contain, nearest first, under a hard draw-call budget.
//
//   Left stick / WASD: drive the camera across the district      Right stick / arrows: orbit
//   A / Space: jump (sound + rumble)      X: cycle the HUD       Back / Esc: quit
#include <e360/draw.h>  // e360.h + math.h + 2D/text/model helpers
#include <e360/util/sphere_cull_tree.h>
#include <e360/util/world_lod.h>

#include <algorithm>
#include <unordered_map>
#include <unordered_set>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <vector>

using namespace e360;

namespace {

// ---- Tunables -------------------------------------------------------------
constexpr float kTileSize = 512.0f;      // <GridAtlasInfo> grid step
constexpr int kTileRadius = 1;           // 3x3 resident window
constexpr int kTileBias = 1024;          // stableWorldTile indexes from 0; the map uses negative tiles
constexpr unsigned kDrawBudget = 900;    // docs/XBOX360_OPTIMIZATION_PLAN.md: <= 950 draws/frame
constexpr unsigned kLodCount = 3;
constexpr float kFarPlane = 900.0f;
constexpr float kCellSize = 64.0f;       // static batch cell; ~576 cells per 3x3 window
constexpr float kSmallLodDist = 60.0f;   // instances at or below this lodDist batch separately
constexpr size_t kBatchMaxVerts = 65535; // 16-bit indices
constexpr float kMeshLodDist = 150.0f;    // beyond this, batches with real meshes draw as boxes
const Vec3 kDistrictCentre{-1193.0f, 0.0f, 3.0f};

struct Vertex { float px, py, pz, nx, ny, nz, u, v; };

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

// The six faces of a unit cube spanning 0..1 on every axis, so an archetype bounding
// box maps straight onto it. Centre / du / dv follow addQuad's winding exactly, so the
// welded variant below cannot disagree with the per-face one about facing.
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
    // 8 shared corners: the same 12 triangles with a third of the vertex fetch.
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

// Cheapest LOD: one upright quad through the box centre.
void buildCard(std::vector<Vertex>& v, std::vector<uint16_t>& i) {
    addQuad(v, i, {0.5f, 0.5f, 0.5f}, {0.5f, 0, 0}, {0, 0.5f, 0}, {0, 0, -1}, 1);
}

// ---- District data --------------------------------------------------------
struct ArchDef {
    float lo[3], hi[3], lodDist;
    uint32_t nameHash;
    Mat4 boxToLocal;  // scale by extent, then offset to bbMin
};

struct RawInst {
    float x, y, z, yaw, scaleXY, scaleZ;
    uint32_t arch, flags;
    bool hasRot = false;  // E3I2: full rotation, row-vector 3x3, row-major
    float rot[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
};

struct Tile {
    int tx = 0, tz = 0;
    bool loaded = false;
    std::vector<ArchDef> archs;
    std::vector<RawInst> insts;
};

// One resident instance, flattened across the whole 3x3 window.
struct Inst {
    Vec3 center;       // world bounding-sphere centre
    float radius = 0;  // world bounding-sphere radius
    float lodDist = 0;
    Mat4 world;        // box space -> world
    Mat4 meshWorld;    // archetype local -> world (for real meshes)
    float baseY = 0;   // placement height, used to estimate the ground
    uint32_t nameHash = 0;
    uint32_t arch = 0; // index into the window's archetype array
    uint8_t lod = 0xFF;
};

// A real archetype mesh from tools/mesh_export.py (.e3p: positions + normals, u16 indices),
// in archetype-local Engine360 axes, the same space as ArchDef::lo/hi.
struct ArchMesh {
    std::vector<Vertex> v;   // uv left at 0
    std::vector<uint16_t> i;
};

// Every instance of one cell and size class, pre-transformed into world space.
struct CellBatch {
    IDirect3DVertexBuffer9* vb = nullptr;
    IDirect3DIndexBuffer9* ib = nullptr;
    unsigned vertices = 0, triangles = 0, instances = 0;
    Vec3 center;          // world bounding sphere of everything in the batch
    float radius = 0;
    float reach = 0;      // draw distance: largest (lodDist * 4 + 24) in the batch
    Vec4 tint{1, 1, 1, 1};
    // Far LOD: the same instances as proxy boxes, baked only when the batch holds real meshes.
    IDirect3DVertexBuffer9* farVb = nullptr;
    IDirect3DIndexBuffer9* farIb = nullptr;
    unsigned farVertices = 0, farTriangles = 0;
};

inline Vec3 transformDir(Vec3 d, const Mat4& m) {
    return {d.x * m.m[0] + d.y * m.m[4] + d.z * m.m[8],
            d.x * m.m[1] + d.y * m.m[5] + d.z * m.m[9],
            d.x * m.m[2] + d.y * m.m[6] + d.z * m.m[10]};
}

// .e3i is written little-endian by the exporter; the Xbox 360 is big-endian PowerPC,
// so every scalar goes through these readers rather than a bulk memcpy.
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
inline int32_t rdI32(const uint8_t* p) { return int32_t(rdU32(p)); }
inline float rdF32(const uint8_t* p) {
    uint32_t v = rdU32(p);
    float f;
    memcpy(&f, &v, 4);
    return f;
}

bool loadArchMesh(const char* relative, ArchMesh& m) {
    std::vector<uint8_t> bytes;
    if (!readFile(relative, bytes) || bytes.size() < 36 || memcmp(bytes.data(), "E3P1", 4) != 0) return false;
    const uint8_t* b = bytes.data();
    const uint32_t nv = rdU32(b + 4), ni = rdU32(b + 8);
    const size_t need = 36 + size_t(nv) * 24 + size_t(ni) * 2;
    if (nv == 0 || nv > 65535 || ni % 3 || need > bytes.size()) return false;
    m.v.resize(nv);
    const uint8_t* p = b + 36;
    for (uint32_t k = 0; k < nv; k++, p += 24)
        m.v[k] = {rdF32(p), rdF32(p + 4), rdF32(p + 8), rdF32(p + 12), rdF32(p + 16), rdF32(p + 20), 0, 0};
    m.i.resize(ni);
    for (uint32_t k = 0; k < ni; k++, p += 2) {
        uint16_t s;
        memcpy(&s, p, 2);
        m.i[k] = kSwapBytes ? uint16_t((s >> 8) | (s << 8)) : s;
        if (m.i[k] >= nv) return false;
    }
    return true;
}

bool loadTile(const char* relative, Tile& t) {
    std::vector<uint8_t> bytes;
    if (!readFile(relative, bytes) || bytes.size() < 32) return false;
    // E3I1: yaw only (32 B instances); E3I2: full rotation matrix (64 B instances).
    const bool v2 = memcmp(bytes.data(), "E3I2", 4) == 0;
    if (!v2 && memcmp(bytes.data(), "E3I1", 4) != 0) {
        log("leonida: %s is not an E3I1/E3I2 tile", relative);
        return false;
    }
    const size_t instStride = v2 ? 64 : 32;
    const uint8_t* b = bytes.data();
    const uint32_t nArch = rdU32(b + 4), nInst = rdU32(b + 8);
    // b+12..b+24 hold tileOrigin[2] and tileSize; instance positions are already absolute.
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

// Six inside-positive, unit-length frustum planes from a row-vector view*proj matrix.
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
    Model* tileModel = nullptr;
    Model* detailModel = nullptr;
    IDirect3DVertexDeclaration9* decl = nullptr;
    IDirect3DVertexShader9* vs = nullptr;
    IDirect3DPixelShader9* ps = nullptr;
    IDirect3DTexture9 *terrainTex = nullptr, *white = nullptr;
    Sound* jumpSound = nullptr;

    // District streaming state.
    std::vector<Tile> tiles;             // every tile seen so far, cached by (tx, tz)
    std::vector<Inst> resident;          // flattened instances of the current 3x3 window
    std::vector<uint32_t> groupSource, groupOffsets;
    std::vector<const ArchDef*> residentArchs;
    std::vector<CellBatch> batches;      // static world-space batches of the current window
    std::unordered_map<uint32_t, ArchMesh*> meshCache;  // nameHash -> mesh (nullptr: none exported)
    std::unordered_set<uint32_t> meshManifest;          // hashes listed in meshes/meshes.txt
    bool manifestRead = false, manifestOk = false;

    // meshes/meshes.txt lists every exported mesh ("<hash>.e3p ..." per line), so archetypes
    // without one never cost a failed file open (slow on the 360 HDD/USB and in Xenia).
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
                    const char c = char(bytes[k]);
                    const int d = (c >= '0' && c <= '9') ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : -1;
                    if (d < 0) ok = false;
                    else h = (h << 4) | uint32_t(d);
                }
                if (ok) meshManifest.insert(h);
            }
            i = e + 1;
        }
    }
    unsigned meshesLoaded = 0, meshInstances = 0, boxInstances = 0;
    float groundY = 0;  // window median ground height (fallback outside the grid)
    // Ground height grid kept from buildGround() so the player follows the surface.
    std::vector<float> groundH;
    int groundM = 0;
    float groundX0 = 0, groundZ0 = 0;
    // Collision: world-space boxes of placed objects, bucketed per 16 m column.
    struct Solid { float lo[3], hi[3]; };
    std::unordered_map<uint64_t, std::vector<Solid>> solids;
    static uint64_t solidKey(int cx, int cz) { return (uint64_t(uint32_t(cx + 0x8000)) << 32) | uint32_t(cz + 0x8000); }
    static constexpr float kSolidCell = 16.0f;
    static constexpr float kPlayerRadius = 0.5f, kPlayerHalfH = 1.0f, kStepUp = 0.6f;

    // Exact height of the ground triangles under (x, z); same diagonal split as buildGround().
    float groundAt(float x, float z) const {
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
        // Skip tiny clutter and huge flat slabs (terrain-like pieces the ground already covers).
        const float w = sd.hi[0] - sd.lo[0], h = sd.hi[1] - sd.lo[1], dpt = sd.hi[2] - sd.lo[2];
        if (h < 0.4f || (w < 0.4f && dpt < 0.4f) || (w > 200.0f && dpt > 200.0f)) return;
        const int x0 = int(floorf(sd.lo[0] / kSolidCell)), x1 = int(floorf(sd.hi[0] / kSolidCell));
        const int z0 = int(floorf(sd.lo[2] / kSolidCell)), z1 = int(floorf(sd.hi[2] / kSolidCell));
        if ((x1 - x0 + 1) * (z1 - z0 + 1) > 64) return;
        for (int cz = z0; cz <= z1; cz++)
            for (int cx = x0; cx <= x1; cx++) solids[solidKey(cx, cz)].push_back(sd);
    }

    // Push the player (a vertical box, radius r) out of solids sideways, or stand on top of
    // anything whose top is within a step of the feet. Returns the floor height under the feet.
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
                    if (feet >= sd.hi[1] - kStepUp) {          // above it, or a step up onto it
                        if (p.x >= sd.lo[0] && p.x <= sd.hi[0] && p.z >= sd.lo[2] && p.z <= sd.hi[2])
                            floorY = fmaxf(floorY, sd.hi[1]);
                        continue;
                    }
                    if (p.y + kPlayerHalfH <= sd.lo[1]) continue;  // passing underneath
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
    SphereCullTree cullTree;             // over batches
    std::vector<uint32_t> visible;
    std::vector<std::pair<float, uint32_t>> drawOrder;
    int tileX = -9999, tileZ = -9999, windowX = -9999, windowZ = -9999;
    int tilesLoaded = 0, tilesMissing = 0;
    unsigned statCandidates = 0, statDraws = 0, statCulledDist = 0, statInstances = 0, statTriangles = 0;
    unsigned statBudgetSkipped = 0, statFarLod = 0;
    size_t statNodes = 0, batchBytes = 0;
    int hudMode = 1;
    float fpsSmoothed = 30.0f;

    // Centre of tile (-3,-1), the densest tile of the exported 3x3 block.
    Vec3 pos{-1280.0f, 6.0f, -256.0f}, vel{};
    float yaw = 0, camYaw = 0.6f, camPitch = 0.35f, rumbleLeft = 0;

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
            tiles.push_back(t);  // remember the miss so we do not retry every frame
            tilesMissing++;
            return nullptr;
        }
        tilesLoaded++;
        log("leonida: %s -> %u archetypes, %u instances", path, unsigned(t.archs.size()), unsigned(t.insts.size()));
        tiles.push_back(t);
        return &tiles.back();
    }

    void rebuildWindow(int cx, int cz) {
        windowX = cx, windowZ = cz;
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
        buildBatches();
        groupSource.resize(batches.size());
        for (uint32_t i = 0; i < groupSource.size(); i++) groupSource[i] = i;
        groupOffsets.assign({0u, uint32_t(batches.size())});
        const std::vector<CellBatch>& bs = batches;
        cullTree.build(groupSource, groupOffsets, [&bs](uint32_t id) {
            const CellBatch& b = bs[id];
            std::array<float, 4> s{b.center.x, b.center.y, b.center.z, b.radius};
            return s;
        });
        log("leonida: window (%d,%d) resident=%u instances (%u real meshes, %u boxes; %u meshes loaded), "
            "%u archetypes -> %u batches, %u KiB geometry, tree=%u KiB",
            cx, cz, unsigned(resident.size()), meshInstances, boxInstances, meshesLoaded,
            unsigned(residentArchs.size()), unsigned(batches.size()),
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
        for (CellBatch& b : batches) {
            if (b.vb) b.vb->Release();
            if (b.ib) b.ib->Release();
            if (b.farVb) b.farVb->Release();
            if (b.farIb) b.farIb->Release();
        }
        batches.clear();
        batchBytes = 0;
    }

    // Sort resident instances by (cell, size class) and bake each run into world-space
    // vertex buffers (welded 8-vertex boxes, split at 65,535 vertices for 16-bit indices).
    void buildBatches() {
        releaseBatches();
        meshInstances = boxInstances = 0;
        solids.clear();
        for (const Inst& n : resident) addSolid(n.world);
        std::vector<std::pair<uint64_t, uint32_t>> order;
        order.reserve(resident.size());
        for (uint32_t id = 0; id < resident.size(); id++) {
            const Inst& n = resident[id];
            const uint32_t gx = uint32_t(int(floorf(n.center.x / kCellSize)) + 0x8000);
            const uint32_t gz = uint32_t(int(floorf(n.center.z / kCellSize)) + 0x8000);
            const uint64_t cls = n.lodDist > kSmallLodDist ? 1 : 0;
            order.push_back({(uint64_t(gx) << 33) | (uint64_t(gz) << 1) | cls, id});
        }
        std::sort(order.begin(), order.end());

        std::vector<Vertex> boxV, v, fv;
        std::vector<uint16_t> boxI, idx, fi;
        buildUnitBox(boxV, boxI, false);
        size_t i = 0;
        while (i < order.size()) {
            const uint64_t key = order[i].first;
            v.clear();
            idx.clear();
            fv.clear();
            fi.clear();
            bool hasMesh = false;
            Vec3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
            float reach = 0;
            size_t j = i;
            for (; j < order.size() && order[j].first == key; j++) {
                const Inst& n = resident[order[j].second];
                // Real mesh when one was exported for this archetype, proxy box otherwise.
                const ArchMesh* am = meshFor(n.nameHash);
                const std::vector<Vertex>& srcV = am ? am->v : boxV;
                const std::vector<uint16_t>& srcI = am ? am->i : boxI;
                const Mat4& xf = am ? n.meshWorld : n.world;
                if (v.size() + srcV.size() > kBatchMaxVerts) break;
                const uint16_t base = uint16_t(v.size());
                for (const Vertex& c : srcV) {
                    Vec3 p = transformPoint({c.px, c.py, c.pz}, xf);
                    Vec3 nn = normalize(transformDir({c.nx, c.ny, c.nz}, xf));
                    v.push_back({p.x, p.y, p.z, nn.x, nn.y, nn.z, c.u, c.v});
                    lo = {fminf(lo.x, p.x), fminf(lo.y, p.y), fminf(lo.z, p.z)};
                    hi = {fmaxf(hi.x, p.x), fmaxf(hi.y, p.y), fmaxf(hi.z, p.z)};
                }
                for (uint16_t k : srcI) idx.push_back(uint16_t(base + k));
                // Far version: always the proxy box (8 vertices, 12 triangles).
                const uint16_t fbase = uint16_t(fv.size());
                for (const Vertex& c : boxV) {
                    Vec3 p = transformPoint({c.px, c.py, c.pz}, n.world);
                    Vec3 nn = normalize(transformDir({c.nx, c.ny, c.nz}, n.world));
                    fv.push_back({p.x, p.y, p.z, nn.x, nn.y, nn.z, c.u, c.v});
                }
                for (uint16_t k : boxI) fi.push_back(uint16_t(fbase + k));
                hasMesh = hasMesh || am != nullptr;
                reach = fmaxf(reach, n.lodDist * 4.0f + 24.0f);
                if (am) meshInstances++;
                else boxInstances++;
            }
            if (j == i) {  // a single mesh larger than one batch: skip it
                i++;
                continue;
            }
            CellBatch b;
            b.vb = createVertexBuffer(v.data(), unsigned(v.size() * sizeof(Vertex)));
            b.ib = createIndexBuffer(idx.data(), unsigned(idx.size()));
            b.vertices = unsigned(v.size());
            b.triangles = unsigned(idx.size() / 3);
            b.instances = unsigned(j - i);
            b.center = (lo + hi) * 0.5f;
            b.radius = length(hi - lo) * 0.5f;
            b.reach = reach;
            if (hasMesh && fv.size() < v.size()) {
                b.farVb = createVertexBuffer(fv.data(), unsigned(fv.size() * sizeof(Vertex)));
                b.farIb = createIndexBuffer(fi.data(), unsigned(fi.size()));
                b.farVertices = unsigned(fv.size());
                b.farTriangles = unsigned(fi.size() / 3);
                batchBytes += fv.size() * sizeof(Vertex) + fi.size() * sizeof(uint16_t);
            }
            float shade = 0.70f + 0.20f * float((uint32_t(key) * 2654435761u) >> 29) / 7.0f;
            b.tint = {shade, shade * 0.97f, shade * 0.92f, 1};  // neutral concrete / plaster
            batchBytes += v.size() * sizeof(Vertex) + idx.size() * sizeof(uint16_t);
            batches.push_back(b);
            i = j;
        }
        buildGround();
    }

    // Ground: one quad per 64 m cell over the 3x3 window, at a low percentile of the placement
    // heights in that cell (most props sit on the ground), or the window median where a cell
    // has too few placements. A stand-in until the terrain drawables are placed.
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
        // Cell heights: low percentile of placements; empty cells are filled from their
        // neighbours so the surface has no holes.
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
        // One continuous height grid: each corner is the mean of the cells touching it, so
        // neighbouring cells share edges and no sky shows through steps between them.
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
                v.push_back({x0 + vx * kCellSize, hy[size_t(vz) * m + vx], z0 + vz * kCellSize,
                             -ddx / len, 1 / len, -ddz / len, float(vx), float(vz)});
            }
        for (int gz = 0; gz < n; gz++)
            for (int gx = 0; gx < n; gx++) {
                uint16_t a0 = uint16_t(gz * m + gx), b0 = uint16_t((gz + 1) * m + gx);
                uint16_t c0 = uint16_t((gz + 1) * m + gx + 1), d0 = uint16_t(gz * m + gx + 1);
                uint16_t q[6] = {a0, b0, c0, a0, c0, d0};  // same winding as addQuad
                for (uint16_t i : q) idx.push_back(i);
            }
        CellBatch g;
        g.vb = createVertexBuffer(v.data(), unsigned(v.size() * sizeof(Vertex)));
        g.ib = createIndexBuffer(idx.data(), unsigned(idx.size()));
        g.vertices = unsigned(v.size());
        g.triangles = unsigned(idx.size() / 3);
        g.center = {x0 + n * kCellSize * 0.5f, median, z0 + n * kCellSize * 0.5f};
        g.radius = n * kCellSize * 0.75f;
        g.reach = 1e9f;
        g.tint = {0.42f, 0.46f, 0.36f, 1};  // dry grass / dirt
        batchBytes += v.size() * sizeof(Vertex) + idx.size() * sizeof(uint16_t);
        batches.push_back(g);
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
            // box space -> archetype local -> instance scale -> yaw -> world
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
        vs = vertexShader("lit");
        ps = pixelShader("lit");
        if (!decl || !vs || !ps) return false;

        tileModel = loadModel("models/tile_8_0.e3m");
        detailModel = loadModel("models/tile_6_0.e3m");
        terrainTex = loadTexture("textures/tc_opt.dds");
        if (!terrainTex) {
            std::vector<uint32_t> texels(64 * 64);
            for (int y = 0; y < 64; y++)
                for (int x = 0; x < 64; x++) texels[y * 64 + x] = ((x / 8 + y / 8) & 1) ? 0xFFE8E8E8u : 0xFF5A6E8Cu;
            terrainTex = createTexture(64, 64, texels.data());
        }
        uint32_t one[16];
        for (uint32_t& t : one) t = 0xFFFFFFFFu;
        white = createTexture(4, 4, one);

        std::vector<int16_t> pcm(48000 / 6);
        for (size_t n = 0; n < pcm.size(); n++) {
            float t = float(n) / 48000.0f, env = 1.0f - float(n) / float(pcm.size());
            pcm[n] = int16_t(sinf(2 * kPi * (330 + 660 * t) * t) * env * 9000);
        }
        jumpSound = makeSound(pcm.data(), pcm.size(), 1, 48000);

        tileX = int(floorf(pos.x / kTileSize));
        tileZ = int(floorf(pos.z / kTileSize));
        rebuildWindow(tileX, tileZ);
        pos.y = groundAt(pos.x, pos.z) + kPlayerHalfH;
        log("leonida ready: tiles=%d (missing %d), resident=%u, tile_8_0=%d, tile_6_0=%d, tc_opt=%d",
            tilesLoaded, tilesMissing, unsigned(resident.size()),
            tileModel ? 1 : 0, detailModel ? 1 : 0, terrainTex ? 1 : 0);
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
        pos += move * (speed * dt);
        if (length(move) > 0.1f) yaw = atan2f(move.x, move.z);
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

        // 3x3 window follows the camera with the project's tile hysteresis, so hovering
        // on a tile edge does not thrash the resident set.
        const float gridOrigin = -float(kTileBias) * kTileSize;
        tileX = stableWorldTile(pos.x, gridOrigin, kTileSize, 2 * kTileBias, tileX + kTileBias) - kTileBias;
        tileZ = stableWorldTile(pos.z, gridOrigin, kTileSize, 2 * kTileBias, tileZ + kTileBias) - kTileBias;
        if (tileX != windowX || tileZ != windowZ) rebuildWindow(tileX, tileZ);

        if (dt > 1e-5f) fpsSmoothed = lerpf(fpsSmoothed, 1.0f / dt, 0.08f);
    }

    void drawMesh(const Mesh& m, const Mat4& world, const Mat4& viewProj, IDirect3DTexture9* tex, Vec4 tint) {
        Mat4 wvp = world * viewProj;
        setVertexConstants(0, wvp.m, 4);
        setVertexConstants(4, world.m, 4);
        setPixelConstants(3, &tint.x, 1);
        IDirect3DDevice9* d = device();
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

        Vec3 eye = pos + Vec3{sinf(camYaw) * cosf(camPitch), sinf(camPitch), cosf(camYaw) * cosf(camPitch)} * 11.0f;
        Mat4 view = lookAtLH(eye, pos, {0, 1, 0});
        Mat4 proj = perspectiveLH(60 * kPi / 180, float(width()) / float(height()), 0.2f, kFarPlane);
        Mat4 viewProj = view * proj;

        // The two drawables converted so far (tools/rmc_to_e3m.py), anchored at the district centre.
        if (tileModel) drawModel(tileModel, translation(kDistrictCentre), viewProj);
        if (detailModel) drawModel(detailModel, translation(kDistrictCentre + Vec3{0, 0.25f, 0}), viewProj);

        d->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
        d->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
        d->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_WRAP);
        d->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_WRAP);
        d->SetVertexDeclaration(decl);
        d->SetVertexShader(vs);
        d->SetPixelShader(ps);
        Vec4 light{0.45f, 0.8f, 0.4f, 0}, lightCol{0.9f, 0.85f, 0.75f, 1}, ambient{0.35f, 0.4f, 0.5f, 1};
        Vec3 l = normalize({light.x, light.y, light.z});
        light = {l.x, l.y, l.z, 0};
        setPixelConstants(0, &light.x, 1);
        setPixelConstants(1, &lightCol.x, 1);
        setPixelConstants(2, &ambient.x, 1);

        drawDistrict(eye, viewProj);
        drawMesh(cube, rotationY(yaw) * translation(pos), viewProj, white, {1.0f, 0.55f, 0.15f, 1});
        drawHud();
    }

    void drawDistrict(Vec3 eye, const Mat4& viewProj) {
        statCandidates = statDraws = statCulledDist = statInstances = statTriangles = statBudgetSkipped = 0;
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
            float dist = length(b.center - eye) - b.radius;
            if (dist < 0) dist = 0;
            if (dist > b.reach) { statCulledDist++; continue; }
            drawOrder.push_back({dist, id});
        }
        std::sort(drawOrder.begin(), drawOrder.end());

        // Batches are already in world space: one constant upload of viewProj, then one draw
        // per batch, nearest first (front-to-back for early Z), under the draw budget.
        const Mat4 world = Mat4::identity();
        setVertexConstants(0, viewProj.m, 4);
        setVertexConstants(4, world.m, 4);
        IDirect3DDevice9* d = device();
        d->SetTexture(0, white);
        for (const auto& e : drawOrder) {
            if (statDraws >= kDrawBudget) { statBudgetSkipped++; continue; }
            const CellBatch& b = batches[e.second];
            setPixelConstants(3, &b.tint.x, 1);
            const bool useFar = b.farVb && e.first > kMeshLodDist;
            d->SetStreamSource(0, useFar ? b.farVb : b.vb, 0, sizeof(Vertex));
            d->SetIndices(useFar ? b.farIb : b.ib);
            const unsigned nv = useFar ? b.farVertices : b.vertices, nt = useFar ? b.farTriangles : b.triangles;
            d->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, nv, 0, nt);
            statDraws++;
            statFarLod += useFar ? 1 : 0;
            statInstances += b.instances;
            statTriangles += nt;
        }
        // Periodic telemetry so the headless smoke run records the streaming path, not just startup.
        if (frameIndex() % 60 == 0)
            log("leonida: frame %u tile %d,%d resident %u batches %u cull %u distcull %u draws %u "
                "instances %u tris %u farlod %u budgetskip %u nodes %u",
                unsigned(frameIndex()), tileX, tileZ, unsigned(resident.size()), unsigned(batches.size()),
                statCandidates, statCulledDist, statDraws, statInstances, statTriangles, statFarLod, statBudgetSkipped,
                unsigned(statNodes));
    }

    void drawHud() {
        begin2D();
        if (hudMode == 0) {
            end2D();
            return;
        }
        const float w = (hudMode == 2) ? 470.0f : 430.0f;
        const float h = (hudMode == 2) ? 182.0f : 128.0f;
        drawRect(16, 16, w, h, rgba(0, 0, 0, 150));
        drawText(28, 24, "Leonida_X360", rgba(255, 200, 80), 1.5f);
        drawTextf(28, 52, White, "%s  %.0f fps  tile %d,%d", platformName(), fpsSmoothed, tileX, tileZ);
        drawTextf(28, 70, White, "pos %.0f %.0f %.0f  resident %u  meshes %u", pos.x, pos.y, pos.z,
                  unsigned(resident.size()), meshInstances);
        drawTextf(28, 88, (statDraws >= kDrawBudget) ? rgba(255, 140, 120) : rgba(160, 255, 160),
                  "draws %u / %u   instances %u", statDraws, kDrawBudget, statInstances);
        drawTextf(28, 106, White, "batches %u  frustum %u  dist-culled %u", unsigned(batches.size()),
                  statCandidates, statCulledDist);
        if (hudMode == 2) {
            drawTextf(28, 124, White, "tris %u  far-lod %u  geometry %u KiB", statTriangles, statFarLod, unsigned(batchBytes / 1024));
            drawTextf(28, 142, White, "archetypes %u  nodes %u", unsigned(residentArchs.size()), unsigned(statNodes));
            drawTextf(28, 160, White, "tiles loaded %d  missing %d  tree %u KiB",
                      tilesLoaded, tilesMissing, unsigned(cullTree.bytes() / 1024));
        }
        end2D();
    }

    void shutdown() override {
        rumble(0, 0, 0);
        releaseBatches();
        for (auto& kv : meshCache) delete kv.second;
        meshCache.clear();
        log("leonida: bye (tiles loaded %d, resident %u)", tilesLoaded, unsigned(resident.size()));
    }
};

E360_GAME(LeonidaGame)
