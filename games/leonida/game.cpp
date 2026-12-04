// Leonida_X360: Engine360 Xbox 360 port (Milestone 36).
//   Streams a real Leonida district as 512 m tiles (data/tiles/*.e3i) with GTA V-style
//   3-tier world hierarchy (128 m merged clean HD/LOD meshes -> Rockstar SLOD skyline ->
//   per-face palette massing), 64 m close-range HD/LOD road patches over 1024-texel terrain,
//   8x anisotropic filtering with VRAM window eviction, Leonida timecycle hemisphere lighting +
//   sky gradient + coastal atmospheric haze, articulated Lucia/Jason locomotion, drivable
//   Leonida vehicles, and an authentic ttdb_ui.ttpf radar + character HUD.
//
//   Left stick / WASD: move / steer         Right stick / arrows: orbit camera
//   RT / LT (or W / S in car): gas / brake  Y / Q: enter or exit vehicle
//   LB: switch Lucia <-> Jason              A / Space: jump      RB: sprint / handbrake
//   X / E: cycle HUD mode                   Back / Esc: quit
#include <e360/draw.h>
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
constexpr float kTileSize = 512.0f;         // <GridAtlasInfo> grid step
constexpr int kTileRadius = 1;              // 3x3 resident window
constexpr int kTileBias = 1024;             // stableWorldTile indexes from 0; the map uses negative tiles
constexpr unsigned kDrawBudget = 780;       // M61: main-pass world budget; + shadow (<=96) + hud stays under the 900 hard cap
constexpr unsigned kShadowNearBudget = 64;  // tight near-cascade (+/-12.5 m, 3.6 cm/texel) shadow caster cap
constexpr unsigned kShadowFarBudget = 32;   // mid-cascade (+/-54 m) shadow caster cap
// M39/M41 near-camera HD texture tier (GTA V-style texture streaming): batches within kHdTexRange of the camera
// swap their <=256 px base texture for validated 512/1024 px textures/world_hd/<hash>.dds.
constexpr float kHdTexRange = 145.0f;
constexpr float kHdGroundTexRange = 155.0f;
constexpr size_t kHdTexBudget = size_t(12) << 20;
constexpr float kHdQuadPenalty = 4.0f;     // M42: quadrant (cellDist >= 1) batches rank behind near/ground at equal distance
constexpr unsigned kHdLoadsPerFrame = 16;
constexpr unsigned kLodCount = 3;
constexpr float kFarPlane = 900.0f;
constexpr float kCellSize = 64.0f;          // fallback ground grid step
constexpr float kBoxCellSize = 192.0f;      // coarse cell size for grounded fallback massing
constexpr float kOuterFarCellSize = 256.0f; // quadrant size for outer (!inNearWindow) far proxy boxes
constexpr float kTexCellSize = 64.0f;       // streaming step for resident near-mesh window
constexpr int kNearCellRadius = 2;          // 5x5 64 m cells (320x320 m) real 3D architectural window; SLOD skyline covers >160 m!
constexpr int kCloseTerrainRadius = 2;      // M61: 5x5 64 m HD/LOD close terrain matching 5x5 near building window (eliminates khaki ground voids!)
constexpr float kSmallLodDist = 60.0f;      // fallback boxes at or below this lodDist batch separately
constexpr size_t kBatchMaxVerts = 65535;    // 16-bit indices
constexpr float kPropMeshRange = 105.0f;
constexpr float kDecalKeepDist = 135.0f;    // M61: keep highway lane markings & road decals across interchanges (atlas-batched)
constexpr uint32_t kFarCutoutMinIdx = 90;   // M41c: cutout parts under 30 tris are dropped past 128 m (cellDist >= 2)
constexpr uint32_t kMidCutoutMinIdx = 36;   // M41c: cutout parts under 12 tris are dropped past 64 m
constexpr float kSkyAtlasMaxUv = 64.0f;
constexpr bool kVertexAo = true;
constexpr bool kFacadeTint = true;           // M42: per-building pastel tint on pale neutral wall textures (tag high nibble)
constexpr int kTintNeutralSpread = 22;       // max(r,g,b) - min(r,g,b) of the texture average for "neutral"
constexpr int kTintMinLum = 150;             // texture average luminance (0-255) for "pale"
constexpr float kTintMinRadius = 8.0f;       // building-sized instances only (no props, chairs, umbrellas)             // M42: pack baked vertex AO (byte 3 of CompactVertex.w[2]) for near/quad batches
constexpr float kShadowCasterReach = 155.0f; // M61: merged casters for expanded 118 m far shadow cascade
constexpr float kDefaultUvScale = 16.0f;

struct Vertex { float px, py, pz, nx, ny, nz, u, v; };

// 16-byte GPU vertex for all world batches (matches Xenos ENDIAN_8IN32 & D3D11):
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

inline CompactVertex packCompactVertex(const Vertex& v, Vec3 center, Vec3 invHalf, float invUvScale, uint8_t tag = 0xFF, uint8_t vaoByte = 0xFF) {
    uint16_t px = packSnorm16((v.px - center.x) * invHalf.x);
    uint16_t py = packSnorm16((v.py - center.y) * invHalf.y);
    uint16_t pz = packSnorm16((v.pz - center.z) * invHalf.z);
    uint16_t pw = packSnorm16(float(vaoByte) * (1.0f / 255.0f));
    uint8_t nx = packUnorm8(v.nx * 0.5f + 0.5f);
    uint8_t ny = packUnorm8(v.ny * 0.5f + 0.5f);
    uint8_t nz = packUnorm8(v.nz * 0.5f + 0.5f);
    uint16_t tu = packSnorm16(v.u * invUvScale);
    uint16_t tv = packSnorm16(v.v * invUvScale);
    CompactVertex out;
    out.w[0] = uint32_t(px) | (uint32_t(py) << 16);
    out.w[1] = uint32_t(pz) | (uint32_t(pw) << 16);  // M61: high 16 bits carry baked AO for atlas batches
    out.w[2] = uint32_t(nx) | (uint32_t(ny) << 8) | (uint32_t(nz) << 16) | (uint32_t(tag) << 24);  // byte 3: atlas slot / AO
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
    float drawDist = 0;  // M61: authentic draw distance (m)
};

struct MeshPart {
    uint32_t firstIdx = 0;
    uint32_t idxCount = 0;
    uint32_t vFirst = 0;
    uint32_t vCount = 0;
    uint64_t texHash = 0;
};

struct ArchMesh {
    std::vector<Vertex> v;
    std::vector<uint32_t> i;  // CPU source indices; GPU batches remain uint16_t.
    std::vector<MeshPart> parts;
};

enum BatchLodMode : uint8_t { kBatchAlways = 0, kBatchNearMesh = 1, kBatchFarBox = 2 };

struct CellBatch {
    IDirect3DVertexBuffer9* vb = nullptr;
    IDirect3DIndexBuffer9* ib = nullptr;
    IDirect3DTexture9* tex = nullptr;
    unsigned vertices = 0, triangles = 0, instances = 0;
    Vec3 center;
    float radius = 0;
    float reach = 0;
    float lodX = 0, lodZ = 0;
    float meshRange = kPropMeshRange;
    bool blended = false;
    BatchLodMode lodMode = kBatchAlways;
    bool cutout = false;
    bool isSkyline = false;
    bool isGround = false;
    Vec4 centerScale{0, 0, 0, kDefaultUvScale};
    Vec4 halfExt{1, 1, 1, 0};
    Vec4 tint{1, 1, 1, 1};
    uint64_t texHash = 0;  // real world texture (0 = palette/untextured); enables the M39/M41 HD tier
    uint8_t kind = 0;      // M41c draw-budget diagnostics: see BatchKind
    int8_t atlas = -1;     // M42: >= 0 = skyline atlas index (batch_atlas shader, slot per vertex)
    uint32_t sphFirst = 0, sphCount = 0;  // M42: per-instance bounding spheres in hdSpheres (HD priority distance)
};

// M61: GPU-instanced repeated outer-ring archetypes (1 local VB/IB per archetype part + Stream-1 3x4 transforms).
struct InstXform { float r0[4], r1[4], r2[4]; };
static_assert(sizeof(InstXform) == 48, "InstXform must be 48 bytes");
struct InstPlacement {
    InstXform xf;
    Vec3 center;
    float radius = 0;
    float reach = 0;
};
struct InstBatch {
    IDirect3DVertexBuffer9* vb = nullptr;
    IDirect3DIndexBuffer9* ib = nullptr;
    IDirect3DTexture9* tex = nullptr;
    unsigned vertices = 0, triangles = 0;
    Vec3 lo, hi;
    Vec4 centerScale{0, 0, 0, kDefaultUvScale};
    Vec4 halfExt{1, 1, 1, 0};
    Vec4 tint{1, 1, 1, 1};
    uint64_t texHash = 0;
    bool cutout = false;
    bool blended = false;
    int8_t atlas = -1;
    uint32_t instFirst = 0, instCount = 0;
};

// M41c: which builder emitted a batch (budget breakdown in the frame log).
enum BatchKind : uint8_t { kKindSheet = 0, kKindGround = 1, kKindSkyline = 2, kKindNear = 3, kKindQuad = 4, kKindProp = 5, kKindCount = 6 };

// M41 21-bone seamless skinned character rig (.e3s E3S1 format)
struct SkinnedVertSrc {
    float px, py, pz;
    float nx, ny, nz;
    float u, v;
    uint8_t bi[4];
    uint8_t bw[4];
};
struct SkinnedPart {
    uint32_t firstIdx = 0;
    uint32_t idxCount = 0;
    uint32_t matKind = 0;  // 0 = cloth/general, 1 = subsurface skin, 2 = glossy eye/hair
    IDirect3DTexture9* tex = nullptr;
};
struct SkinnedBone {
    int parent = -1;
    Vec3 bindWorld{0, 0, 0};
    Vec3 bindLocal{0, 0, 0};
};
struct SkinnedRig {
    std::vector<SkinnedBone> bones;
    std::vector<SkinnedPart> parts;
    std::vector<SkinnedVertSrc> srcVerts;
    IDirect3DVertexBuffer9* dynVb = nullptr;
    IDirect3DIndexBuffer9* ib = nullptr;
    Vec3 boundsMin{0, 0, 0}, boundsMax{0, 1.8f, 0};
    float restArmAdduct = 0.45f;
    bool isFemale = false;
    bool valid() const { return dynVb && ib && !parts.empty() && bones.size() == 21; }
    void release() {
        if (dynVb) dynVb->Release(), dynVb = nullptr;
        if (ib) ib->Release(), ib = nullptr;
    }
};

struct CharAnimState {
    float phase = 0.0f;
    float idleTime = 0.0f;
    float walkW = 0.0f, runW = 0.0f, sprintW = 0.0f, airW = 0.0f;
    float turnRate = 0.0f;
};

struct AmbientNpc {
    int rigIdx = 0;
    Vec3 startPos{0, 0, 0}, endPos{0, 0, 0};
    Vec3 pos{0, 0, 0};
    float yaw = 0.0f;
    float speed = 1.35f;
    float dirSign = 1.0f;
    CharAnimState anim;
};

inline Mat4 orthoBoxLH(float halfW, float halfH, float zNear, float zFar) {
    Mat4 r{};
    r.m[0] = 1.0f / halfW;
    r.m[5] = 1.0f / halfH;
    r.m[10] = 1.0f / (zFar - zNear);
    r.m[14] = -zNear / (zFar - zNear);
    r.m[15] = 1.0f;
    return r;
}

struct CharRig {
    Model* full = nullptr;
    Model* torso = nullptr;
    Model* larm = nullptr;
    Model* rarm = nullptr;
    Model* lleg = nullptr;
    Model* rleg = nullptr;
    float shX = 0.165f, shY = 1.40f, hipX = 0.092f, hipY = 0.91f, height = 1.78f;
    bool articulated() const { return torso && larm && rarm && lleg && rleg; }
};

struct ParkedVehicle {
    const char* label = "COMET";
    Model* model = nullptr;
    Vec3 pos{0, 0, 0};
    float yaw = 0.0f;
    float speed = 0.0f;
    float steer = 0.0f;
    uint32_t blipColor = 0xFFFF3858u;
    bool groundedOnce = false;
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
    const bool v4 = memcmp(bytes.data(), "E3P4", 4) == 0;
    const bool v3 = v4 || memcmp(bytes.data(), "E3P3", 4) == 0;
    const bool v2 = !v3 && memcmp(bytes.data(), "E3P2", 4) == 0;
    if (!v3 && !v2 && memcmp(bytes.data(), "E3P1", 4) != 0) return false;
    const uint8_t* b = bytes.data();
    const uint32_t nv = rdU32(b + 4), ni = rdU32(b + 8);
    const uint32_t np = v3 ? rdU32(b + 12) : 1u;
    const size_t hdrBytes = v3 ? (40 + size_t(np) * 16) : (v2 ? 44 : 36);
    const size_t vStride = (v3 || v2) ? 32 : 24;
    const size_t need = hdrBytes + size_t(nv) * vStride + size_t(ni) * (v4 ? 4 : 2);
    if (nv == 0 || nv > (v4 ? 2000000u : 65535u) || np == 0 || np > (v4 ? 4096u : 256u) || ni % 3 || need > bytes.size()) return false;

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
        if (!isfinite(u) || fabsf(u) > 4096.0f) u = 0.0f;
        if (!isfinite(v) || fabsf(v) > 4096.0f) v = 0.0f;
        m.v[k] = {rdF32(p), rdF32(p + 4), rdF32(p + 8), rdF32(p + 12), rdF32(p + 16), rdF32(p + 20), u, v};
    }

    m.i.resize(ni);
    for (uint32_t k = 0; k < ni; k++, p += (v4 ? 4 : 2)) {
        if (v4) m.i[k] = rdU32(p);
        else {
            uint16_t index;
            memcpy(&index, p, 2);
            m.i[k] = kSwapBytes ? uint16_t((index >> 8) | (index << 8)) : index;
        }
        if (m.i[k] >= nv) return false;
    }

    for (MeshPart& mp : m.parts) {
        uint32_t vmin = nv, vmax = 0;
        for (uint32_t k = 0; k < mp.idxCount; k++) {
            uint32_t vi = m.i[mp.firstIdx + k];
            if (vi < vmin) vmin = vi;
            if (vi > vmax) vmax = vi;
        }
        mp.vFirst = vmin;
        mp.vCount = vmax - vmin + 1u;
        if (mp.vCount > 65535u) return false; // Each source part must fit a GPU batch.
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
    Mesh cube, shadowQuad, fsQuad, oceanQuad, lodMesh[kLodCount];
    CharRig chars[2];
    SkinnedRig skinnedChars[2];
    SkinnedRig npcRigs[6];
    CharAnimState playerAnim{};
    std::vector<AmbientNpc> npcs;
    int activeChar = 0; // 0 = Lucia, 1 = Jason
    float camDistOverride = 0.0f, camTargetYOverride = 0.0f;

    std::vector<ParkedVehicle> vehicles;
    int activeVehicle = -1;

    // Original Leonida Scaleform vector fonts (from data.rpf[6][2] gfxfontlib_efigs)
    Font* fontArtDeco = nullptr;
    Font* fontRobin = nullptr;
    Font* fontPricedown = nullptr;

    // Original Leonida UI sprites extracted from ttdb_ui.ttpf + soft contact shadow
    IDirect3DTexture9* uiPortrait[2] = {nullptr, nullptr};
    IDirect3DTexture9* uiFlamingo = nullptr;
    IDirect3DTexture9* uiWeapon = nullptr;
    IDirect3DTexture9* uiDrive = nullptr;
    IDirect3DTexture9* uiPlate = nullptr;
    IDirect3DTexture9* blobShadow = nullptr;

    IDirect3DVertexDeclaration9* decl = nullptr;
    IDirect3DVertexDeclaration9* batchDecl = nullptr;
    IDirect3DVertexDeclaration9* batchInstDecl = nullptr;
    IDirect3DVertexDeclaration9* fsDecl = nullptr;
    IDirect3DVertexShader9* vs = nullptr;
    IDirect3DPixelShader9* ps = nullptr;
    IDirect3DVertexShader9* batchVs = nullptr;
    IDirect3DPixelShader9* batchPs = nullptr;
    IDirect3DPixelShader9* batchCutoutPs = nullptr;
    IDirect3DVertexShader9* batchAtlasVs = nullptr;
    IDirect3DPixelShader9* batchAtlasPs = nullptr;
    IDirect3DVertexShader9* batchInstVs = nullptr;
    IDirect3DVertexShader9* batchInstAtlasVs = nullptr;
    IDirect3DVertexBuffer9* instDynVb = nullptr;
    static constexpr unsigned kMaxVisInsts = 8192;
    std::vector<InstBatch> instBatches;
    std::vector<InstPlacement> instPlacements;
    std::vector<InstXform> visInstXforms;
    size_t instGeomBytes = 0;
    IDirect3DVertexShader9* shadowBatchVs = nullptr;
    IDirect3DVertexShader9* shadowLitVs = nullptr;
    IDirect3DPixelShader9* shadowBatchPs = nullptr;
    IDirect3DPixelShader9* shadowCutoutPs = nullptr;
    IDirect3DVertexShader9* skyVs = nullptr;
    IDirect3DPixelShader9* skyPs = nullptr;
    IDirect3DVertexShader9* fxaaVs = nullptr;
    IDirect3DPixelShader9* fxaaPs = nullptr;
    IDirect3DPixelShader9* waterPs = nullptr;
    IDirect3DTexture9* shadowRT = nullptr;
    IDirect3DSurface9* shadowSurf = nullptr;
    IDirect3DTexture9* sceneRT = nullptr;
    IDirect3DSurface9* sceneSurf = nullptr;
    IDirect3DTexture9* white = nullptr;
    // M61 normal map tier: diffuse hash -> authentic tangent-space normal map (textures/world_n/), bound at s2 for near HD batches.
    IDirect3DTexture9* flatNormal = nullptr;
    IDirect3DTexture9* groundDetail = nullptr;  // M61 authentic asphalt detail map
    IDirect3DTexture9* greyDetail = nullptr;
    std::unordered_map<uint64_t, uint64_t> normalOf;
    std::unordered_map<uint64_t, IDirect3DTexture9*> normalTexCache;
    size_t normalBytes = 0;
    std::unordered_map<uint64_t, std::pair<unsigned, size_t>> normalUse;  // m61: last frame, bytes
    unsigned statNormalEvicts = 0;
    unsigned normalLoadsThisFrame = 0, statNormalDraws = 0;
    bool normalManifestRead = false;
    IDirect3DTexture9* oceanTex = nullptr;
    Sound* jumpSound = nullptr;
    Sound* ambSound = nullptr;
    Sound* missionSound = nullptr;
    float ambTimer = 0.0f;
    struct StoryMarker { float x, y, z; uint32_t idx; };
    std::vector<StoryMarker> storyMarkers;
    size_t activeStoryIdx = 0;

    std::vector<Tile> tiles;
    std::vector<Inst> resident;
    std::vector<uint32_t> groupSource, groupOffsets;
    std::vector<const ArchDef*> residentArchs;
    std::vector<CellBatch> batches;
    std::unordered_map<uint32_t, ArchMesh*> meshCache;
    std::unordered_set<uint32_t> meshManifest;
    std::unordered_map<uint64_t, IDirect3DTexture9*> worldTexCache;
    std::unordered_set<uint64_t> activeWorldTex;
    std::unordered_set<uint64_t> texManifest;
    std::unordered_set<uint64_t> cutoutTexSet;
    std::unordered_set<uint64_t> decalTexSet;
    bool manifestRead = false, manifestOk = false;
    bool texManifestRead = false, texManifestOk = false;

    // Close-range 64 m HD / LOD fallback terrain patches & cached base sheets + 1 m exact road height grid
    std::unordered_map<uint64_t, std::vector<std::string>> closePatchFiles;
    std::unordered_map<std::string, ArchMesh*> closePatchMeshCache;
    std::unordered_map<uint64_t, std::vector<float>> closeCellHeights;
    std::unordered_map<uint64_t, IDirect3DTexture9*> closeTexCache;
    std::unordered_set<uint64_t> closeTexManifest;
    bool close61 = false;
    std::unordered_set<uint64_t> closeTex61Set;
    std::unordered_set<uint64_t> closeCutoutSet;
    std::unordered_map<uint64_t, IDirect3DTexture9*> terrainSheetTexCache;
    bool closeTerrainRead = false;

    // Rockstar SLOD city-block skyline layer (data/skyline/)
    std::unordered_map<uint64_t, std::vector<std::string>> skyPatchFiles;
    std::unordered_map<std::string, ArchMesh*> skyPatchMeshCache;
    std::unordered_map<uint64_t, IDirect3DTexture9*> skyTexCache;
    std::unordered_set<uint64_t> skyTexManifest;
    std::unordered_set<uint64_t> skyCutoutSet;
    bool skylineRead = false;

    // M42 skyline atlases (tools/build_skyline_atlas_m42.py): one draw per (quadrant, atlas) instead of per texture.
    struct SkyAtlas {
        IDirect3DTexture9* tex = nullptr;
        std::string path;  // M61: loaded on first use, released when no batch references it
        bool cutout = false;
        Vec4 grid{1, 1, 1, 0};   // x slots per row, yz slot size in atlas UV
        Vec4 inner{0, 0, 1, 1};  // xy gutter offset, zw inner size in atlas UV
    };
    std::vector<SkyAtlas> skyAtlases;
    unsigned statAtlasLoaded = 0, statAtlasReleased = 0;
    IDirect3DTexture9* atlasTex(int an) {
        SkyAtlas& at = skyAtlases[size_t(an)];
        if (!at.tex && !at.path.empty()) {
            at.tex = loadTexture(at.path.c_str());
            if (at.tex) statAtlasLoaded++;
        }
        return at.tex;
    }
    // M61 memory: release atlas sheets that no current batch draws with (they reload on demand).
    void releaseUnusedAtlases() {
        std::unordered_set<IDirect3DTexture9*> used;
        for (const CellBatch& b : batches) used.insert(b.tex);
        for (const InstBatch& b : instBatches) used.insert(b.tex);
        for (const CellBatch& b : shadowBatches) used.insert(b.tex);
        unsigned live = 0;
        for (SkyAtlas& at : skyAtlases) {
            if (!at.tex) continue;
            if (used.count(at.tex)) { live++; continue; }
            releaseTexture(at.tex);
            at.tex = nullptr;
            statAtlasReleased++;
        }
        log("leonida: m61 atlases resident %u/%u (loaded %u, released %u total)", live, unsigned(skyAtlases.size()), statAtlasLoaded, statAtlasReleased);
    }
    std::unordered_map<uint64_t, uint16_t> skyAtlasSlot;  // texHash -> (atlas << 8) | slot
    bool skyAtlasRead = false;

    void readSkyAtlases() {
        skyAtlasRead = true;
        if (getenv("E360_NO_SKY_ATLAS")) return;
        std::vector<uint8_t> bytes;
        if (!readFile("skyline/atlas/atlas.txt", bytes)) return;
        std::string text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        size_t i = 0;
        std::vector<std::pair<uint64_t, uint16_t>> slots;
        while (i < text.size()) {
            size_t e = text.find('\n', i);
            if (e == std::string::npos) e = text.size();
            std::string line = text.substr(i, e - i);
            i = e + 1;
            char fname[64] = {}, hex[20] = {};
            int n = 0, w = 0, h = 0, perRow = 0, slot = 0, inner = 0, gutter = 0, cut = 0;
            if (line.size() > 2 && line[0] == 'A' &&
                sscanf(line.c_str() + 2, "%d %63s %d %d %d %d %d %d %d", &n, fname, &w, &h, &perRow, &slot, &inner, &gutter, &cut) == 9 &&
                n == int(skyAtlases.size()) && n < 120 && w > 0 && h > 0 && perRow > 0) {
                SkyAtlas at;
                char path[96];
                snprintf(path, sizeof path, "skyline/atlas/%s", fname);
                at.path = path;
                at.cutout = cut != 0;
                at.grid = {float(perRow), float(slot) / float(w), float(slot) / float(h), 0.0f};
                at.inner = {float(gutter) / float(w), float(gutter) / float(h), float(inner) / float(w), float(inner) / float(h)};
                skyAtlases.push_back(at);
            } else if (line.size() > 2 && line[0] == 'T' && sscanf(line.c_str() + 2, "%19s %d %d", hex, &n, &slot) == 3 &&
                       n >= 0 && n < 120 && slot >= 0 && slot < 255) {
                slots.push_back({strtoull(hex, nullptr, 16), uint16_t((n << 8) | slot)});
            }
        }
        for (const auto& s : slots)
            if ((s.second >> 8) < skyAtlases.size() && !skyAtlases[s.second >> 8].path.empty()) skyAtlasSlot[s.first] = s.second;
        log("leonida: skyline atlas %u atlases, %u textures", unsigned(skyAtlases.size()), unsigned(skyAtlasSlot.size()));
    }

    // M44: map-wide blended decal atlases (append to skyAtlases so batch_atlas draw path & memory accounting are shared).
    std::unordered_map<uint64_t, uint16_t> decalAtlasSlot;
    bool decalAtlasRead = false;
    void readDecalAtlases() {
        decalAtlasRead = true;
        if (getenv("E360_NO_DECAL_ATLAS")) return;
        if (!skyAtlasRead) readSkyAtlases();
        std::vector<uint8_t> bytes;
        if (!readFile("textures/decal_atlas/atlas.txt", bytes)) return;
        const size_t baseIdx = skyAtlases.size();
        std::string text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        size_t i = 0;
        std::vector<std::pair<uint64_t, uint16_t>> slots;
        while (i < text.size()) {
            size_t e = text.find('\n', i);
            if (e == std::string::npos) e = text.size();
            std::string line = text.substr(i, e - i);
            i = e + 1;
            char fname[64] = {}, hex[20] = {};
            int n = 0, w = 0, h = 0, perRow = 0, slot = 0, inner = 0, gutter = 0, cut = 0;
            if (line.size() > 2 && line[0] == 'A' &&
                sscanf(line.c_str() + 2, "%d %63s %d %d %d %d %d %d %d", &n, fname, &w, &h, &perRow, &slot, &inner, &gutter, &cut) == 9 &&
                baseIdx + size_t(n) == skyAtlases.size() && skyAtlases.size() < 120 && w > 0 && h > 0 && perRow > 0) {
                SkyAtlas at;
                char path[96];
                snprintf(path, sizeof path, "textures/decal_atlas/%s", fname);
                at.path = path;
                at.cutout = true;
                at.grid = {float(perRow), float(slot) / float(w), float(slot) / float(h), 0.0f};
                at.inner = {float(gutter) / float(w), float(gutter) / float(h), float(inner) / float(w), float(inner) / float(h)};
                skyAtlases.push_back(at);
            } else if (line.size() > 2 && line[0] == 'T' && sscanf(line.c_str() + 2, "%19s %d %d", hex, &n, &slot) == 3 &&
                       n >= 0 && baseIdx + size_t(n) < 120 && slot >= 0 && slot < 255) {
                slots.push_back({strtoull(hex, nullptr, 16), uint16_t(((baseIdx + size_t(n)) << 8) | slot)});
            }
        }
        for (const auto& s : slots)
            if ((s.second >> 8) < skyAtlases.size() && !skyAtlases[s.second >> 8].path.empty()) decalAtlasSlot[s.first] = s.second;
        log("leonida: decal atlas %u atlases, %u textures", unsigned(skyAtlases.size() - baseIdx), unsigned(decalAtlasSlot.size()));
    }

    // M58: outer-ring (cellDist >= 1, >58m) mid-range world texture atlases (reuses skyAtlases & batch_atlas shader).
    std::unordered_map<uint64_t, uint16_t> midAtlasSlot;
    bool midAtlasRead = false;
    void readMidAtlases() {
        midAtlasRead = true;
        if (getenv("E360_NO_MID_ATLAS")) return;
        if (!decalAtlasRead) readDecalAtlases();
        std::vector<uint8_t> bytes;
        if (!readFile("textures/mid_atlas/atlas.txt", bytes)) return;
        const size_t baseIdx = skyAtlases.size();
        std::string text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        size_t i = 0;
        std::vector<std::pair<uint64_t, uint16_t>> slots;
        while (i < text.size()) {
            size_t e = text.find('\n', i);
            if (e == std::string::npos) e = text.size();
            std::string line = text.substr(i, e - i);
            i = e + 1;
            char fname[64] = {}, hex[20] = {};
            int n = 0, w = 0, h = 0, perRow = 0, slot = 0, inner = 0, gutter = 0, cut = 0;
            if (line.size() > 2 && line[0] == 'A' &&
                sscanf(line.c_str() + 2, "%d %63s %d %d %d %d %d %d %d", &n, fname, &w, &h, &perRow, &slot, &inner, &gutter, &cut) == 9 &&
                baseIdx + size_t(n) == skyAtlases.size() && skyAtlases.size() < 120 && w > 0 && h > 0 && perRow > 0) {
                SkyAtlas at;
                char path[96];
                snprintf(path, sizeof path, "textures/mid_atlas/%s", fname);
                at.path = path;
                at.cutout = cut != 0;
                at.grid = {float(perRow), float(slot) / float(w), float(slot) / float(h), 0.0f};
                at.inner = {float(gutter) / float(w), float(gutter) / float(h), float(inner) / float(w), float(inner) / float(h)};
                skyAtlases.push_back(at);
            } else if (line.size() > 2 && line[0] == 'T' && sscanf(line.c_str() + 2, "%19s %d %d", hex, &n, &slot) == 3 &&
                       n >= 0 && baseIdx + size_t(n) < 120 && slot >= 0 && slot < 255) {
                slots.push_back({strtoull(hex, nullptr, 16), uint16_t(((baseIdx + size_t(n)) << 8) | slot)});
            }
        }
        for (const auto& s : slots)
            if ((s.second >> 8) < skyAtlases.size() && !skyAtlases[s.second >> 8].path.empty()) midAtlasSlot[s.first] = s.second;
        log("leonida: mid atlas %u atlases, %u textures", unsigned(skyAtlases.size() - baseIdx), unsigned(midAtlasSlot.size()));
    }

    IDirect3DTexture9* proxyPalette = nullptr;
    std::unordered_map<uint64_t, unsigned> proxySlots;
    std::unordered_map<uint32_t, uint64_t> archMajorTex;
    unsigned paletteWidth = 1;

    std::unordered_set<uint64_t> neutralWallTex;  // M42: pale near-grey textures that take a per-building stucco tint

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
            {
                const int r = bytes[i + 8], g = bytes[i + 9], b = bytes[i + 10];
                const int mx = std::max(r, std::max(g, b)), mn = std::min(r, std::min(g, b));
                if (mx - mn <= kTintNeutralSpread && (r * 3 + g * 6 + b) / 10 >= kTintMinLum) neutralWallTex.insert(hash);
            }
            colors[slot] = 0xff000000u | (uint32_t(bytes[i+8]) << 16) |
                           (uint32_t(bytes[i+9]) << 8) | bytes[i+10];
        }
        proxyPalette = createTexture(paletteWidth, paletteWidth, colors.data());

        std::vector<uint8_t> mbytes;
        if (readFile("meshes/major_tex.bin", mbytes) && mbytes.size() >= 12) {
            archMajorTex.reserve(mbytes.size() / 12);
            for (size_t i = 0; i + 12 <= mbytes.size(); i += 12) {
                uint32_t h32 = rdU32(&mbytes[i]);
                uint64_t th = rdU64(&mbytes[i + 4]);
                archMajorTex[h32] = th;
            }
        }
    }

    static int hexDigit(char c) {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    }

    static void parseHexTexManifest(const std::vector<uint8_t>& bytes,
                                    std::unordered_set<uint64_t>& outAll,
                                    std::unordered_set<uint64_t>& outCut) {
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
                    outAll.insert(h);
                    size_t c = i + 16;
                    while (c < e && (bytes[c] == ' ' || bytes[c] == '\t')) c++;
                    if (c < e && bytes[c] == '1') outCut.insert(h);
                }
            }
            i = e + 1;
            if (i < bytes.size() && bytes[i - 1] == '\r' && bytes[i] == '\n') i++;
        }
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
        parseHexTexManifest(bytes, texManifest, cutoutTexSet);
        std::vector<uint8_t> dbytes;
        if (readFile("textures/world/decal_modes.txt", dbytes)) {
            size_t i = 0;
            while (i < dbytes.size()) {
                size_t e = i;
                while (e < dbytes.size() && dbytes[e] != '\n' && dbytes[e] != '\r') e++;
                if (e - i >= 18 && dbytes[i] != '#') {
                    char hex[20] = {};
                    int mode = 0;
                    std::string ln(reinterpret_cast<const char*>(&dbytes[i]), e - i);
                    if (sscanf(ln.c_str(), "%19s %d", hex, &mode) == 2 && mode == 2)
                        decalTexSet.insert(strtoull(hex, nullptr, 16));
                }
                i = e + 1;
            }
            log("leonida: loaded %u alpha-blended decal hashes", unsigned(decalTexSet.size()));
        }
    }

    void readCloseTerrainManifests() {
        closeTerrainRead = true;
        // M61: terrain/c61 = re-export with every authentic _hd terrain cell (full name map); E360_CLOSE61=0 uses the M35 set.
        const char* c61Env = getenv("E360_CLOSE61");
        std::string cdir = "terrain/";
        std::vector<uint8_t> tbytes, pbytes;
        if (!(c61Env && c61Env[0] == '0') && readFile("terrain/c61/close_patches.txt", pbytes) && readFile("terrain/c61/close_textures.txt", tbytes)) {
            cdir = "terrain/c61/"; close61 = true;
            std::vector<uint8_t> t61; std::unordered_set<uint64_t> dummyCut;
            if (readFile("terrain/c61/tex61.txt", t61)) parseHexTexManifest(t61, closeTex61Set, dummyCut);
        } else {
            pbytes.clear(); tbytes.clear();
            readFile("terrain/close_textures.txt", tbytes);
            readFile("terrain/close_patches.txt", pbytes);
        }
        log("leonida: close terrain set %s", cdir.c_str());
        if (!tbytes.empty())
            parseHexTexManifest(tbytes, closeTexManifest, closeCutoutSet);
        if (!pbytes.empty()) {
            size_t i = 0;
            while (i < pbytes.size()) {
                size_t e = i;
                while (e < pbytes.size() && pbytes[e] != '\n' && pbytes[e] != '\r') e++;
                if (e > i && pbytes[i] != '#') {
                    std::string line(reinterpret_cast<const char*>(&pbytes[i]), e - i);
                    int cx = 0, cz = 0, isHd = 0;
                    char fname[96] = {};
                    if (sscanf(line.c_str(), "%d %d %95s %d", &cx, &cz, fname, &isHd) >= 3)
                        closePatchFiles[solidKey(cx, cz)].push_back(cdir + fname);
                }
                i = e + 1;
                if (i < pbytes.size() && pbytes[i - 1] == '\r' && pbytes[i] == '\n') i++;
            }
        }
    }

    void readSkylineManifests() {
        skylineRead = true;
        std::vector<uint8_t> tbytes;
        if (readFile("skyline/skyline_textures.txt", tbytes))
            parseHexTexManifest(tbytes, skyTexManifest, skyCutoutSet);
        std::vector<uint8_t> sbytes;
        if (readFile("skyline/skyline.txt", sbytes)) {
            size_t i = 0;
            while (i < sbytes.size()) {
                size_t e = i;
                while (e < sbytes.size() && sbytes[e] != '\n' && sbytes[e] != '\r') e++;
                if (e > i && sbytes[i] != '#') {
                    std::string line(reinterpret_cast<const char*>(&sbytes[i]), e - i);
                    int tx = 0, tz = 0;
                    char fname[96] = {};
                    if (sscanf(line.c_str(), "%d %d %95s", &tx, &tz, fname) == 3)
                        skyPatchFiles[solidKey(tx, tz)].push_back(std::string("skyline/") + fname);
                }
                i = e + 1;
                if (i < sbytes.size() && sbytes[i - 1] == '\r' && sbytes[i] == '\n') i++;
            }
        }
    }

    // These repaired diffuse maps are the base terrain material at every distance.
    static bool repairedGroundDiffuse(uint64_t hash) {
        switch (hash) {
        case 0x267e941ec6ff3961ULL: case 0x3cb1a50924a76660ULL:
        case 0xb73cd17279b941a7ULL: case 0xef54ed276343dd7eULL:
        case 0x6fbd9c7d41c5c12fULL: case 0xb2c6e27b8ec479d5ULL:
            return true;
        default:
            return false;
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
        IDirect3DTexture9* t = nullptr;
        if (close61 && closeTex61Set.count(texHash) && !repairedGroundDiffuse(texHash)) {  // M61: new textures live in close_tex61, protected M35 ones stay in close_tex
            snprintf(path, sizeof path, "terrain/close_tex61/%08x%08x.dds", unsigned(texHash >> 32), unsigned(texHash & 0xFFFFFFFFu));
            t = loadTexture(path);
        }
        snprintf(path, sizeof path, "%s/%08x%08x.dds",
                 repairedGroundDiffuse(texHash) ? "textures/world_hd" : "terrain/close_tex",
                 unsigned(texHash >> 32), unsigned(texHash & 0xFFFFFFFFu));
        if (!t) t = loadTexture(path);
        if (t) texturesLoaded++;
        closeTexCache[texHash] = t;
        return t;
    }

    const ArchMesh* closePatchMeshFor(const std::string& relPath) {
        closePatchUsed.insert(relPath);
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

    IDirect3DTexture9* skyTexFor(uint64_t texHash) {
        if (!texHash) return nullptr;
        auto it = skyTexCache.find(texHash);
        if (it != skyTexCache.end()) return it->second;
        if (!skylineRead) readSkylineManifests();
        if (!skyTexManifest.count(texHash)) {
            skyTexCache[texHash] = nullptr;
            return nullptr;
        }
        char path[80];
        snprintf(path, sizeof path, "skyline/tex/%08x%08x.dds",
                 unsigned(texHash >> 32), unsigned(texHash & 0xFFFFFFFFu));
        IDirect3DTexture9* t = loadTexture(path);
        if (t) texturesLoaded++;
        skyTexCache[texHash] = t;
        return t;
    }

    const ArchMesh* skyPatchMeshFor(const std::string& relPath) {
        auto it = skyPatchMeshCache.find(relPath);
        if (it != skyPatchMeshCache.end()) return it->second;
        ArchMesh* m = new ArchMesh;
        if (!loadArchMesh(relPath.c_str(), *m)) {
            delete m;
            m = nullptr;
        }
        skyPatchMeshCache[relPath] = m;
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
        cancelPendingRelease(t);
        worldTexCache[texHash] = t;
        return t;
    }

    // ---- M39 HD texture tier -------------------------------------------------------------------
    struct HdTex { IDirect3DTexture9* tex = nullptr; size_t bytes = 0; unsigned lastFrame = 0; };
    std::unordered_map<uint64_t, HdTex> hdTexCache;
    std::unordered_map<uint64_t, uint32_t> hdManifest;  // hash -> (cutout << 31) | (w << 16) | h
    std::vector<std::pair<unsigned, IDirect3DTexture9*>> hdPendingRelease;
    bool hdManifestRead = false;
    size_t hdBytes = 0;
    unsigned hdFrame = 0, hdLoadsThisFrame = 0, statHdDraws = 0, statHdLoads = 0, statHdEvicts = 0;

    void readHdManifest() {
        hdManifestRead = true;
        std::vector<uint8_t> bytes;
        if (!readFile("textures/world_hd/textures_hd.txt", bytes)) return;
        size_t i = 0;
        while (i < bytes.size()) {
            size_t e = i;
            while (e < bytes.size() && bytes[e] != '\n' && bytes[e] != '\r') e++;
            if (e > i && bytes[i] != '#') {
                std::string line(reinterpret_cast<const char*>(&bytes[i]), e - i);
                char hex[20] = {};
                int cut = 0, w = 0, h = 0;
                if (sscanf(line.c_str(), "%19s %d %d %d", hex, &cut, &w, &h) == 4 && w > 0 && h > 0)
                    hdManifest[strtoull(hex, nullptr, 16)] =
                        (uint32_t(cut ? 1 : 0) << 31) | (uint32_t(w & 0x7FFF) << 16) | uint32_t(h & 0xFFFF);
            }
            i = e + 1;
        }
        log("leonida: HD texture tier manifest %u textures", unsigned(hdManifest.size()));
    }

    // Returns the 512 px texture for a near batch, or nullptr (caller keeps the base texture).
    IDirect3DTexture9* hdTexFor(uint64_t texHash) {
        if (repairedGroundDiffuse(texHash)) return closeTexFor(texHash);
        auto it = hdTexCache.find(texHash);
        if (it != hdTexCache.end()) {
            it->second.lastFrame = hdFrame;
            return it->second.tex;
        }
        if (!hdManifestRead) readHdManifest();
        auto mit = hdManifest.find(texHash);
        if (mit == hdManifest.end()) {
            hdTexCache[texHash] = HdTex{nullptr, 0, hdFrame};
            return nullptr;
        }
        const unsigned loadCap = (hdFrame < 16) ? 64u : kHdLoadsPerFrame;
        if (hdLoadsThisFrame >= loadCap) return nullptr;  // stream in over the next frames
        hdLoadsThisFrame++;
        char path[72];
        snprintf(path, sizeof path, "textures/world_hd/%08x%08x.dds", unsigned(texHash >> 32), unsigned(texHash & 0xFFFFFFFFu));
        IDirect3DTexture9* t = loadTexture(path);
        // Re-requested inside the release grace period: the engine cache hands back the same object, so cancel
        // its pending release (otherwise it would be freed while live).
        for (size_t i = 0; i < hdPendingRelease.size(); i++)
            if (hdPendingRelease[i].second == t) { hdPendingRelease.erase(hdPendingRelease.begin() + i); break; }
        const uint32_t m = mit->second;
        const size_t w = (m >> 16) & 0x7FFF, h = m & 0xFFFF;
        const size_t bytes = t ? ((w * h * ((m >> 31) ? 8 : 4)) / 6) : 0;  // DXT5 1 B/px, DXT1 0.5 B/px, + 1/3 mips
        hdTexCache[texHash] = HdTex{t, bytes, hdFrame};
        hdBytes += bytes;
        statHdLoads++;
        return t;
    }

    void cancelPendingRelease(IDirect3DTexture9* t) {
        if (!t) return;
        for (size_t i = 0; i < hdPendingRelease.size(); i++)
            if (hdPendingRelease[i].second == t) { hdPendingRelease.erase(hdPendingRelease.begin() + i); break; }
    }

    // M61 normal map tier (24 MiB cap, no eviction yet; streams 8 per frame).
    static constexpr size_t kNormalTexBudget = size_t(24) << 20;
    void readNormalManifest() {
        normalManifestRead = true;
        std::vector<uint8_t> bytes;
        if (!readFile("textures/world_n/normals.txt", bytes)) return;
        size_t i = 0;
        while (i < bytes.size()) {
            size_t e = i;
            while (e < bytes.size() && bytes[e] != '\n' && bytes[e] != '\r') e++;
            if (e > i && bytes[i] != '#') {
                std::string line(reinterpret_cast<const char*>(&bytes[i]), e - i);
                char a[20] = {}, b[20] = {};
                if (sscanf(line.c_str(), "%19s %19s", a, b) == 2) normalOf[strtoull(a, nullptr, 16)] = strtoull(b, nullptr, 16);
            }
            i = e + 1;
        }
        log("leonida: normal-map manifest %u pairs", unsigned(normalOf.size()));
    }

    IDirect3DTexture9* normalTexFor(uint64_t diffuse) {
        if (!normalManifestRead) readNormalManifest();
        auto it = normalOf.find(diffuse);
        if (it == normalOf.end()) return nullptr;
        auto c = normalTexCache.find(it->second);
        if (c != normalTexCache.end()) { normalUse[it->second].first = hdFrame; return c->second; }
        if (normalLoadsThisFrame >= 8 || normalBytes >= kNormalTexBudget) return nullptr;
        normalLoadsThisFrame++;
        char path[80];
        snprintf(path, sizeof path, "textures/world_n/%08x%08x.dds", unsigned(it->second >> 32), unsigned(it->second & 0xFFFFFFFFu));
        IDirect3DTexture9* t = loadTexture(path);
        normalTexCache[it->second] = t;
        D3DSURFACE_DESC dsc;
        size_t nb = 0;
        if (t && t->GetLevelDesc(0, &dsc) == S_OK) nb = size_t(dsc.Width) * dsc.Height * 2 / 3;  // DXT1 + mips
        normalBytes += nb;
        normalUse[it->second] = std::make_pair(hdFrame, nb);
        return t;
    }

    // Estimated bytes of an HD texture from the manifest (0 = not in the HD tier).
    size_t hdBytesFor(uint64_t texHash) {
        if (!hdManifestRead) readHdManifest();
        auto mit = hdManifest.find(texHash);
        if (mit == hdManifest.end()) return 0;
        const uint32_t m = mit->second;
        const size_t w = (m >> 16) & 0x7FFF, h = m & 0xFFFF;
        return (w * h * ((m >> 31) ? 8 : 4)) / 6;
    }

    // M42: release base world textures no batch references any more (the cache only grew before), with the same
    // 3-frame grace period as HD evictions.
    unsigned statWorldTexPurged = 0;
    void purgeUnusedWorldTextures() {
        std::unordered_set<IDirect3DTexture9*> used;
        used.reserve(batches.size() + instBatches.size());
        for (const CellBatch& b : batches) used.insert(b.tex);
        for (const InstBatch& b : instBatches) used.insert(b.tex);
        for (auto it = worldTexCache.begin(); it != worldTexCache.end();) {
            if (it->second && !used.count(it->second)) {
                hdPendingRelease.push_back({hdFrame, it->second});
                statWorldTexPurged++;
                it = worldTexCache.erase(it);
            } else {
                ++it;
            }
        }
    }

    // M42 HD tier priority: nearest batches (AABB distance; quadrant batches after near/ground ones) get their HD
    // texture until kHdTexBudget is reached, so the resident HD set can no longer exceed the budget.
    std::unordered_set<uint64_t> hdAllowed;
    std::vector<std::pair<float, uint64_t>> hdCandidates;
    unsigned statHdDenied = 0;
    std::unordered_map<uint64_t, bool> hdUsefulCache;
    bool hdLargerThanBase(uint64_t texHash, IDirect3DTexture9* base) {
        auto it = hdUsefulCache.find(texHash);
        if (it != hdUsefulCache.end()) return it->second;
        if (!hdManifestRead) readHdManifest();
        auto mit = hdManifest.find(texHash);
        bool useful = false;
        if (mit != hdManifest.end()) {
            const uint32_t w = (mit->second >> 16) & 0x7FFF, h = mit->second & 0xFFFF;
            D3DSURFACE_DESC desc;
            useful = !base || base->GetLevelDesc(0, &desc) != S_OK || uint64_t(w) * h >= uint64_t(desc.Width) * desc.Height;  // equal size: HD copies are the validated ones
        }
        hdUsefulCache[texHash] = useful;
        return useful;
    }

    void selectHdTextures(Vec3 eye) {
        hdAllowed.clear();
        hdCandidates.clear();
        statHdDenied = 0;
        for (const auto& e : drawOrder) {
            const CellBatch& b = batches[e.second];
            if (!b.texHash) continue;
            float dd;
            if (b.sphCount) {
                dd = 1e30f;
                for (uint32_t k = 0; k < b.sphCount; k++) {
                    const Vec4& sp = hdSpheres[b.sphFirst + k];
                    const float ex = eye.x - sp.x, ey = eye.y - sp.y, ez = eye.z - sp.z;
                    dd = fminf(dd, fmaxf(sqrtf(ex * ex + ey * ey + ez * ez) - sp.w, 0.0f));
                }
            } else {
                const float dx = fmaxf(fabsf(eye.x - b.center.x) - b.halfExt.x, 0.0f);
                const float dy = fmaxf(fabsf(eye.y - b.center.y) - b.halfExt.y, 0.0f);
                const float dz = fmaxf(fabsf(eye.z - b.center.z) - b.halfExt.z, 0.0f);
                dd = sqrtf(dx * dx + dy * dy + dz * dz);
            }
            const float maxRange = b.isGround ? kHdGroundTexRange : kHdTexRange;
            if (dd >= maxRange) continue;
            // M43: protected M35 terrain/close_tex/ keeps its clean repairs in world_hd/ even when the clean mip is
            // smaller than a scrambled 256x256 base; only skip smaller HD copies for regular world/ textures.
            if (!b.isGround && !hdLargerThanBase(b.texHash, b.tex)) continue;
            hdCandidates.push_back({dd + (b.kind == kKindQuad ? kHdQuadPenalty : 0.0f), b.texHash});
        }
        std::sort(hdCandidates.begin(), hdCandidates.end());
        size_t acc = 0;
        for (const auto& c : hdCandidates) {
            if (hdAllowed.count(c.second)) continue;
            const size_t est = hdBytesFor(c.second);
            if (!est) continue;
            if (acc + est > kHdTexBudget) { statHdDenied++; continue; }
            acc += est;
            hdAllowed.insert(c.second);
        }
    }

    void hdTexEndFrame() {
        // Release textures evicted >= 3 frames ago (the GPU may still read last frames' bindings).
        size_t k = 0;
        for (size_t i = 0; i < hdPendingRelease.size(); i++) {
            if (hdFrame - hdPendingRelease[i].first >= 3) releaseTexture(hdPendingRelease[i].second);
            else hdPendingRelease[k++] = hdPendingRelease[i];
        }
        hdPendingRelease.resize(k);
        while (hdBytes > kHdTexBudget) {
            auto victim = hdTexCache.end();
            for (auto it = hdTexCache.begin(); it != hdTexCache.end(); ++it)
                if (it->second.tex && hdFrame - it->second.lastFrame >= 2 &&
                    (victim == hdTexCache.end() || it->second.lastFrame < victim->second.lastFrame))
                    victim = it;
            if (victim == hdTexCache.end()) break;  // everything resident is in view: allow a temporary overshoot
            hdPendingRelease.push_back({hdFrame, victim->second.tex});
            hdBytes -= victim->second.bytes;
            hdTexCache.erase(victim);
            statHdEvicts++;
        }
        hdFrame++;
        hdLoadsThisFrame = 0;
        normalLoadsThisFrame = 0;
        // m61: LRU-evict normal maps unused for 30+ frames while above 85% of the budget (safe: not bound this frame).
        for (int ev = 0; ev < 8 && normalBytes > kNormalTexBudget * 85 / 100; ev++) {
            uint64_t victim = 0; unsigned oldest = 0xFFFFFFFFu;
            for (auto& u : normalUse) if (u.second.first < oldest) { oldest = u.second.first; victim = u.first; }
            if (oldest == 0xFFFFFFFFu || hdFrame - oldest < 30) break;
            auto c = normalTexCache.find(victim);
            if (c != normalTexCache.end()) { if (c->second) c->second->Release(); normalTexCache.erase(c); }
            normalBytes -= normalUse[victim].second; normalUse.erase(victim); statNormalEvicts++;
        }
        if (hdFrame == 20) log("leonida: m61 normal maps resident %u (%u KiB), normal-mapped draws so far %u", unsigned(normalTexCache.size()), unsigned(normalBytes >> 10), statNormalDraws);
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
        // M41 (D11): sample exact 1 m rasterized height of active 64 m close_*.e3p road/sidewalk geometry first
        // so vehicle tyres, protagonists, and NPCs sit flush on actual asphalt/curbs instead of floating on 4 m coarse terrain!
        const int ccx = int(floorf(x / kTexCellSize)), ccz = int(floorf(z / kTexCellSize));
        auto cit = closeCellHeights.find(solidKey(ccx, ccz));
        if (cit != closeCellHeights.end() && cit->second.size() == 64 * 64) {
            int lx = int(floorf(x - float(ccx) * kTexCellSize));
            int lz = int(floorf(z - float(ccz) * kTexCellSize));
            lx = lx < 0 ? 0 : (lx > 63 ? 63 : lx);
            lz = lz < 0 ? 0 : (lz > 63 ? 63 : lz);
            float ch = cit->second[size_t(lz) * 64 + size_t(lx)];
            if (ch > -9000.0f) return ch;
        }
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
        if (h < 0.5f || (w < 0.45f && dpt < 0.45f) || w > 42.0f || dpt > 42.0f || (w * dpt) > 900.0f) return;
        if (fmaxf(w, dpt) > 26.0f && h < 6.0f) return;
        const float gMid = groundAt((sd.lo[0] + sd.hi[0]) * 0.5f, (sd.lo[2] + sd.hi[2]) * 0.5f);
        if (sd.lo[1] > gMid + 2.2f) return;
        const int x0 = int(floorf(sd.lo[0] / kSolidCell)), x1 = int(floorf(sd.hi[0] / kSolidCell));
        const int z0 = int(floorf(sd.lo[2] / kSolidCell)), z1 = int(floorf(sd.hi[2] / kSolidCell));
        if ((x1 - x0 + 1) * (z1 - z0 + 1) > 25) return;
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

    float collideRadius(Vec3& p, float rad, float halfH) {
        float floorY = groundAt(p.x, p.z);
        const float feet = p.y - halfH;
        const int cx = int(floorf(p.x / kSolidCell)), cz = int(floorf(p.z / kSolidCell));
        for (int dz = -1; dz <= 1; dz++)
            for (int dx = -1; dx <= 1; dx++) {
                auto it = solids.find(solidKey(cx + dx, cz + dz));
                if (it == solids.end()) continue;
                for (const Solid& sd : it->second) {
                    if (p.x + rad <= sd.lo[0] || p.x - rad >= sd.hi[0] ||
                        p.z + rad <= sd.lo[2] || p.z - rad >= sd.hi[2])
                        continue;
                    if (feet >= sd.hi[1] - kStepUp) {
                        if (p.x >= sd.lo[0] && p.x <= sd.hi[0] && p.z >= sd.lo[2] && p.z <= sd.hi[2])
                            floorY = fmaxf(floorY, sd.hi[1]);
                        continue;
                    }
                    if (p.y + halfH <= sd.lo[1]) continue;
                    const float pushL = (p.x + rad) - sd.lo[0], pushR = sd.hi[0] - (p.x - rad);
                    const float pushB = (p.z + rad) - sd.lo[2], pushF = sd.hi[2] - (p.z - rad);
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
    unsigned statBudgetSkipped = 0, statFarLod = 0, statSkyDraws = 0;
    size_t statNodes = 0, batchBytes = 0;
    int hudMode = 1;
    bool logDrawBudget = false;
    float fpsSmoothed = 30.0f;

    Vec3 pos{-1118.0f, 6.0f, -86.0f}, vel{};
    float yaw = 0, camYaw = 0.0f, camPitch = 0.18f, rumbleLeft = 0;
    float moveSpeed = 0.0f, animPhase = 0.0f, idleTime = 0.0f;
    bool isGrounded = true;
    Vec3 autoWalkVel{0, 0, 0};
    bool hasAutoWalk = false;
    bool autoDriveReq = false;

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

    void groundParkedVehicles() {
        for (size_t vi = 0; vi < vehicles.size(); ++vi) {
            if (int(vi) == activeVehicle) continue;
            ParkedVehicle& v = vehicles[vi];
            const int vtx = int(floorf(v.pos.x / kTileSize)), vtz = int(floorf(v.pos.z / kTileSize));
            if (terrainHeights.count(solidKey(vtx, vtz))) {
                v.pos.y = groundAt(v.pos.x, v.pos.z);
                v.groundedOnce = true;
            }
        }
    }

    void rebuildNearCells(int ncx, int ncz) {
        nearCellX = ncx, nearCellZ = ncz;
        buildBatches(false);
        purgeUnusedWorldTextures();
        releaseUnusedAtlases();
        rebuildCullTree();
        log("leonida: nearCell (%d,%d) pos=(%.1f,%.2f,%.1f) -> %u batches, %u KiB geom, %u KiB shadow geom, hd meshes %u (%u tris), "
            "frame %u",
            ncx, ncz, pos.x, pos.y, pos.z, unsigned(batches.size()), unsigned(batchBytes / 1024), unsigned(shadowBytes / 1024),
            statHdMeshes, statHdMeshTris, unsigned(frameIndex()));
    }

    std::unordered_set<uint32_t> lodCovered;
    bool lodCoveredRead = false, lodCoverOn = true;
    unsigned statLodCovered = 0;
    unsigned statTreeTrim = 0;
    int treeTrimMode = -1;
    bool treeTrimOn() {
        if (treeTrimMode < 0) { const char* e = getenv("E360_TREETRIM"); treeTrimMode = (e && e[0] == '0') ? 0 : 1;
            log("leonida: m61 treetrim %s", treeTrimMode ? "on" : "off"); }
        return treeTrimMode == 1;
    }
    bool lodCoveredFor(uint32_t h) {
        if (!lodCoveredRead) {
            lodCoveredRead = true;
            const char* e = getenv("E360_LODCOVER");
            lodCoverOn = e && e[0] == '1';  // M61: opt-in (saves 1-12 MB, thins mid-range detail)
            std::vector<uint8_t> bytes;
            if (lodCoverOn && readFile("lod_covered61.txt", bytes)) {
                std::string text(bytes.begin(), bytes.end());
                size_t off = 0;
                while (off < text.size()) {
                    size_t end = text.find('\n', off);
                    if (end == std::string::npos) end = text.size();
                    unsigned v = 0;
                    if (text[off] != '#' && sscanf(text.c_str() + off, "%x", &v) == 1) lodCovered.insert(uint32_t(v));
                    off = end + 1;
                }
            }
            log("leonida: m61 lodcover %s, %u covered archetypes", lodCoverOn ? "on" : "off", unsigned(lodCovered.size()));
        }
        return lodCoverOn && lodCovered.count(h) > 0;
    }

    // M61 memory: big buildings use HD meshes out to this cell ring (2 = M45 default; E360_RINGHD=1 -> base mesh at 128-190 m).
    int ringHdCells() {
        static int v = -1;
        if (v < 0) { const char* e = getenv("E360_RINGHD"); v = (e && e[0] == '1') ? 1 : kNearCellRadius; }
        return v;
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
        purgeUnusedWorldTextures();
        releaseUnusedAtlases();
        rebuildCullTree();
        {   // M61: per-kind resident geometry breakdown (memory budget work)
            size_t kb[kKindCount] = {}, kn[kKindCount] = {}, kc[2] = {};
            for (const CellBatch& cb : batches) {
                const size_t by = size_t(cb.vertices) * sizeof(CompactVertex) + size_t(cb.triangles) * 3 * sizeof(uint16_t);
                if (cb.kind < kKindCount) kb[cb.kind] += by, kn[cb.kind]++;
                kc[cb.cutout ? 1 : 0] += by;
            }
            log("leonida: m61 lodcover dropped %u instances", statLodCovered);
            log("leonida: m61 treetrim dropped %u instances", statTreeTrim);
            log("leonida: m61 geom KiB sheet %u/%u ground %u/%u sky %u/%u near %u/%u quad %u/%u prop %u/%u | opaque %u cutout %u",
                unsigned(kb[0] >> 10), unsigned(kn[0]), unsigned(kb[1] >> 10), unsigned(kn[1]), unsigned(kb[2] >> 10), unsigned(kn[2]),
                unsigned(kb[3] >> 10), unsigned(kn[3]), unsigned(kb[4] >> 10), unsigned(kn[4]), unsigned(kb[5] >> 10), unsigned(kn[5]),
                unsigned(kc[0] >> 10), unsigned(kc[1] >> 10));
        }
        groundParkedVehicles();
        log("leonida: window (%d,%d) resident=%u instances (%u real meshes [%u textured], %u boxes; %u meshes, %u textures loaded), "
            "%u archetypes -> %u batches, %u KiB geometry (16 B/v), tree=%u KiB, hd meshes %u (%u tris)",
            cx, cz, unsigned(resident.size()), meshInstances, texturedInstances, boxInstances,
            meshesLoaded, texturesLoaded, unsigned(residentArchs.size()), unsigned(batches.size()),
            unsigned(batchBytes / 1024), unsigned(cullTree.bytes() / 1024), statHdMeshes, statHdMeshTris);
    }

    bool hasMesh(uint32_t nameHash) {
        if (!manifestRead) readMeshManifest();
        return manifestOk ? (meshManifest.count(nameHash) > 0) : (meshFor(nameHash) != nullptr);
    }

    // ---- M40 whole near-camera HD meshes (tools/mesh_export_hd.py): Rockstar LOD0/1 within a far larger budget,
    // no dropped material parts, crease normals. Used for archetypes within one 64 m cell of the player; CPU copies
    // not used by the current window are freed after each batch rebuild.
    std::unordered_set<uint32_t> hdMeshManifest;
    std::unordered_map<uint32_t, ArchMesh*> hdMeshCache;
    std::unordered_set<uint32_t> hdMeshUsed;
    std::unordered_set<uint32_t> meshUsed;
    std::unordered_set<uint32_t> shadowMeshUsed;
    std::unordered_set<std::string> closePatchUsed;
    bool hdMeshManifestRead = false;
    unsigned statHdMeshes = 0, statHdMeshTris = 0;

    void readHdMeshManifest() {
        hdMeshManifestRead = true;
        std::vector<uint8_t> bytes;
        if (!readFile("meshes_hd/meshes_hd.txt", bytes)) return;
        size_t i = 0;
        while (i < bytes.size()) {
            size_t e = i;
            while (e < bytes.size() && bytes[e] != '\n' && bytes[e] != '\r') e++;
            if (e - i >= 8 && bytes[i] != '#') {
                char hex[9] = {};
                memcpy(hex, &bytes[i], 8);
                hdMeshManifest.insert(uint32_t(strtoul(hex, nullptr, 16)));
            }
            i = e + 1;
        }
        log("leonida: HD mesh manifest %u archetypes", unsigned(hdMeshManifest.size()));
    }

    const ArchMesh* hdMeshFor(uint32_t nameHash) {
        if (!hdMeshManifestRead) readHdMeshManifest();
        if (!hdMeshManifest.count(nameHash)) return nullptr;
        hdMeshUsed.insert(nameHash);
        auto it = hdMeshCache.find(nameHash);
        if (it != hdMeshCache.end()) return it->second;
        char path[48];
        snprintf(path, sizeof path, "meshes_hd/%08x.e3p", unsigned(nameHash));
        ArchMesh* m = new ArchMesh;
        if (!loadArchMesh(path, *m)) { delete m; m = nullptr; }
        hdMeshCache[nameHash] = m;
        return m;
    }

    void purgeUnusedHdMeshes() {
        for (auto it = hdMeshCache.begin(); it != hdMeshCache.end();) {
            if (!hdMeshUsed.count(it->first)) { delete it->second; it = hdMeshCache.erase(it); }
            else ++it;
        }
    }

    // M43: free all CPU-side ArchMesh caches once buildBatches() has uploaded them to GPU CellBatch VBs/IBs.
    // Nothing outside buildBatches() reads ArchMesh*, and freeing them saves ~156 MiB of Xbox 360 unified RAM!
    // M61: clean outer-ring LOD1 meshes (data/meshes_mid/) built directly from meshes_hd/ with identical textures & AO.
    std::unordered_set<uint32_t> midMeshManifest;
    std::unordered_map<uint32_t, ArchMesh*> midMeshCache;
    bool midMeshManifestRead = false;
    void readMidMeshManifest() {
        midMeshManifestRead = true;
        if (getenv("E360_NO_MIDMESH")) return;
        std::vector<uint8_t> bytes;
        if (!readFile("meshes_mid/meshes_mid.txt", bytes)) return;
        size_t i = 0;
        while (i < bytes.size()) {
            size_t e = i;
            while (e < bytes.size() && bytes[e] != '\n' && bytes[e] != '\r') e++;
            if (e - i >= 8 && bytes[i] != '#') {
                char hex[9] = {};
                memcpy(hex, &bytes[i], 8);
                midMeshManifest.insert(uint32_t(strtoul(hex, nullptr, 16)));
            }
            i = e + 1;
        }
        log("leonida: m61 mid-LOD mesh manifest %u archetypes", unsigned(midMeshManifest.size()));
    }
    const ArchMesh* midMeshFor(uint32_t nameHash) {
        if (!midMeshManifestRead) readMidMeshManifest();
        if (!midMeshManifest.count(nameHash)) return nullptr;
        auto it = midMeshCache.find(nameHash);
        if (it != midMeshCache.end()) return it->second;
        char path[48];
        snprintf(path, sizeof path, "meshes_mid/%08x.e3p", unsigned(nameHash));
        ArchMesh* m = new ArchMesh;
        if (!loadArchMesh(path, *m)) { delete m; m = nullptr; }
        midMeshCache[nameHash] = m;
        return m;
    }

    void purgeUnusedCpuMeshes() {
        for (auto& kv : meshCache) delete kv.second;
        meshCache.clear();
        for (auto& kv : hdMeshCache) delete kv.second;
        hdMeshCache.clear();
        for (auto& kv : midMeshCache) delete kv.second;
        midMeshCache.clear();
        for (auto& kv : shadowMeshCache) delete kv.second;
        shadowMeshCache.clear();
        for (auto& kv : closePatchMeshCache) delete kv.second;
        closePatchMeshCache.clear();
        for (auto& kv : skyPatchMeshCache) delete kv.second;
        skyPatchMeshCache.clear();
    }

    const ArchMesh* meshFor(uint32_t nameHash) {
        meshUsed.insert(nameHash);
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

    // M42: decimated opaque-only shadow meshes (tools/export_shadow_meshes_m42.py), one part, texHash 0.
    std::unordered_map<uint32_t, const ArchMesh*> shadowMeshCache;
    std::unordered_set<uint32_t> shadowMeshManifest;
    bool shadowMeshManifestRead = false;
    const ArchMesh* shadowMeshFor(uint32_t nameHash) {
        shadowMeshUsed.insert(nameHash);
        auto it = shadowMeshCache.find(nameHash);
        if (it != shadowMeshCache.end()) return it->second;
        if (!shadowMeshManifestRead) {
            shadowMeshManifestRead = true;
            std::vector<uint8_t> bytes;
            if (!getenv("E360_NO_SHADOW_MESHES") && readFile("meshes_shadow/shadow_meshes.txt", bytes)) {
                size_t i = 0;
                while (i < bytes.size()) {
                    size_t e = i;
                    while (e < bytes.size() && bytes[e] != '\n' && bytes[e] != '\r') e++;
                    if (e - i == 8) {
                        std::string h(reinterpret_cast<const char*>(&bytes[i]), 8);
                        shadowMeshManifest.insert(uint32_t(strtoul(h.c_str(), nullptr, 16)));
                    }
                    i = e + 1;
                }
                log("leonida: shadow mesh manifest %u archetypes", unsigned(shadowMeshManifest.size()));
            }
        }
        const ArchMesh* out = nullptr;
        if (shadowMeshManifest.count(nameHash)) {
            char path[48];
            snprintf(path, sizeof path, "meshes_shadow/%08x.e3p", unsigned(nameHash));
            ArchMesh* m = new ArchMesh;
            if (loadArchMesh(path, *m)) out = m;
            else delete m;
        }
        shadowMeshCache[nameHash] = out;
        return out;
    }
    unsigned statShadowTrisDrawn = 0;

    // M42: opaque shadow casters merged per 64 m cell regardless of texture (position-only use of CompactVertex).
    std::vector<CellBatch> shadowBatches;
    size_t shadowBytes = 0;
    unsigned statShadowCasterTris = 0;

    // M42 memory accounting: bytes of a texture from its top level (DXT1 0.5 B/px, DXT5 1 B/px, else 4 B/px) + 1/3 mips.
    static size_t texBytesEstimate(IDirect3DTexture9* t) {
        if (!t) return 0;
        D3DSURFACE_DESC desc;
        if (t->GetLevelDesc(0, &desc) != S_OK) return 0;
        const size_t px = size_t(desc.Width) * size_t(desc.Height);
        const size_t top = (desc.Format == D3DFMT_DXT1) ? px / 2 : ((desc.Format == D3DFMT_DXT5) ? px : px * 4);
        return top + top / 3;
    }
    template <class Map> static size_t texMapBytes(const Map& m, unsigned& count) {
        size_t total = 0;
        count = 0;
        for (const auto& kv : m)
            if (kv.second) { total += texBytesEstimate(kv.second); count++; }
        return total;
    }
    template <class Map> static size_t archMapBytes(const Map& m, unsigned& count) {
        size_t total = 0;
        count = 0;
        for (const auto& kv : m) {
            if (!kv.second) continue;
            count++;
            total += sizeof(ArchMesh) + kv.second->v.capacity() * sizeof(Vertex) +
                     kv.second->i.capacity() * sizeof(uint32_t) + kv.second->parts.capacity() * sizeof(MeshPart);
        }
        return total;
    }
    void logMemoryBreakdown(const char* when) {
        unsigned nWorld = 0, nClose = 0, nSheet = 0, nSky = 0;
        const size_t world = texMapBytes(worldTexCache, nWorld), close = texMapBytes(closeTexCache, nClose);
        const size_t sheet = texMapBytes(terrainSheetTexCache, nSheet), sky = texMapBytes(skyTexCache, nSky);
        size_t atlas = 0;
        for (const SkyAtlas& at : skyAtlases) atlas += texBytesEstimate(at.tex);
        const size_t rts = texBytesEstimate(sceneRT) + texBytesEstimate(shadowRT);
        const size_t texTotal = world + close + sheet + sky + atlas + hdBytes + rts;
        unsigned nBaseM = 0, nHdM = 0, nShdM = 0, nCloseM = 0, nSkyM = 0;
        const size_t baseM = archMapBytes(meshCache, nBaseM), hdM = archMapBytes(hdMeshCache, nHdM);
        const size_t shdM = archMapBytes(shadowMeshCache, nShdM), closeM = archMapBytes(closePatchMeshCache, nCloseM);
        const size_t skyM = archMapBytes(skyPatchMeshCache, nSkyM);
        const size_t cpuMeshTotal = baseM + hdM + shdM + closeM + skyM;
        const size_t grandTotal = texTotal + batchBytes + shadowBytes + cpuMeshTotal;
        log("leonida: m42 mem (%s) worldtex %u (%u KiB) closetex %u (%u KiB) sheets %u (%u KiB) skytex %u (%u KiB) "
            "skyatlas %u KiB hdtex %u KiB (denied %u) | geom %u KiB shadowgeom %u KiB | rt %u KiB | "
            "textures total %u KiB | cpumesh %u KiB (base %u hd %u shd %u close %u sky %u) | total %u KiB | worldtex purged %u",
            when, nWorld, unsigned(world >> 10), nClose, unsigned(close >> 10), nSheet, unsigned(sheet >> 10), nSky,
            unsigned(sky >> 10), unsigned(atlas >> 10), unsigned(hdBytes >> 10), statHdDenied, unsigned(batchBytes >> 10),
            unsigned(shadowBytes >> 10), unsigned(rts >> 10), unsigned(texTotal >> 10), unsigned(cpuMeshTotal >> 10),
            unsigned(baseM >> 10), unsigned(hdM >> 10), unsigned(shdM >> 10), unsigned(closeM >> 10), unsigned(skyM >> 10),
            unsigned(grandTotal >> 10), statWorldTexPurged);
    }

    std::vector<Vec4> hdSpheres;  // M42: xyz centre, w radius; ranges referenced by CellBatch::sphFirst/sphCount

    void releaseBatches() {
        hdSpheres.clear();
        for (size_t i = 0; i < batches.size(); ++i) {
            CellBatch& b = batches[i];
            if (b.vb) b.vb->Release();
            if (b.ib) b.ib->Release();
        }
        batches.clear();
        for (InstBatch& b : instBatches) {
            if (b.vb) b.vb->Release();
            if (b.ib) b.ib->Release();
        }
        instBatches.clear();
        instPlacements.clear();
        instGeomBytes = 0;
        batchBytes = 0;
        statLodCovered = 0;
        statTreeTrim = 0;
        for (CellBatch& b : shadowBatches) {
            if (b.vb) b.vb->Release();
            if (b.ib) b.ib->Release();
        }
        shadowBatches.clear();
        shadowBytes = 0;
    }

    void emitCompactBatch(const std::vector<Vertex>& v, const std::vector<uint16_t>& idx,
                          Vec3 lo, Vec3 hi, float reach, unsigned instCount,
                          IDirect3DTexture9* tex, Vec4 tint, BatchLodMode lodMode, float lodX, float lodZ,
                          bool cutout = false, float meshRange = kPropMeshRange, bool isSkyline = false,
                          const std::vector<uint8_t>* vtags = nullptr, const std::vector<uint8_t>* vaoBytes = nullptr) {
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
        const bool tagged = vtags && vtags->size() == v.size();
        const bool hasAo = vaoBytes && vaoBytes->size() == v.size();
        for (size_t k = 0; k < v.size(); k++)
            cv[k] = packCompactVertex(v[k], center, invHalf, invUvScale,
                                      tagged ? (*vtags)[k] : uint8_t(0xFF),
                                      hasAo ? (*vaoBytes)[k] : uint8_t(0xFF));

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
        b.isSkyline = isSkyline;
        b.kind = isSkyline ? kKindSkyline : kKindSheet;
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

        if (!decalAtlasRead) readDecalAtlases();
        struct ClosePartRef {
            bool cutout;
            uint64_t texHash;
            IDirect3DTexture9* tex;
            const ArchMesh* mesh;
            uint16_t partIdx;
            int8_t atlas;
            uint8_t slot;
            float uShift, vShift;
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
                bool needHeightGrid = (closeCellHeights.find(ckey) == closeCellHeights.end());
                std::vector<float>* hgrid = needHeightGrid ? &closeCellHeights[ckey] : nullptr;
                if (hgrid) hgrid->assign(64 * 64, -1e9f);
                const float cellX0 = float(cx) * kTexCellSize, cellZ0 = float(cz) * kTexCellSize;
                for (const std::string& fpath : it->second) {
                    const ArchMesh* m = closePatchMeshFor(fpath);
                    if (!m || m->parts.empty()) continue;
                    cellLoaded = true;
                    const bool outerCloseCell = (abs(dx) >= 2 || abs(dz) >= 2);
                    for (size_t pi = 0; pi < m->parts.size(); ++pi) {
                        const MeshPart& mp = m->parts[pi];
                        bool cut = (closeCutoutSet.count(mp.texHash) > 0) || (decalTexSet.count(mp.texHash) > 0);
                        int8_t dAtlas = -1;
                        uint8_t dSlot = 0xFF;
                        float dUs = 0.0f, dVs = 0.0f;
                        IDirect3DTexture9* tex = nullptr;
                        uint64_t keyHash = mp.texHash;
                        if (cut) {
                            auto dit = decalAtlasSlot.find(mp.texHash);
                            if (dit != decalAtlasSlot.end()) {
                                float u0 = 1e30f, v0 = 1e30f, u1 = -1e30f, v1 = -1e30f;
                                for (uint32_t vk = 0; vk < mp.vCount; ++vk) {
                                    const Vertex& c = m->v[mp.vFirst + vk];
                                    u0 = fminf(u0, c.u), v0 = fminf(v0, c.v), u1 = fmaxf(u1, c.u), v1 = fmaxf(v1, c.v);
                                }
                                const float us = floorf(u0), vs = floorf(v0);
                                if (u1 - us <= kSkyAtlasMaxUv && v1 - vs <= kSkyAtlasMaxUv) {
                                    const int an = dit->second >> 8;
                                    dAtlas = int8_t(an);
                                    dSlot = uint8_t(dit->second & 0xFF);
                                    dUs = us;
                                    dVs = vs;
                                    tex = atlasTex(an);
                                    keyHash = (3ULL << 60) | uint64_t(an);
                                }
                            }
                        } else if (outerCloseCell && mp.texHash) {
                            // M61: route outer 5x5 close-terrain ring through mid_atlas to fill Crop 0 terrain voids at ~0 extra draws
                            if (!midAtlasRead) readMidAtlases();
                            auto mit = midAtlasSlot.find(mp.texHash);
                            if (mit != midAtlasSlot.end() && !skyAtlases[mit->second >> 8].cutout) {
                                float u0 = 1e30f, v0 = 1e30f, u1 = -1e30f, v1 = -1e30f;
                                for (uint32_t vk = 0; vk < mp.vCount; ++vk) {
                                    const Vertex& c = m->v[mp.vFirst + vk];
                                    u0 = fminf(u0, c.u), v0 = fminf(v0, c.v), u1 = fmaxf(u1, c.u), v1 = fmaxf(v1, c.v);
                                }
                                const float us = floorf(u0), vs = floorf(v0);
                                if (u1 - us <= kSkyAtlasMaxUv && v1 - vs <= kSkyAtlasMaxUv) {
                                    const int an = mit->second >> 8;
                                    dAtlas = int8_t(an);
                                    dSlot = uint8_t(mit->second & 0xFF);
                                    dUs = us;
                                    dVs = vs;
                                    tex = atlasTex(an);
                                    keyHash = (4ULL << 60) | uint64_t(an);
                                }
                            }
                        }
                        if (!tex) tex = closeTexFor(mp.texHash);
                        if (!tex) continue;
                        closeRefs.push_back({cut, keyHash, tex, m, uint16_t(pi), dAtlas, dSlot, dUs, dVs});
                        if (hgrid && !cut) {
                            for (uint32_t ik = 0; ik + 2 < mp.idxCount; ik += 3) {
                                const Vertex& a = m->v[m->i[mp.firstIdx + ik]];
                                const Vertex& b = m->v[m->i[mp.firstIdx + ik + 1]];
                                const Vertex& c = m->v[m->i[mp.firstIdx + ik + 2]];
                                if (a.ny + b.ny + c.ny < 1.8f) continue;
                                int x0 = std::max(0, int(floorf(fminf(a.px, fminf(b.px, c.px)) - cellX0)));
                                int x1 = std::min(63, int(floorf(fmaxf(a.px, fmaxf(b.px, c.px)) - cellX0)));
                                int z0 = std::max(0, int(floorf(fminf(a.pz, fminf(b.pz, c.pz)) - cellZ0)));
                                int z1 = std::min(63, int(floorf(fmaxf(a.pz, fmaxf(b.pz, c.pz)) - cellZ0)));
                                float den = (b.pz - c.pz) * (a.px - c.px) + (c.px - b.px) * (a.pz - c.pz);
                                if (fabsf(den) < 1e-4f) continue;
                                float invDen = 1.0f / den;
                                for (int gz = z0; gz <= z1; ++gz) {
                                    float pz = cellZ0 + float(gz) + 0.5f;
                                    for (int gx = x0; gx <= x1; ++gx) {
                                        float px = cellX0 + float(gx) + 0.5f;
                                        float w0 = ((b.pz - c.pz) * (px - c.px) + (c.px - b.px) * (pz - c.pz)) * invDen;
                                        float w1 = ((c.pz - a.pz) * (px - c.px) + (a.px - c.px) * (pz - c.pz)) * invDen;
                                        float w2 = 1.0f - w0 - w1;
                                        if (w0 >= -0.05f && w1 >= -0.05f && w2 >= -0.05f) {
                                            float hy = w0 * a.py + w1 * b.py + w2 * c.py;
                                            float& dst = (*hgrid)[size_t(gz) * 64 + size_t(gx)];
                                            if (hy > dst) dst = hy;
                                        }
                                    }
                                }
                            }
                        }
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
        std::vector<uint8_t> slotTag;
        size_t ci = 0;
        while (ci < closeRefs.size()) {
            const bool cut = closeRefs[ci].cutout;
            const uint64_t th = closeRefs[ci].texHash;
            const int8_t atlas = closeRefs[ci].atlas;
            IDirect3DTexture9* tex = closeRefs[ci].tex;
            v.clear();
            idx.clear();
            slotTag.clear();
            Vec3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
            const size_t sphStart = hdSpheres.size();
            size_t cj = ci;
            for (; cj < closeRefs.size() && closeRefs[cj].cutout == cut && closeRefs[cj].texHash == th; ++cj) {
                const ArchMesh* m = closeRefs[cj].mesh;
                const MeshPart& mp = m->parts[closeRefs[cj].partIdx];
                if (v.size() + mp.vCount > kBatchMaxVerts) break;
                const uint16_t base = uint16_t(v.size());
                const uint8_t sl = closeRefs[cj].slot;
                const float us = closeRefs[cj].uShift, vs = closeRefs[cj].vShift;
                Vec3 plo{1e30f, 1e30f, 1e30f}, phi{-1e30f, -1e30f, -1e30f};
                for (uint32_t vk = 0; vk < mp.vCount; ++vk) {
                    Vertex sv = m->v[mp.vFirst + vk];
                    if (cut) sv.py += 0.010f; // lift ground decals cleanly above asphalt to eliminate z-fighting
                    if (atlas >= 0) { sv.u -= us; sv.v -= vs; slotTag.push_back(sl); }
                    else {  // M61: baked vertex AO (normal length) for close terrain, same encoding as near/quad batches
                        const float nLen = sqrtf(sv.nx * sv.nx + sv.ny * sv.ny + sv.nz * sv.nz);
                        const float aoV = (nLen > 0.2f && nLen < 0.995f) ? nLen : 1.0f;
                        slotTag.push_back(uint8_t(0xF0u | unsigned(aoV * 15.0f + 0.5f)));
                    }
                    v.push_back(sv);
                    lo = {fminf(lo.x, sv.px), fminf(lo.y, sv.py), fminf(lo.z, sv.pz)};
                    hi = {fmaxf(hi.x, sv.px), fmaxf(hi.y, sv.py), fmaxf(hi.z, sv.pz)};
                    plo = {fminf(plo.x, sv.px), fminf(plo.y, sv.py), fminf(plo.z, sv.pz)};
                    phi = {fmaxf(phi.x, sv.px), fmaxf(phi.y, sv.py), fmaxf(phi.z, sv.pz)};
                }
                if (mp.vCount && atlas < 0) hdSpheres.push_back({(plo.x + phi.x) * 0.5f, (plo.y + phi.y) * 0.5f, (plo.z + phi.z) * 0.5f,
                                                                 length(phi - plo) * 0.5f});
                for (uint32_t ik = 0; ik < mp.idxCount; ++ik) {
                    idx.push_back(uint16_t(base + (m->i[mp.firstIdx + ik] - mp.vFirst)));
                }
            }
            if (cj == ci) { ++ci; continue; }
            const size_t closeBefore = batches.size();
            emitCompactBatch(v, idx, lo, hi, 260.0f, 0, tex, {1, 1, 1, 1}, kBatchAlways, 0, 0, cut, kPropMeshRange, false,
                             (atlas >= 0 || kVertexAo) ? &slotTag : nullptr);
            if (batches.size() == closeBefore) hdSpheres.resize(sphStart);
            if (batches.size() > closeBefore) {
                batches.back().sphFirst = uint32_t(sphStart);
                batches.back().sphCount = uint32_t(hdSpheres.size() - sphStart);
                batches.back().texHash = (atlas >= 0) ? 0ULL : th;
                batches.back().atlas = atlas;
                batches.back().isGround = true;
                batches.back().kind = kKindGround;
                if (cut) {
                    batches.back().blended = true;
                    batches.back().tint.w = 0.03f;
                } else if (atlas >= 0) {
                    batches.back().blended = false;
                    batches.back().tint.w = 0.0f;
                }
            }
            ci = cj;
        }

        // Emit continuous 4 m stitched base terrain sheets across the 3x3 resident tiles.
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

    // Rockstar SLOD1/SLOD2 city-block skyline layer outside the 5x5 resident HD window,
    // grouped into 4 directional quadrants so behind-camera skyline frustum-culls cleanly.
    void emitSkylineBatches() {
        if (!skylineRead) readSkylineManifests();
        if (!skyAtlasRead) readSkyAtlases();
        if (skyPatchFiles.empty()) return;

        struct SkyPartRef {
            uint8_t quad;
            bool cutout;
            bool usePalette;
            uint64_t texKey;
            IDirect3DTexture9* tex;
            unsigned palSlot;
            const ArchMesh* mesh;
            uint16_t partIdx;
            int8_t atlas;     // M42: skyline atlas index or -1
            uint8_t slot;     // atlas slot
            float uShift, vShift;
        };
        std::vector<SkyPartRef> skyRefs;

        for (int dz = -kTileRadius; dz <= kTileRadius; ++dz) {
            for (int dx = -kTileRadius; dx <= kTileRadius; ++dx) {
                const int tx = windowX + dx, tz = windowZ + dz;
                auto it = skyPatchFiles.find(solidKey(tx, tz));
                if (it == skyPatchFiles.end()) continue;
                const uint8_t quad = uint8_t((dx >= 0 ? 1 : 0) | (dz >= 0 ? 2 : 0));
                for (const std::string& fpath : it->second) {
                    const ArchMesh* m = skyPatchMeshFor(fpath);
                    if (!m || m->parts.empty()) continue;
                    for (size_t pi = 0; pi < m->parts.size(); ++pi) {
                        const MeshPart& mp = m->parts[pi];
                        if (mp.idxCount < 12) continue;
                        bool cut = skyCutoutSet.count(mp.texHash) > 0;
                        // M42: atlas-packed SLOD textures keep their real texture at any part size and share one draw
                        // per (quadrant, atlas). Parts whose UVs span more than kSkyAtlasMaxUv repeats stay separate
                        // (16-bit UV precision inside a merged batch).
                        auto ait = skyAtlasSlot.find(mp.texHash);
                        if (ait != skyAtlasSlot.end() && skyAtlases[ait->second >> 8].cutout == cut) {
                            float u0 = 1e30f, v0 = 1e30f, u1 = -1e30f, v1 = -1e30f;
                            for (uint32_t vk = 0; vk < mp.vCount; ++vk) {
                                const Vertex& c = m->v[mp.vFirst + vk];
                                u0 = fminf(u0, c.u), v0 = fminf(v0, c.v), u1 = fmaxf(u1, c.u), v1 = fmaxf(v1, c.v);
                            }
                            const float us = floorf(u0), vs = floorf(v0);
                            if (u1 - us <= kSkyAtlasMaxUv && v1 - vs <= kSkyAtlasMaxUv) {
                                const int an = ait->second >> 8;
                                skyRefs.push_back({quad, cut, false, 0x100ULL + uint64_t(an), atlasTex(an), 0u, m,
                                                   uint16_t(pi), int8_t(an), uint8_t(ait->second & 0xFF), us, vs});
                                continue;
                            }
                        }
                        IDirect3DTexture9* tex = skyTexFor(mp.texHash);
                        // Keep real .dds textures on skyline facades whenever available; fallback to proxyPalette only for tiny parts or missing tex
                        if (tex && (cut || mp.idxCount >= 12 || !proxyPalette)) {
                            skyRefs.push_back({quad, cut, false, mp.texHash, tex, 0u, m, uint16_t(pi), int8_t(-1), uint8_t(0xFF), 0.0f, 0.0f});
                        } else if (proxyPalette) {
                            auto pit = proxySlots.find(mp.texHash);
                            unsigned slot = (pit != proxySlots.end()) ? pit->second : 0u;
                            skyRefs.push_back({quad, false, true, 1ULL, proxyPalette, slot, m, uint16_t(pi), int8_t(-1), uint8_t(0xFF), 0.0f, 0.0f});
                        }
                    }
                }
            }
        }

        std::sort(skyRefs.begin(), skyRefs.end(), [](const SkyPartRef& a, const SkyPartRef& b) {
            if (a.quad != b.quad) return a.quad < b.quad;
            if (a.cutout != b.cutout) return a.cutout < b.cutout;
            return a.texKey < b.texKey;
        });

        std::vector<Vertex> v;
        std::vector<uint8_t> vtag, vao;
        std::vector<uint16_t> idx;
        std::vector<int32_t> remap;
        size_t si = 0;
        while (si < skyRefs.size()) {
            const uint8_t quad = skyRefs[si].quad;
            const bool cut = skyRefs[si].cutout;
            const uint64_t th = skyRefs[si].texKey;
            IDirect3DTexture9* tex = skyRefs[si].tex;
            const int8_t atlasIdx = skyRefs[si].atlas;
            v.clear();
            vtag.clear();
            vao.clear();
            idx.clear();
            Vec3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
            size_t sj = si;
            for (; sj < skyRefs.size() && skyRefs[sj].quad == quad &&
                   skyRefs[sj].cutout == cut && skyRefs[sj].texKey == th; ++sj) {
                const ArchMesh* m = skyRefs[sj].mesh;
                const MeshPart& mp = m->parts[skyRefs[sj].partIdx];
                if (v.size() + mp.vCount > kBatchMaxVerts) break;
                const bool usePal = skyRefs[sj].usePalette;
                const unsigned slot = skyRefs[sj].palSlot;
                const float palU = (float(slot % paletteWidth) + 0.5f) / float(paletteWidth);
                const float palV = (float(slot / paletteWidth) + 0.5f) / float(paletteWidth);
                remap.assign(mp.vCount, -1);
                for (uint32_t ik = 0; ik + 2 < mp.idxCount; ik += 3) {
                    const uint32_t i0 = m->i[mp.firstIdx + ik];
                    const uint32_t i1 = m->i[mp.firstIdx + ik + 1];
                    const uint32_t i2 = m->i[mp.firstIdx + ik + 2];
                    const Vertex& v0 = m->v[i0];
                    const Vertex& v1 = m->v[i1];
                    const Vertex& v2 = m->v[i2];
                    const float cx = (v0.px + v1.px + v2.px) * (1.0f / 3.0f);
                    const float cz = (v0.pz + v1.pz + v2.pz) * (1.0f / 3.0f);
                    const int tcx = int(floorf(cx / kTexCellSize));
                    const int tcz = int(floorf(cz / kTexCellSize));
                    if (abs(tcx - nearCellX) <= kNearCellRadius && abs(tcz - nearCellZ) <= kNearCellRadius)
                        continue;
                    const float nearCx = (float(nearCellX) + 0.5f) * kTexCellSize;
                    const float nearCz = (float(nearCellZ) + 0.5f) * kTexCellSize;
                    const float skDx = cx - nearCx, skDz = cz - nearCz;
                    if (skDx * skDx + skDz * skDz > 940.0f * 940.0f)
                        continue;

                    const uint32_t triOrig[3] = {i0, i1, i2};
                    uint16_t triOut[3];
                    for (int c = 0; c < 3; ++c) {
                        uint32_t rel = uint32_t(triOrig[c]) - mp.vFirst;
                        if (remap[rel] < 0) {
                            remap[rel] = int32_t(v.size());
                            Vertex sv = m->v[triOrig[c]];
                            const float nLen = sqrtf(sv.nx * sv.nx + sv.ny * sv.ny + sv.nz * sv.nz);
                            const float aoV = (nLen > 0.2f && nLen < 0.995f) ? nLen : 1.0f;
                            if (nLen > 1e-4f) { const float invL = 1.0f / nLen; sv.nx *= invL; sv.ny *= invL; sv.nz *= invL; }
                            if (usePal) { sv.u = palU; sv.v = palV; }
                            if (atlasIdx >= 0) { sv.u -= skyRefs[sj].uShift; sv.v -= skyRefs[sj].vShift; }
                            v.push_back(sv);
                            vtag.push_back(atlasIdx >= 0 ? skyRefs[sj].slot : uint8_t(0xF0u | unsigned(aoV * 15.0f + 0.5f)));
                            vao.push_back(uint8_t(clampf(aoV * 255.0f + 0.5f, 56.0f, 255.0f)));
                            lo = {fminf(lo.x, sv.px), fminf(lo.y, sv.py), fminf(lo.z, sv.pz)};
                            hi = {fmaxf(hi.x, sv.px), fmaxf(hi.y, sv.py), fmaxf(hi.z, sv.pz)};
                        }
                        triOut[c] = uint16_t(remap[rel]);
                    }
                    idx.push_back(triOut[0]);
                    idx.push_back(triOut[1]);
                    idx.push_back(triOut[2]);
                }
            }
            if (sj == si) { ++si; continue; }
            if (!idx.empty()) {
                const size_t skyBefore = batches.size();
                emitCompactBatch(v, idx, lo, hi, kFarPlane, 1, tex, {1, 1, 1, (atlasIdx >= 0 && !cut) ? 0.0f : 1.0f},
                                 kBatchAlways, 0, 0, cut, kPropMeshRange, true, &vtag, &vao);
                for (size_t bi = skyBefore; bi < batches.size(); ++bi) {
                    if (atlasIdx >= 0) batches[bi].atlas = atlasIdx;
                    batches[bi].halfExt.w = 0.000003f;  // M61: keep skyline behind resident HD/mid buildings (zero z-fighting!)
                }
            }
            si = sj;
        }
    }

    void buildBatches(bool rebuildSolids) {
        releaseBatches();
        if (rebuildSolids) {
            for (int z = windowZ - kTileRadius; z <= windowZ + kTileRadius; ++z)
                for (int x = windowX - kTileRadius; x <= windowX + kTileRadius; ++x)
                    ensureTerrainTileData(x, z);
            solids.clear();
            for (const Inst& n : resident) {
                if (hasMesh(n.nameHash)) addSolid(n.world);
            }
        }
        closePatchUsed.clear();
        emitTerrainBatches();
        if (!getenv("E360_NO_SKYLINE")) emitSkylineBatches();
        meshInstances = boxInstances = texturedInstances = 0;
        hdMeshUsed.clear();
        meshUsed.clear();
        shadowMeshUsed.clear();
        statHdMeshes = statHdMeshTris = 0;

        // Spatial grid of 16 m cells already covered by real 3D architectural meshes (O(1) manifest check, zero disk I/O).
        std::unordered_set<uint64_t> coveredCells;
        coveredCells.reserve(resident.size() / 4);
        for (const Inst& n : resident) {
            if (n.radius >= 3.5f && hasMesh(n.nameHash)) {
                const int cx = int(floorf(n.center.x / 16.0f)), cz = int(floorf(n.center.z / 16.0f));
                for (int dz = -1; dz <= 1; ++dz)
                    for (int dx = -1; dx <= 1; ++dx)
                        coveredCells.insert(solidKey(cx + dx, cz + dz));
            }
        }

        struct MeshPartItem {
            uint64_t cellKey;
            uint64_t texKey;
            uint32_t id;
            uint16_t partIdx;
            bool cutout;
            bool usePalette;
            unsigned palSlot;
            const ArchMesh* am;
            IDirect3DTexture9* tex;
            int8_t atlas;
            uint8_t slot;
            float uShift, vShift;
        };
        struct FarInstItem {
            unsigned paletteSlot;
            uint64_t cellKey;
            uint32_t id;
            float cellCx, cellCz;
            float meshRange;
        };
        struct ShadowItem {
            uint64_t cellKey;
            uint32_t id;
            uint16_t partIdx;
            const ArchMesh* am;
        };
        std::vector<ShadowItem> shadowItems;
        shadowItems.reserve(8192);
        std::vector<MeshPartItem> meshItems;
        std::vector<FarInstItem> farItems;
        std::vector<std::pair<uint64_t, uint32_t>> boxOrder;
        meshItems.reserve(8192);
        farItems.reserve(resident.size() / 4);
        boxOrder.reserve(256);

        if (!midAtlasRead) readMidAtlases();
        // M57/M58: verified exact-name main/LOD pairs share the same placement. Suppress a duplicate
        // only when exactly one matching main mesh is actually available in this near window.
        std::unordered_map<uint32_t, uint32_t> lodPairs;
        std::vector<uint8_t> pairBytes;
        if (readFile("mesh_lod_pairs.txt", pairBytes)) {
            std::string text(pairBytes.begin(), pairBytes.end());
            size_t off = 0;
            while (off < text.size()) {
                size_t end = text.find('\n', off);
                if (end == std::string::npos) end = text.size();
                unsigned lodHash = 0, mainHash = 0;
                if (sscanf(text.substr(off, end - off).c_str(), "%x %x", &lodHash, &mainHash) == 2)
                    lodPairs[uint32_t(lodHash)] = uint32_t(mainHash);
                off = end + 1;
            }
        }
        // M61 Fix #11: cycle guard so mutual pairs in mesh_lod_pairs.txt can never erase both buildings.
        for (auto it = lodPairs.begin(); it != lodPairs.end(); ) {
            auto rev = lodPairs.find(it->second);
            if (rev != lodPairs.end() && rev->second == it->first) it = lodPairs.erase(it);
            else ++it;
        }
        // M61 Fix #11: straddling-boundary near-window check. Any large building (radius >= 14 m) whose
        // footprint crosses into the 5x5 cell window (where emitSkylineBatches clips skyline tris!) MUST
        // stay in the near window so its outer half is never chopped off leaving floating rooftop props!
        const float winMinX = float(nearCellX - kNearCellRadius) * kTexCellSize;
        const float winMaxX = float(nearCellX + kNearCellRadius + 1) * kTexCellSize;
        const float winMinZ = float(nearCellZ - kNearCellRadius) * kTexCellSize;
        const float winMaxZ = float(nearCellZ + kNearCellRadius + 1) * kTexCellSize;
        auto instInNearWindow = [&](const Inst& x, int cd) -> bool {
            if (x.radius >= 14.0f) {
                if (cd <= kNearCellRadius) return true;
                if (x.radius >= 22.0f) {
                    const float pad = fminf(x.radius * 0.55f, 18.0f);
                    return (x.center.x + pad >= winMinX && x.center.x - pad <= winMaxX &&
                            x.center.z + pad >= winMinZ && x.center.z - pad <= winMaxZ);
                }
                return false;
            }
            return (x.radius >= 1.2f) ? (cd <= 1) : (cd == 0);
        };
        std::unordered_map<uint32_t, std::vector<const Inst*>> pairMains;
        for (const auto& pair : lodPairs) pairMains.emplace(pair.second, std::vector<const Inst*>{});
        const char* onlyPairHash = getenv("E360_ONLY_MESH");
        for (const Inst& candidate : resident) {
            auto found = pairMains.find(candidate.nameHash);
            if (found == pairMains.end()) continue;
            if (onlyPairHash && candidate.nameHash != uint32_t(strtoul(onlyPairHash, nullptr, 16))) continue;
            const int dist = std::max(abs(int(floorf(candidate.center.x / kTexCellSize)) - nearCellX),
                                      abs(int(floorf(candidate.center.z / kTexCellSize)) - nearCellZ));
            const bool candInNear = instInNearWindow(candidate, dist);
            if (!candInNear || !hasMesh(candidate.nameHash)) continue;
            const ArchMesh* available = hdMeshFor(candidate.nameHash);
            if (!available) available = meshFor(candidate.nameHash);
            if (available && !available->parts.empty()) found->second.push_back(&candidate);
        }
        unsigned duplicateLods = 0;
        // M61: pre-count outer-ring (cellDist >= 1) instances per archetype for GPU instancing (saves ~45-60 MiB on repeated veg/props).
        const bool instEnabled = !getenv("E360_NO_INST") && batchInstDecl && batchInstVs && batchInstAtlasVs && instDynVb;
        const size_t instMinSaveBytes = size_t(getenv("E360_INST_MIN_KIB") ? atoi(getenv("E360_INST_MIN_KIB")) : 96) * 1024u;
        std::unordered_map<uint32_t, unsigned> quadArchCnt;
        if (instEnabled) {
            for (uint32_t id = 0; id < resident.size(); id++) {
                const Inst& n = resident[id];
                if (!hasMesh(n.nameHash)) continue;
                const int tgx = int(floorf(n.center.x / kTexCellSize));
                const int tgz = int(floorf(n.center.z / kTexCellSize));
                const int cd = std::max(abs(tgx - nearCellX), abs(tgz - nearCellZ));
                if (cd < 1) continue;
                const bool inw = instInNearWindow(n, cd);
                if (!inw) continue;
                quadArchCnt[n.nameHash]++;
            }
        }
        std::unordered_set<uint32_t> instArchSet;
        std::unordered_map<uint32_t, std::vector<uint32_t>> instIdsByArch;
        if (instEnabled) {
            for (const auto& kv : quadArchCnt) {
                if (kv.second < 3) continue;
                const ArchMesh* am = midMeshFor(kv.first);
                if (!am) am = hdMeshFor(kv.first);
                if (!am) am = meshFor(kv.first);
                if (!am || am->parts.empty()) continue;
                size_t oneB = 0;
                for (const MeshPart& mp : am->parts) oneB += size_t(mp.vCount) * sizeof(CompactVertex) + size_t(mp.idxCount) * sizeof(uint16_t);
                if (size_t(kv.second - 1) * oneB >= instMinSaveBytes) {
                    instArchSet.insert(kv.first);
                }
            }
        }

        for (uint32_t id = 0; id < resident.size(); id++) {
            const Inst& n = resident[id];
            auto pair = lodPairs.find(n.nameHash);
            if (pair != lodPairs.end()) {
                unsigned matches = 0;
                for (const Inst* main : pairMains[pair->second]) {
                    const Vec3 delta = main->center - n.center;
                    if (delta.x*delta.x + delta.y*delta.y + delta.z*delta.z > 20.25f) continue; // M61: match verified LOD pairs up to 4.5 m center offset
                    if (main->radius < n.radius*0.72f || main->radius > n.radius*1.38f) continue;
                    bool aligned = true;
                    for (unsigned k = 0; k < 12; ++k)
                        if (fabsf(main->meshWorld.m[k] - n.meshWorld.m[k]) > 0.03f) aligned = false;
                    if (aligned) ++matches;
                }
                if (matches == 1) { ++duplicateLods; continue; }
            }
            const char* onlyHash = getenv("E360_ONLY_MESH");
            if (onlyHash && n.nameHash != uint32_t(strtoul(onlyHash, nullptr, 16))) continue;
            const char* traceHash = getenv("E360_TRACE_MESH");
            const bool traceMesh = traceHash && n.nameHash == uint32_t(strtoul(traceHash, nullptr, 16));
            if (traceMesh) log("leonida: trace mesh %08x center %.2f %.2f %.2f radius %.2f manifest %d", unsigned(n.nameHash), n.center.x, n.center.y, n.center.z, n.radius, int(hasMesh(n.nameHash)));
            if (hasMesh(n.nameHash)) {
                const int tgx = int(floorf(n.center.x / kTexCellSize));
                const int tgz = int(floorf(n.center.z / kTexCellSize));
                const int cellDist = std::max(abs(tgx - nearCellX), abs(tgz - nearCellZ));
                const float dxP = n.center.x - pos.x, dzP = n.center.z - pos.z;
                const float dist2dSq = dxP * dxP + dzP * dzP;
                // M61 memory: GTA draws an entity only within its authentic lodDist; beyond it the placed _lod partner
                // takes over. For archetypes with a verified placed _lod partner (data/lod_covered61.txt), drop the
                // main mesh outside the near window once past lodDist + one streaming cell. Opt-in: E360_LODCOVER=1.
                if (cellDist > 1 && lodCoveredFor(n.nameHash) && dist2dSq > (n.lodDist + kTexCellSize) * (n.lodDist + kTexCellSize)) {
                    statLodCovered++;
                    continue;
                }
                if (cellDist >= 1 && n.radius < 14.0f && n.drawDist > 0.0f && treeTrimOn()) {
                    const float reachT = n.drawDist + kTexCellSize * 0.5f;
                    if (dist2dSq > reachT * reachT) { statTreeTrim++; continue; }
                }
                // M45 whole-map quality:
                // - Use un-shredded HD meshes out to cellDist <= 1 (128 m) for buildings/houses (radius >= 3.5 m) so
                //   mid-range buildings never show M27 pyfqmr wall holes!
                // - Keep utility poles / medium props (radius >= 1.2 m) in cellDist <= 1 so transformers never float!
                const bool inNearWindow = instInNearWindow(n, cellDist);

                if (inNearWindow) {
                    const ArchMesh* midAm = (cellDist >= 2) ? midMeshFor(n.nameHash) : nullptr;
                    const ArchMesh* hdAm = (midAm || cellDist > kNearCellRadius) ? nullptr : ((cellDist == 0 || (cellDist == 1 && n.radius >= 3.5f) ||
                                            (cellDist <= ringHdCells() && n.radius >= 14.0f)) ? hdMeshFor(n.nameHash) : nullptr);
                    const ArchMesh* am = midAm ? midAm : (hdAm ? hdAm : meshFor(n.nameHash));
                    if (traceMesh) log("leonida: trace mesh %08x cellDist %d hd %d loaded %d parts %u", unsigned(n.nameHash), cellDist, int(hdAm != nullptr), int(am != nullptr), am ? unsigned(am->parts.size()) : 0u);
                    if (hdAm) {
                        statHdMeshes++;
                        statHdMeshTris += unsigned(hdAm->i.size() / 3);
                    }
                    if (am && !am->parts.empty()) {
                        // M61: route repeated outer-ring archetypes to GPU instancing (1 local VB/IB + per-instance 3x4 transforms).
                        if (cellDist >= 1 && instArchSet.count(n.nameHash)) {
                            instIdsByArch[n.nameHash].push_back(id);
                            if ((cellDist <= 1 && n.radius >= 2.0f) || (cellDist == 2 && n.radius >= 10.0f)) {
                                const float sdx = n.center.x - (float(nearCellX) + 0.5f) * kTexCellSize;
                                const float sdz = n.center.z - (float(nearCellZ) + 0.5f) * kTexCellSize;
                                const float sReach = kShadowCasterReach + n.radius;
                                if (sdx * sdx + sdz * sdz <= sReach * sReach) {
                                    const ArchMesh* sm = shadowMeshFor(n.nameHash);
                                    if (!sm && n.radius >= 8.0f) {
                                        const ArchMesh* fb = midAm ? midAm : meshFor(n.nameHash);
                                        if (fb && fb->i.size() <= 24000u) sm = fb;
                                    }
                                    if (sm && sm->parts.empty()) sm = nullptr;
                                    const uint64_t sKey = (1ULL << 60) | solidKey(int(floorf(n.center.x / 64.0f)), int(floorf(n.center.z / 64.0f)));
                                    for (size_t spi = 0; sm && spi < sm->parts.size(); spi++) {
                                        const MeshPart& smp = sm->parts[spi];
                                        if (smp.texHash && (cutoutTexSet.count(smp.texHash) || decalTexSet.count(smp.texHash))) continue;
                                        if (smp.idxCount < 36) continue;
                                        shadowItems.push_back({sKey, id, uint16_t(spi), sm});
                                    }
                                }
                            }
                            meshInstances++;
                            texturedInstances++;
                            continue;
                        }
                        uint64_t blockKey = 0;
                        if (cellDist == 0) {
                            const int bx = int(floorf(n.center.x / 128.0f));
                            const int bz = int(floorf(n.center.z / 128.0f));
                            blockKey = (1ULL << 60) | (uint64_t(uint32_t(bx + 0x8000)) << 32) | uint32_t(bz + 0x8000);
                        } else {
                            // M43: merge outer-ring (cellDist >= 1) per texture instead of splitting across 4 quadrants
                            // (saves 50-67 duplicate draws in dense views; kBatchMaxVerts splits large geometry and
                            // hdSpheres tracks per-instance spheres for HD texture priority).
                            blockKey = (2ULL << 60);
                        }
                        // M54: keep real Rockstar .dds textures on close/mid buildings (52 m: 12, cellDist==1: 270, cellDist==2: 660) to push all 12 views under 600 draws
                        const uint32_t minTexIdx = (dist2dSq <= 54.0f * 54.0f) ? 12u : ((cellDist <= 1) ? 18u : 180u);
                        bool hasCutoutPart = false;
                        for (size_t pi = 0; pi < am->parts.size(); pi++) {
                            const uint64_t pth = am->parts[pi].texHash;
                            if (pth && (cutoutTexSet.count(pth) > 0 || decalTexSet.count(pth) > 0)) { hasCutoutPart = true; break; }
                        }
                        bool anyTex = false;
                        for (size_t pi = 0; pi < am->parts.size(); pi++) {
                            const MeshPart& mp = am->parts[pi];
                            if (hasCutoutPart && mp.texHash == 0 && mp.idxCount <= 120) continue;
                            const bool cut = mp.texHash && (cutoutTexSet.count(mp.texHash) > 0 || decalTexSet.count(mp.texHash) > 0);
                            // Cull distant mesh decals and small cutout parts before batching.
                            // The close-terrain pass emits road markings independently.
                            bool isDecalPart = false;
                            if (cut) {
                                isDecalPart = decalTexSet.count(mp.texHash) > 0 || mp.texHash == 0x0e5350d3d7cbb68dULL;
                                const bool inDecalAtlas = decalAtlasSlot.count(mp.texHash) > 0;
                                if (isDecalPart && ((inDecalAtlas && dist2dSq > kDecalKeepDist * kDecalKeepDist) || (!inDecalAtlas && (cellDist >= 2 || dist2dSq > 40.0f * 40.0f)))) continue;
                                if (!isDecalPart && cellDist >= 2 && mp.idxCount < kFarCutoutMinIdx) continue;
                                if (!isDecalPart && dist2dSq > 64.0f * 64.0f && mp.idxCount < kMidCutoutMinIdx) continue;
                            }
                            // M44: route blended decals into map-wide decal atlases (saves ~70-80 near decal draws!).
                            if (isDecalPart) {
                                auto dit = decalAtlasSlot.find(mp.texHash);
                                if (dit != decalAtlasSlot.end()) {
                                    float u0 = 1e30f, v0 = 1e30f, u1 = -1e30f, v1 = -1e30f;
                                    for (uint32_t vk = 0; vk < mp.vCount; ++vk) {
                                        const Vertex& c = am->v[mp.vFirst + vk];
                                        u0 = fminf(u0, c.u), v0 = fminf(v0, c.v), u1 = fmaxf(u1, c.u), v1 = fmaxf(v1, c.v);
                                    }
                                    const float us = floorf(u0), vs = floorf(v0);
                                    if (u1 - us <= kSkyAtlasMaxUv && v1 - vs <= kSkyAtlasMaxUv) {
                                        const int an = dit->second >> 8;
                                        meshItems.push_back({blockKey, (3ULL << 60) | uint64_t(an), id, uint16_t(pi), true, false, 0u,
                                                             am, atlasTex(an), int8_t(an), uint8_t(dit->second & 0xFF), us, vs});
                                        anyTex = true;
                                        continue;
                                    }
                                }
                            }
                            // M58: outer-ring (>66 m, outside shadows & 64 m HD texture range) routes eligible textures
                            // through wrapped mid_atlas sheets (keeps real textures, slashes quad draws & fixes birdseye skips).
                            if (!isDecalPart && (cellDist >= 2 || (cellDist >= 1 && dist2dSq > 54.0f * 54.0f)) && mp.texHash) {
                                auto mit = midAtlasSlot.find(mp.texHash);
                                if (mit != midAtlasSlot.end() && skyAtlases[mit->second >> 8].cutout == cut) {
                                    float u0 = 1e30f, v0 = 1e30f, u1 = -1e30f, v1 = -1e30f;
                                    for (uint32_t vk = 0; vk < mp.vCount; ++vk) {
                                        const Vertex& c = am->v[mp.vFirst + vk];
                                        u0 = fminf(u0, c.u), v0 = fminf(v0, c.v), u1 = fmaxf(u1, c.u), v1 = fmaxf(v1, c.v);
                                    }
                                    const float us = floorf(u0), vs = floorf(v0);
                                    if (u1 - us <= kSkyAtlasMaxUv && v1 - vs <= kSkyAtlasMaxUv) {
                                        const int an = mit->second >> 8;
                                        meshItems.push_back({blockKey, (4ULL << 60) | uint64_t(an), id, uint16_t(pi), cut, false, 0u,
                                                             am, atlasTex(an), int8_t(an), uint8_t(mit->second & 0xFF), us, vs});
                                        anyTex = true;
                                        continue;
                                    }
                                }
                            }
                            IDirect3DTexture9* tex = mp.texHash ? worldTexFor(mp.texHash) : nullptr;
                            if (!cut && proxyPalette && (!tex || mp.idxCount < minTexIdx)) {
                                auto pit = proxySlots.find(mp.texHash);
                                unsigned pslot = (pit != proxySlots.end()) ? pit->second : 0u;
                                meshItems.push_back({blockKey, 1ULL, id, uint16_t(pi), false, true, pslot, am, proxyPalette, int8_t(-1), uint8_t(0xFF), 0.0f, 0.0f});
                                if (mp.texHash) anyTex = true;
                            } else {
                                if (tex) anyTex = true;
                                uint64_t texKey = tex ? mp.texHash : 0ULL;
                                meshItems.push_back({blockKey, texKey, id, uint16_t(pi), tex && cut, false, 0u, am, tex, int8_t(-1), uint8_t(0xFF), 0.0f, 0.0f});
                            }
                        }
                        // M61 merged shadow casters: 32 m cells in own cell (crisp near cascade) + 64 m cells in outer rings
                        // (cellDist 1..2, up to +/-155 m) so skyscrapers, overpasses & cranes cast shadows across the city.
                        if ((cellDist <= 1 && n.radius >= (cellDist == 0 ? 0.3f : 2.0f)) ||
                            (cellDist == 2 && n.radius >= 10.0f)) {
                            const float sdx = n.center.x - (float(nearCellX) + 0.5f) * kTexCellSize;
                            const float sdz = n.center.z - (float(nearCellZ) + 0.5f) * kTexCellSize;
                            const float sReach = kShadowCasterReach + n.radius;
                            if (sdx * sdx + sdz * sdz <= sReach * sReach) {
                                const ArchMesh* sm = (cellDist == 0 && n.radius < 8.0f) ? am : shadowMeshFor(n.nameHash);
                                if (!sm) {
                                    if (cellDist == 0) sm = am;
                                    else if (n.radius >= 8.0f) {
                                        const ArchMesh* fb = midAm ? midAm : meshFor(n.nameHash);
                                        if (fb && fb->i.size() <= 24000u) sm = fb;
                                    }
                                }
                                if (sm && sm->parts.empty()) sm = nullptr;
                                const uint64_t sKey = (cellDist == 0)
                                    ? solidKey(int(floorf(n.center.x / 32.0f)), int(floorf(n.center.z / 32.0f)))
                                    : ((1ULL << 60) | solidKey(int(floorf(n.center.x / 64.0f)), int(floorf(n.center.z / 64.0f))));
                                for (size_t spi = 0; sm && spi < sm->parts.size(); spi++) {
                                    const MeshPart& smp = sm->parts[spi];
                                    if (smp.texHash && (cutoutTexSet.count(smp.texHash) || decalTexSet.count(smp.texHash))) continue;
                                    if (cellDist > 0 && smp.idxCount < 36) continue;
                                    shadowItems.push_back({sKey, id, uint16_t(spi), sm});
                                }
                            }
                        }
                        meshInstances++;
                        if (anyTex) texturedInstances++;
                    }
                }
                // Distant buildings outside kNearCellRadius are already covered by real Rockstar SLOD skyline meshes (emitSkylineBatches);
                // never emit 6-quad AABB cubes over them!
            }
        }

        if (!lodPairs.empty()) log("leonida: verified duplicate LODs suppressed %u", duplicateLods);

        // Use crisp flat per-face normals on proxy massing (eliminates diagonal pillow shading).
        std::vector<Vertex> boxV, v;
        std::vector<uint16_t> boxI, idx;
        std::vector<uint8_t> aoTag, aoVal;  // M61: aoVal carries baked AO for atlas batches in CompactVertex w[1] high 16 bits
        buildUnitBox(boxV, boxI, true);

        // 1a. Near real-mesh parts within the resident window, merged by (128 m block, cutout, texture/palette):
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
            const int8_t atlas = meshItems[i].atlas;
            IDirect3DTexture9* tex = meshItems[i].tex;
            v.clear();
            idx.clear();
            Vec3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
            float reach = 0;
            aoTag.clear();
            aoVal.clear();
            const size_t sphStart = hdSpheres.size();
            uint32_t sphId = 0xFFFFFFFFu;
            Vec3 slo{1e30f, 1e30f, 1e30f}, shi{-1e30f, -1e30f, -1e30f};
            size_t j = i;
            for (; j < meshItems.size() && meshItems[j].cellKey == cellKey &&
                   meshItems[j].cutout == cutout && meshItems[j].texKey == texKey;
                 j++) {
                const Inst& n = resident[meshItems[j].id];
                const ArchMesh* am = meshItems[j].am;
                const MeshPart& mp = am->parts[meshItems[j].partIdx];
                if (v.size() + mp.vCount > kBatchMaxVerts) break;
                const bool usePal = meshItems[j].usePalette;
                const unsigned pslot = meshItems[j].palSlot;
                const float palU = (float(pslot % paletteWidth) + 0.5f) / float(paletteWidth);
                const float palV = (float(pslot / paletteWidth) + 0.5f) / float(paletteWidth);
                const uint16_t base = uint16_t(v.size());
                const bool isDecal = ((texKey >> 60) == 3ULL) || (cutout && (decalTexSet.count(texKey) > 0 || texKey == 0x0e5350d3d7cbb68dULL));
                const uint8_t dSlot = meshItems[j].slot;
                const float dUs = meshItems[j].uShift, dVs = meshItems[j].vShift;
                // M42 facade tint: one pastel stucco tint per 24 m building footprint for pale neutral wall textures.
                unsigned tintIdx = 15u;
                if (kFacadeTint && !usePal && !cutout && n.radius >= kTintMinRadius && neutralWallTex.count(mp.texHash)) {
                    const uint32_t gx = uint32_t(int(floorf(n.center.x / 24.0f)) + 0x8000);
                    const uint32_t gz = uint32_t(int(floorf(n.center.z / 24.0f)) + 0x8000);
                    tintIdx = ((gx * 73856093u) ^ (gz * 19349663u)) % 15u;
                }
                if (atlas < 0 && meshItems[j].id != sphId) {
                    if (sphId != 0xFFFFFFFFu)
                        hdSpheres.push_back({(slo.x + shi.x) * 0.5f, (slo.y + shi.y) * 0.5f, (slo.z + shi.z) * 0.5f,
                                             length(shi - slo) * 0.5f});
                    sphId = meshItems[j].id;
                    slo = {1e30f, 1e30f, 1e30f}, shi = {-1e30f, -1e30f, -1e30f};
                }
                for (uint32_t vk = 0; vk < mp.vCount; vk++) {
                    const Vertex& c = am->v[mp.vFirst + vk];
                    Vec3 p = transformPoint({c.px, c.py, c.pz}, n.meshWorld);
                    Vec3 nn = normalize(transformDir({c.nx, c.ny, c.nz}, n.meshWorld));
                    if (cutout) p = p + nn * (isDecal ? 0.008f : 0.003f); // prevent co-planar architectural decal z-fighting
                    const float uu = (atlas >= 0) ? (c.u - dUs) : (usePal ? palU : c.u);
                    const float vv = (atlas >= 0) ? (c.v - dVs) : (usePal ? palV : c.v);
                    v.push_back({p.x, p.y, p.z, nn.x, nn.y, nn.z, uu, vv});
                    slo = {fminf(slo.x, p.x), fminf(slo.y, p.y), fminf(slo.z, p.z)};
                    shi = {fmaxf(shi.x, p.x), fmaxf(shi.y, p.y), fmaxf(shi.z, p.z)};
                    const float nLen = sqrtf(c.nx * c.nx + c.ny * c.ny + c.nz * c.nz);
                    const float aoV = (nLen > 0.2f && nLen < 0.995f) ? nLen : 1.0f;
                    aoVal.push_back(uint8_t(clampf(aoV * 255.0f + 0.5f, 56.0f, 255.0f)));
                    if (atlas >= 0) {
                        aoTag.push_back(dSlot);
                    } else {
                        aoTag.push_back(uint8_t((tintIdx << 4) | unsigned(aoV * 15.0f + 0.5f)));
                    }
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
                float shade = 0.76f + 0.14f * float((uint32_t(cellKey) * 2654435761u) >> 29) / 7.0f;
                tint = {shade, shade * 0.96f, shade * 0.90f, 1.0f};
            }
            if (sphId != 0xFFFFFFFFu)
                hdSpheres.push_back({(slo.x + shi.x) * 0.5f, (slo.y + shi.y) * 0.5f, (slo.z + shi.z) * 0.5f, length(shi - slo) * 0.5f});
            const size_t batchesBefore = batches.size();
            emitCompactBatch(v, idx, lo, hi, reach, unsigned(j - i), tex, tint, kBatchAlways, 0, 0, cutout, kPropMeshRange,
                             false, (atlas >= 0 || kVertexAo) ? &aoTag : nullptr, (atlas >= 0) ? &aoVal : nullptr);
            if (batches.size() == batchesBefore) hdSpheres.resize(sphStart);
            if (batches.size() > batchesBefore) {
                batches.back().sphFirst = uint32_t(sphStart);
                batches.back().sphCount = uint32_t(hdSpheres.size() - sphStart);
                batches.back().kind = ((cellKey >> 60) == 1) ? kKindNear : kKindQuad;
                batches.back().atlas = atlas;
                if (atlas < 0 && tex && texKey > 1ULL) batches.back().texHash = texKey;
                const bool batchIsDecal = ((texKey >> 60) == 3ULL) || (cutout && (decalTexSet.count(texKey) > 0 || texKey == 0x0e5350d3d7cbb68dULL));
                if (batchIsDecal) {
                    batches.back().blended = true;
                    batches.back().tint.w = 0.03f;
                } else if (atlas >= 0) {
                    batches.back().blended = false;
                    batches.back().tint.w = cutout ? 1.0f : 0.0f;
                }
            }
            i = j;
        }

        // M61: build GPU-instanced local-space archetype batches (1 VB/IB per archetype material group + Stream-1 placements).
        if (!instIdsByArch.empty()) {
            size_t savedEst = 0;
            unsigned nInstArchs = 0;
            struct LocalPart {
                bool cutout;
                uint64_t texKey;
                IDirect3DTexture9* tex;
                int8_t atlas;
                uint8_t slot;
                float uShift, vShift;
                bool usePal;
                unsigned palSlot;
                uint16_t partIdx;
            };
            std::vector<LocalPart> lparts;
            std::vector<Vertex> lv;
            std::vector<uint16_t> lidx;
            std::vector<uint8_t> ltag, lao;
            for (const auto& kv : instIdsByArch) {
                const uint32_t nh = kv.first;
                const std::vector<uint32_t>& ids = kv.second;
                if (ids.empty()) continue;
                const ArchMesh* am = midMeshFor(nh);
                if (!am) am = hdMeshFor(nh);
                if (!am) am = meshFor(nh);
                if (!am || am->parts.empty()) continue;
                const uint32_t pFirst = uint32_t(instPlacements.size());
                Vec3 uLo{1e30f, 1e30f, 1e30f}, uHi{-1e30f, -1e30f, -1e30f};
                for (uint32_t rid : ids) {
                    const Inst& n = resident[rid];
                    const float* m = n.meshWorld.m;
                    InstPlacement pl;
                    pl.xf.r0[0] = m[0]; pl.xf.r0[1] = m[4]; pl.xf.r0[2] = m[8];  pl.xf.r0[3] = m[12];
                    pl.xf.r1[0] = m[1]; pl.xf.r1[1] = m[5]; pl.xf.r1[2] = m[9];  pl.xf.r1[3] = m[13];
                    pl.xf.r2[0] = m[2]; pl.xf.r2[1] = m[6]; pl.xf.r2[2] = m[10]; pl.xf.r2[3] = m[14];
                    pl.center = n.center;
                    pl.radius = n.radius;
                    pl.reach = n.lodDist * 4.0f + 24.0f;
                    instPlacements.push_back(pl);
                    uLo = {fminf(uLo.x, n.center.x - n.radius), fminf(uLo.y, n.center.y - n.radius), fminf(uLo.z, n.center.z - n.radius)};
                    uHi = {fmaxf(uHi.x, n.center.x + n.radius), fmaxf(uHi.y, n.center.y + n.radius), fmaxf(uHi.z, n.center.z + n.radius)};
                }
                const uint32_t pCount = uint32_t(instPlacements.size()) - pFirst;
                lparts.clear();
                for (size_t pi = 0; pi < am->parts.size(); pi++) {
                    const MeshPart& mp = am->parts[pi];
                    const bool cut = mp.texHash && (cutoutTexSet.count(mp.texHash) > 0 || decalTexSet.count(mp.texHash) > 0);
                    if (cut && (decalTexSet.count(mp.texHash) > 0 || mp.texHash == 0x0e5350d3d7cbb68dULL)) continue;
                    if (cut && mp.idxCount < kMidCutoutMinIdx) continue;
                    if (mp.texHash) {
                        auto mit = midAtlasSlot.find(mp.texHash);
                        if (mit != midAtlasSlot.end() && skyAtlases[mit->second >> 8].cutout == cut) {
                            float u0 = 1e30f, v0 = 1e30f, u1 = -1e30f, v1 = -1e30f;
                            for (uint32_t vk = 0; vk < mp.vCount; ++vk) {
                                const Vertex& c = am->v[mp.vFirst + vk];
                                u0 = fminf(u0, c.u); v0 = fminf(v0, c.v); u1 = fmaxf(u1, c.u); v1 = fmaxf(v1, c.v);
                            }
                            const float us = floorf(u0), vs = floorf(v0);
                            if (u1 - us <= kSkyAtlasMaxUv && v1 - vs <= kSkyAtlasMaxUv) {
                                const int an = mit->second >> 8;
                                lparts.push_back({cut, (4ULL << 60) | uint64_t(an), atlasTex(an), int8_t(an),
                                                  uint8_t(mit->second & 0xFF), us, vs, false, 0u, uint16_t(pi)});
                                continue;
                            }
                        }
                    }
                    IDirect3DTexture9* tex = mp.texHash ? worldTexFor(mp.texHash) : nullptr;
                    if (!cut && proxyPalette && (!tex || mp.idxCount < 18u)) {
                        auto pit = proxySlots.find(mp.texHash);
                        lparts.push_back({false, 1ULL, proxyPalette, int8_t(-1), uint8_t(0xFF), 0, 0, true,
                                          (pit != proxySlots.end()) ? pit->second : 0u, uint16_t(pi)});
                    } else if (tex) {
                        lparts.push_back({cut, mp.texHash, tex, int8_t(-1), uint8_t(0xFF), 0, 0, false, 0u, uint16_t(pi)});
                    }
                }
                std::sort(lparts.begin(), lparts.end(), [](const LocalPart& a, const LocalPart& b) {
                    if (a.cutout != b.cutout) return a.cutout < b.cutout;
                    return a.texKey < b.texKey;
                });
                size_t li = 0;
                while (li < lparts.size()) {
                    const bool cut = lparts[li].cutout;
                    const uint64_t tk = lparts[li].texKey;
                    const int8_t atl = lparts[li].atlas;
                    IDirect3DTexture9* tex = lparts[li].tex;
                    lv.clear(); lidx.clear(); ltag.clear(); lao.clear();
                    Vec3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
                    size_t lj = li;
                    for (; lj < lparts.size() && lparts[lj].cutout == cut && lparts[lj].texKey == tk; lj++) {
                        const MeshPart& mp = am->parts[lparts[lj].partIdx];
                        if (lv.size() + mp.vCount > kBatchMaxVerts) break;
                        const uint16_t base = uint16_t(lv.size());
                        const float palU = (float(lparts[lj].palSlot % paletteWidth) + 0.5f) / float(paletteWidth);
                        const float palV = (float(lparts[lj].palSlot / paletteWidth) + 0.5f) / float(paletteWidth);
                        for (uint32_t vk = 0; vk < mp.vCount; vk++) {
                            const Vertex& c = am->v[mp.vFirst + vk];
                            const float nLen = sqrtf(c.nx * c.nx + c.ny * c.ny + c.nz * c.nz);
                            const float aoV = (nLen > 0.2f && nLen < 0.995f) ? nLen : 1.0f;
                            Vec3 nn = (nLen > 1e-4f) ? Vec3{c.nx / nLen, c.ny / nLen, c.nz / nLen} : Vec3{0, 1, 0};
                            Vec3 p{c.px, c.py, c.pz};
                            if (cut) p = p + nn * 0.003f;
                            const float uu = (atl >= 0) ? (c.u - lparts[lj].uShift) : (lparts[lj].usePal ? palU : c.u);
                            const float vv = (atl >= 0) ? (c.v - lparts[lj].vShift) : (lparts[lj].usePal ? palV : c.v);
                            lv.push_back({p.x, p.y, p.z, nn.x, nn.y, nn.z, uu, vv});
                            lao.push_back(uint8_t(clampf(aoV * 255.0f + 0.5f, 56.0f, 255.0f)));
                            ltag.push_back(atl >= 0 ? lparts[lj].slot : uint8_t(0xF0u | unsigned(aoV * 15.0f + 0.5f)));
                            lo = {fminf(lo.x, p.x), fminf(lo.y, p.y), fminf(lo.z, p.z)};
                            hi = {fmaxf(hi.x, p.x), fmaxf(hi.y, p.y), fmaxf(hi.z, p.z)};
                        }
                        for (uint32_t ik = 0; ik < mp.idxCount; ik++)
                            lidx.push_back(uint16_t(base + (am->i[mp.firstIdx + ik] - mp.vFirst)));
                    }
                    if (lj == li) { li++; continue; }
                    if (!lv.empty() && !lidx.empty()) {
                        Vec3 ctr = (lo + hi) * 0.5f, hlf = (hi - lo) * 0.5f;
                        if (hlf.x < 0.01f) hlf.x = 0.01f;
                        if (hlf.y < 0.01f) hlf.y = 0.01f;
                        if (hlf.z < 0.01f) hlf.z = 0.01f;
                        Vec3 invH{1.0f / hlf.x, 1.0f / hlf.y, 1.0f / hlf.z};
                        float maxUv = 1.0f;
                        for (const Vertex& vx : lv) { maxUv = fmaxf(maxUv, fmaxf(fabsf(vx.u), fabsf(vx.v))); }
                        float uvSc = clampf(ceilf(maxUv * 1.002f), 1.0f, 1024.0f);
                        float invUv = 1.0f / uvSc;
                        std::vector<CompactVertex> cv(lv.size());
                        for (size_t k = 0; k < lv.size(); k++)
                            cv[k] = packCompactVertex(lv[k], ctr, invH, invUv, ltag[k], lao[k]);
                        InstBatch ib;
                        ib.vb = createVertexBuffer(cv.data(), unsigned(cv.size() * sizeof(CompactVertex)));
                        ib.ib = createIndexBuffer(lidx.data(), unsigned(lidx.size()));
                        ib.tex = tex ? tex : white;
                        ib.vertices = unsigned(cv.size());
                        ib.triangles = unsigned(lidx.size() / 3);
                        ib.lo = uLo; ib.hi = uHi;
                        ib.centerScale = {ctr.x, ctr.y, ctr.z, uvSc};
                        ib.halfExt = {hlf.x, hlf.y, hlf.z, 0.0f};
                        ib.tint = {1.0f, 1.0f, 1.0f, (atl >= 0 && !cut) ? 0.0f : 1.0f};
                        ib.texHash = (atl < 0 && tex && tk > 1ULL) ? tk : 0ULL;
                        ib.cutout = cut;
                        ib.atlas = atl;
                        ib.instFirst = pFirst;
                        ib.instCount = pCount;
                        const size_t by = cv.size() * sizeof(CompactVertex) + lidx.size() * sizeof(uint16_t);
                        batchBytes += by;
                        instGeomBytes += by;
                        if (pCount > 1) savedEst += by * (pCount - 1);
                        instBatches.push_back(ib);
                    }
                    li = lj;
                }
                nInstArchs++;
            }
            log("leonida: m61 instanced %u archs -> %u batches (%u placements, %u KiB geom, saved ~%u KiB)",
                nInstArchs, unsigned(instBatches.size()), unsigned(instPlacements.size()),
                unsigned(instGeomBytes >> 10), unsigned(savedEst >> 10));
        }

        purgeUnusedHdMeshes();

        // M42: merged opaque shadow casters (one draw per 64 m cell, split at 64 K vertices).
        std::sort(shadowItems.begin(), shadowItems.end(), [](const ShadowItem& a, const ShadowItem& b) {
            if (a.cellKey != b.cellKey) return a.cellKey < b.cellKey;
            if (a.id != b.id) return a.id < b.id;
            return a.partIdx < b.partIdx;
        });
        statShadowCasterTris = 0;
        size_t si = 0;
        while (si < shadowItems.size()) {
            const uint64_t ck = shadowItems[si].cellKey;
            v.clear();
            idx.clear();
            Vec3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
            size_t sj = si;
            for (; sj < shadowItems.size() && shadowItems[sj].cellKey == ck; sj++) {
                const Inst& n = resident[shadowItems[sj].id];
                const ArchMesh* am = shadowItems[sj].am;
                const MeshPart& mp = am->parts[shadowItems[sj].partIdx];
                if (v.size() + mp.vCount > kBatchMaxVerts) break;
                const uint16_t base = uint16_t(v.size());
                for (uint32_t vk = 0; vk < mp.vCount; vk++) {
                    const Vertex& c = am->v[mp.vFirst + vk];
                    Vec3 p = transformPoint({c.px, c.py, c.pz}, n.meshWorld);
                    v.push_back({p.x, p.y, p.z, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f});
                    lo = {fminf(lo.x, p.x), fminf(lo.y, p.y), fminf(lo.z, p.z)};
                    hi = {fmaxf(hi.x, p.x), fmaxf(hi.y, p.y), fmaxf(hi.z, p.z)};
                }
                for (uint32_t ik = 0; ik < mp.idxCount; ik++)
                    idx.push_back(uint16_t(base + uint16_t(am->i[mp.firstIdx + ik] - mp.vFirst)));
            }
            if (sj == si) { si++; continue; }
            const size_t before = batches.size();
            const size_t bytesBefore = batchBytes;
            emitCompactBatch(v, idx, lo, hi, kFarPlane, unsigned(sj - si), white, {1, 1, 1, 1}, kBatchAlways, 0, 0);
            if (batches.size() > before) {
                shadowBatches.push_back(batches.back());
                batches.pop_back();
                shadowBytes += batchBytes - bytesBefore;
                batchBytes = bytesBefore;
                statShadowCasterTris += shadowBatches.back().triangles;
            }
            si = sj;
        }
        purgeUnusedCpuMeshes();

        // 1b. Shared far-LOD palette massing batch:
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
            float shade = 0.76f + 0.14f * float((uint32_t(cellKey) * 2654435761u) >> 29) / 7.0f;
            emitCompactBatch(v, idx, lo, hi, reach, unsigned(fj - fi), proxyPalette,
                             proxyPalette ? Vec4{1, 1, 1, 1} : Vec4{shade, shade * 0.96f, shade * 0.90f, 1.0f},
                             kBatchFarBox, cellCx, cellCz, false, mRange);
            fi = fj;
        }

        // 2. Grounded medium fallback architectural massing (warm Florida stucco tones).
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
            float shade = 0.78f + 0.12f * float((uint32_t(key) * 2654435761u) >> 29) / 7.0f;
            emitCompactBatch(v, idx, lo, hi, reach, unsigned(j - i), nullptr,
                             {shade, shade * 0.95f, shade * 0.89f, 1.0f}, kBatchAlways, 0, 0);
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
            n.drawDist = (ri.flags == 0) ? a.lodDist * 4.0f + 24.0f : a.lodDist;  // M61: propinst rows encode lodDist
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

    unsigned statShadowDraws = 0, statTotalGpuDraws = 0;

    static inline uint16_t rdU16(const uint8_t* p) {
        uint16_t v;
        memcpy(&v, p, 2);
        return kSwapBytes ? uint16_t((v >> 8) | (v << 8)) : v;
    }

    bool loadSkinnedRig(SkinnedRig& rig, const char* relPath, bool isFemale) {
        rig.isFemale = isFemale;
        std::vector<uint8_t> bytes;
        if (!readFile(relPath, bytes) || bytes.size() < 48) return false;
        const uint8_t* b = bytes.data();
        if (memcmp(b, "E3S1", 4) != 0) return false;
        const uint32_t nBones = rdU32(b + 4);
        const uint32_t nParts = rdU32(b + 8);
        const uint32_t nVerts = rdU32(b + 12);
        const uint32_t nIdx   = rdU32(b + 16);
        if (nBones != 21 || nParts == 0 || nVerts == 0 || nVerts > 65535 || nIdx < 3) return false;
        const size_t need = 48 + size_t(nBones) * 20 + size_t(nParts) * 80 + size_t(nVerts) * 40 + size_t(nIdx) * 2;
        if (bytes.size() < need) return false;

        rig.boundsMin = {rdF32(b + 20), rdF32(b + 24), rdF32(b + 28)};
        rig.boundsMax = {rdF32(b + 32), rdF32(b + 36), rdF32(b + 40)};
        float hdrAdduct = rdF32(b + 44);
        rig.restArmAdduct = (isfinite(hdrAdduct) && hdrAdduct > 0.01f && hdrAdduct < 1.2f) ? hdrAdduct : (isFemale ? 0.44f : 0.46f);

        size_t off = 48;
        rig.bones.resize(nBones);
        for (uint32_t bi = 0; bi < nBones; ++bi, off += 20) {
            rig.bones[bi].parent = rdI32(b + off);
            rig.bones[bi].bindWorld = {rdF32(b + off + 4), rdF32(b + off + 8), rdF32(b + off + 12)};
        }
        for (uint32_t bi = 0; bi < nBones; ++bi) {
            int par = rig.bones[bi].parent;
            rig.bones[bi].bindLocal = (par >= 0 && par < int(nBones))
                                          ? (rig.bones[bi].bindWorld - rig.bones[size_t(par)].bindWorld)
                                          : rig.bones[bi].bindWorld;
        }

        rig.parts.resize(nParts);
        for (uint32_t pi = 0; pi < nParts; ++pi, off += 80) {
            rig.parts[pi].firstIdx = rdU32(b + off);
            rig.parts[pi].idxCount = rdU32(b + off + 4);
            rig.parts[pi].matKind  = rdU32(b + off + 8);
            char tpath[65] = {};
            memcpy(tpath, b + off + 16, 64);
            rig.parts[pi].tex = tpath[0] ? loadTexture(tpath) : white;
        }

        rig.srcVerts.resize(nVerts);
        for (uint32_t vi = 0; vi < nVerts; ++vi, off += 40) {
            SkinnedVertSrc& sv = rig.srcVerts[vi];
            sv.px = rdF32(b + off + 0);  sv.py = rdF32(b + off + 4);  sv.pz = rdF32(b + off + 8);
            sv.nx = rdF32(b + off + 12); sv.ny = rdF32(b + off + 16); sv.nz = rdF32(b + off + 20);
            sv.u  = rdF32(b + off + 24); sv.v  = rdF32(b + off + 28);
            memcpy(sv.bi, b + off + 32, 4);
            memcpy(sv.bw, b + off + 36, 4);
        }

        std::vector<uint16_t> idxCpu(nIdx);
        for (uint32_t ii = 0; ii < nIdx; ++ii) idxCpu[ii] = rdU16(b + off + ii * 2);

        if (FAILED(device()->CreateVertexBuffer(nVerts * sizeof(ModelVertex), D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY,
                                                0, D3DPOOL_DEFAULT, &rig.dynVb, nullptr)))
            return false;
        rig.ib = createIndexBuffer(idxCpu.data(), nIdx);
        if (!rig.ib) return false;
        log("leonida: loaded skinned rig %s (%u verts, %u tris, %u parts)", relPath, nVerts, nIdx / 3, nParts);
        return true;
    }

    static void stepCharAnim(CharAnimState& a, float speed, bool grounded, float dt) {
        a.idleTime += dt;
        const float tWalk   = (grounded && speed > 0.18f && speed <= 4.2f) ? clampf(speed / 1.6f, 0.35f, 1.0f) : 0.0f;
        const float tRun    = (grounded && speed > 3.2f && speed <= 11.5f) ? clampf((speed - 2.5f) / 4.5f, 0.0f, 1.0f) : 0.0f;
        const float tSprint = (grounded && speed > 9.5f) ? clampf((speed - 9.5f) / 6.0f, 0.0f, 1.0f) : 0.0f;
        const float tAir    = grounded ? 0.0f : 1.0f;
        const float rate    = clampf(dt * 8.5f, 0.0f, 1.0f);
        a.walkW   = lerpf(a.walkW,   tWalk * (1.0f - tRun), rate);
        a.runW    = lerpf(a.runW,    tRun * (1.0f - tSprint), rate);
        a.sprintW = lerpf(a.sprintW, tSprint, rate);
        a.airW    = lerpf(a.airW,    tAir, clampf(dt * 12.0f, 0.0f, 1.0f));
        if (speed > 0.18f && grounded) {
            // Realistic biomechanical cadence (rad/s): ~5.2 walk -> ~8.8 run -> ~12.2 sprint
            const float freq = (speed < 4.0f) ? (3.4f + speed * 0.85f) : (6.6f + fminf(speed - 4.0f, 12.0f) * 0.46f);
            a.phase += freq * dt;
            if (a.phase > 628.3185f) a.phase -= 628.3185f;
        }
    }

    void skinCharacterToVB(SkinnedRig& rig, const CharAnimState& a) {
        if (!rig.valid()) return;
        const float wWalk = a.walkW, wRun = a.runW, wSprint = a.sprintW, wAir = a.airW;
        const float loco = clampf(wWalk + wRun + wSprint, 0.0f, 1.0f);
        const float idle = clampf(1.0f - loco - wAir, 0.0f, 1.0f);
        const float ph = a.phase;
        const float s1 = sinf(ph), c1 = cosf(ph), c2 = cosf(ph * 2.0f), s2 = sinf(ph * 2.0f);
        const float fem = rig.isFemale ? 1.0f : 0.0f;

        Mat4 localRot[21];
        for (int b = 0; b < 21; ++b) localRot[b] = Mat4::identity();
        Vec3 pelvisShift{0, 0, 0};

        // 1. Pelvis bounce, hip sway, & counter-rotation
        const float bounceAmp = wWalk * 0.018f + wRun * 0.038f + wSprint * 0.048f;
        pelvisShift.y = -bounceAmp * (0.5f - 0.5f * c2) + idle * 0.004f * sinf(a.idleTime * 2.1f);
        pelvisShift.x = (wWalk * (0.016f + 0.010f * fem) + wRun * 0.012f) * c1 + idle * (0.008f * fem);
        // M46: natural GTA 5 relaxed contrapposto idle stance (relaxed shoulder drop, natural elbow bend, relaxed wrists, subtle hip/knee shift)
        const float hipRoll = (wWalk * (0.045f + 0.035f * fem) + wRun * 0.040f + wSprint * 0.045f) * s1 + idle * (0.035f + 0.025f * fem);
        const float hipYaw  = (wWalk * 0.085f + wRun * 0.13f + wSprint * 0.17f) * s1 + idle * (0.06f + 0.04f * sinf(a.idleTime * 0.65f));
        localRot[1] = rotationZ(hipRoll) * rotationY(hipYaw);

        // 2. Spine forward athletic lean + counter-twist + idle breathing
        const float lean = -(wWalk * 0.045f + wRun * 0.15f + wSprint * 0.25f + wAir * 0.10f) + idle * 0.025f;
        const float twist = -hipYaw * 0.55f;
        const float breath = idle * 0.016f * sinf(a.idleTime * 2.1f);
        localRot[2] = rotationX(lean * 0.35f) * rotationY(twist * 0.45f) * rotationZ(-hipRoll * 0.55f);
        localRot[3] = rotationX(lean * 0.35f + breath) * rotationY(twist * 0.55f) * rotationZ(-hipRoll * 0.35f);
        localRot[4] = rotationX(lean * 0.30f + breath) * rotationY(twist * 0.50f);

        // 3. Stabilized Neck & Head gaze + subtle natural idle glance
        const float headLookY = idle * 0.09f * sinf(a.idleTime * 0.52f) - twist * 0.50f;
        const float headPitch = -lean * 0.68f + idle * 0.025f * cosf(a.idleTime * 0.85f) + bounceAmp * 0.6f * s2;
        localRot[5] = rotationX(headPitch * 0.45f) * rotationY(headLookY * 0.45f);
        localRot[6] = rotationX(headPitch * 0.55f) * rotationY(headLookY * 0.55f);

        // 4. Clavicles, UpperArms (M49c: relaxed GTA 5 natural arm hang beside ribcage, curved elbows & relaxed wrists), Forearms & wrists
        const float baseAdduct = rig.restArmAdduct * (1.24f - 0.28f * wAir) - (wRun * 0.05f + wSprint * 0.08f);
        const float armSwingAmp = wWalk * 0.30f + wRun * 0.64f + wSprint * 0.90f;
        const float lArmSwing = -s1 * armSwingAmp + wAir * 0.42f + idle * (0.02f + 0.012f * sinf(a.idleTime * 1.4f));
        const float rArmSwing =  s1 * armSwingAmp + wAir * 0.42f + idle * (-0.01f - 0.012f * sinf(a.idleTime * 1.4f));
        localRot[7]  = rotationZ(0.055f * idle + 0.02f * loco) * rotationY(-s1 * 0.04f * loco);
        localRot[11] = rotationZ(-0.055f * idle - 0.02f * loco) * rotationY(-s1 * 0.04f * loco);
        localRot[8]  = rotationZ(baseAdduct)  * rotationX(lArmSwing);
        localRot[12] = rotationZ(-baseAdduct) * rotationX(rArmSwing);

        // Relaxed natural elbow & wrist hang close to hips
        const float elbowBase = idle * 0.14f + wWalk * 0.28f + wRun * 0.85f + wSprint * 1.15f + wAir * 0.62f;
        const float lElbow = elbowBase + fmaxf(0.0f, lArmSwing) * 0.42f;
        const float rElbow = elbowBase + fmaxf(0.0f, rArmSwing) * 0.42f;
        localRot[9]  = rotationX(lElbow) * rotationZ(-0.03f * idle);
        localRot[13] = rotationX(rElbow) * rotationZ(0.03f * idle);
        localRot[10] = rotationZ(-0.04f * idle) * rotationX(0.05f * idle + 0.06f * loco);
        localRot[14] = rotationZ(0.04f * idle) * rotationX(0.05f * idle + 0.06f * loco);

        // 5. Thighs, Calves (real knee bend + subtle idle contrapposto on left leg), and Feet
        const float thighAmp = wWalk * 0.42f + wRun * 0.70f + wSprint * 0.92f;
        const float kneeAmp  = wWalk * 0.66f + wRun * 1.20f + wSprint * 1.48f;
        float lThigh = s1 * thighAmp + wAir * 0.50f + idle * 0.07f;
        float rThigh = -s1 * thighAmp - wAir * 0.20f - idle * 0.02f;
        float lKnee  = -fmaxf(0.0f, c1 * 0.85f + 0.15f) * kneeAmp - wWalk * 0.05f - wAir * 0.75f - idle * 0.11f;
        float rKnee  = -fmaxf(0.0f, -c1 * 0.85f + 0.15f) * kneeAmp - wWalk * 0.05f - wAir * 0.42f - idle * 0.02f;
        float lAnkle = -0.35f * lKnee + (s1 > 0.2f ? 0.14f * loco : -0.10f * loco);
        float rAnkle = -0.35f * rKnee + (-s1 > 0.2f ? 0.14f * loco : -0.10f * loco);

        // Keep natural straight leg alignment (0.015 rad, zero knock-kneed X-pinching or hip flares!)
        const float thighAdduct = 0.015f * (1.0f - 0.5f * wSprint);
        localRot[15] = rotationZ(thighAdduct - hipRoll * 0.5f) * rotationX(lThigh);
        localRot[16] = rotationX(lKnee);
        localRot[17] = rotationZ(-thighAdduct * 0.85f) * rotationX(lAnkle);
        localRot[18] = rotationZ(-thighAdduct - hipRoll * 0.5f) * rotationX(rThigh);
        localRot[19] = rotationX(rKnee);
        localRot[20] = rotationZ(thighAdduct * 0.85f) * rotationX(rAnkle);

        // Forward kinematics along topological parent chain (parent < bi) -> M_skin[bi] = T(-bindWorld[bi]) * worldPose[bi]
        Mat4 worldPose[21];
        Mat4 skinMat[21];
        for (int bi = 0; bi < 21; ++bi) {
            const int par = rig.bones[size_t(bi)].parent;
            Vec3 locT = rig.bones[size_t(bi)].bindLocal;
            if (bi == 1) locT = locT + pelvisShift;
            Mat4 localM = localRot[bi] * translation(locT);
            worldPose[bi] = (par >= 0) ? (localM * worldPose[par]) : localM;
            const Vec3 bw = rig.bones[size_t(bi)].bindWorld;
            skinMat[bi] = translation({-bw.x, -bw.y, -bw.z}) * worldPose[bi];
        }

        // Fast 4-bone linear blend skinning into D3DUSAGE_DYNAMIC VB (zero GPU stalls via Xenos g_renamePool!)
        void* rawOut = nullptr;
        const size_t nV = rig.srcVerts.size();
        if (FAILED(rig.dynVb->Lock(0, unsigned(nV * sizeof(ModelVertex)), &rawOut, D3DLOCK_DISCARD)) || !rawOut) return;
        ModelVertex* dst = static_cast<ModelVertex*>(rawOut);
        const SkinnedVertSrc* src = rig.srcVerts.data();
        const float inv255 = 1.0f / 255.0f;

        for (size_t vi = 0; vi < nV; ++vi) {
            const SkinnedVertSrc& sv = src[vi];
            float ox = 0.0f, oy = 0.0f, oz = 0.0f;
            float onx = 0.0f, ony = 0.0f, onz = 0.0f;
            for (int k = 0; k < 4; ++k) {
                const uint8_t wu = sv.bw[k];
                if (!wu) continue;
                const float w = float(wu) * inv255;
                const float* m = skinMat[sv.bi[k] < 21 ? sv.bi[k] : 0].m;
                ox  += w * (sv.px * m[0] + sv.py * m[4] + sv.pz * m[8]  + m[12]);
                oy  += w * (sv.px * m[1] + sv.py * m[5] + sv.pz * m[9]  + m[13]);
                oz  += w * (sv.px * m[2] + sv.py * m[6] + sv.pz * m[10] + m[14]);
                onx += w * (sv.nx * m[0] + sv.ny * m[4] + sv.nz * m[8]);
                ony += w * (sv.nx * m[1] + sv.ny * m[5] + sv.nz * m[9]);
                onz += w * (sv.nx * m[2] + sv.ny * m[6] + sv.nz * m[10]);
            }
            dst[vi] = {ox, oy, oz, onx, ony, onz, sv.u, sv.v};
        }
        rig.dynVb->Unlock();
    }

    void loadCharRig(int idx, const char* prefix) {
        CharRig& r = chars[idx];
        char p[96];
        snprintf(p, sizeof p, "models/characters/%s.e3m", prefix);
        r.full = loadModel(p);
        snprintf(p, sizeof p, "models/characters/%s_torso.e3m", prefix);
        r.torso = loadModel(p);
        snprintf(p, sizeof p, "models/characters/%s_larm.e3m", prefix);
        r.larm = loadModel(p);
        snprintf(p, sizeof p, "models/characters/%s_rarm.e3m", prefix);
        r.rarm = loadModel(p);
        snprintf(p, sizeof p, "models/characters/%s_lleg.e3m", prefix);
        r.lleg = loadModel(p);
        snprintf(p, sizeof p, "models/characters/%s_rleg.e3m", prefix);
        r.rleg = loadModel(p);
        snprintf(p, sizeof p, "models/characters/%s_pivots.txt", prefix);
        std::vector<uint8_t> pb;
        if (readFile(p, pb) && !pb.empty()) {
            pb.push_back(0);
            sscanf(reinterpret_cast<const char*>(pb.data()), "%f %f %f %f %f",
                   &r.shX, &r.shY, &r.hipX, &r.hipY, &r.height);
        }
    }

    void toggleVehicle() {
        if (activeVehicle >= 0) {
            const ParkedVehicle& v = vehicles[size_t(activeVehicle)];
            // Step out beside the driver door
            Vec3 side{-cosf(v.yaw), 0.0f, sinf(v.yaw)};
            pos = v.pos + side * 2.1f;
            pos.y = groundAt(pos.x, pos.z) + kPlayerHalfH;
            yaw = v.yaw;
            activeVehicle = -1;
            play(jumpSound, 0.55f, 0.85f);
            return;
        }
        int best = -1;
        float bestD2 = 7.5f * 7.5f;
        for (size_t i = 0; i < vehicles.size(); ++i) {
            float dx = vehicles[i].pos.x - pos.x, dz = vehicles[i].pos.z - pos.z;
            float d2 = dx * dx + dz * dz;
            if (d2 < bestD2 && vehicles[i].model) {
                bestD2 = d2;
                best = int(i);
            }
        }
        if (best >= 0) {
            activeVehicle = best;
            play(jumpSound, 0.7f, 1.25f);
            rumble(0, 0.3f, 0.15f);
            rumbleLeft = 0.12f;
        }
    }

public:
    void configure(Config& c) override { c.title = "Leonida_X360"; }

    bool init() override {
        logDrawBudget = getenv("E360_LOG_DRAW_BUDGET") != nullptr;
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

        {
            std::vector<Vertex> sv;
            std::vector<uint16_t> si;
            addQuad(sv, si, {0.0f, 0.025f, 0.0f}, {0.5f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.5f}, {0.0f, 1.0f, 0.0f}, 1.0f);
            shadowQuad.create(sv, si);
        }
        {
            std::vector<Vertex> ov;
            std::vector<uint16_t> oi;
            addQuad(ov, oi, {0.0f, 0.0f, 0.0f}, {3500.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 3500.0f}, {0.0f, 1.0f, 0.0f}, 140.0f);
            oceanQuad.create(ov, oi);
        }
        {
            // Fullscreen clip-space quad: (-1,+1)->(0,0) top-left, (+1,-1)->(1,1) bottom-right
            std::vector<Vertex> fv = {
                {-1.0f, +1.0f, 0.0f, 0, 0, 1, 0.0f, 0.0f},
                {+1.0f, +1.0f, 0.0f, 0, 0, 1, 1.0f, 0.0f},
                {+1.0f, -1.0f, 0.0f, 0, 0, 1, 1.0f, 1.0f},
                {-1.0f, -1.0f, 0.0f, 0, 0, 1, 0.0f, 1.0f},
            };
            std::vector<uint16_t> fi = {0, 1, 2, 0, 2, 3};
            fsQuad.create(fv, fi);
        }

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

        D3DVERTEXELEMENT9 fsElements[] = {
            {0, 0, D3DDECLTYPE_FLOAT3, 0, D3DDECLUSAGE_POSITION, 0},
            {0, 24, D3DDECLTYPE_FLOAT2, 0, D3DDECLUSAGE_TEXCOORD, 0},
            D3DDECL_END()};
        device()->CreateVertexDeclaration(fsElements, &fsDecl);

        D3DVERTEXELEMENT9 batchElements[] = {
            {0, 0, D3DDECLTYPE_SHORT4N, 0, D3DDECLUSAGE_POSITION, 0},
            {0, 8, D3DDECLTYPE_UBYTE4N, 0, D3DDECLUSAGE_NORMAL, 0},
            {0, 12, D3DDECLTYPE_SHORT2N, 0, D3DDECLUSAGE_TEXCOORD, 0},
            D3DDECL_END()};
        device()->CreateVertexDeclaration(batchElements, &batchDecl);

        D3DVERTEXELEMENT9 batchInstElements[] = {
            {0, 0, D3DDECLTYPE_SHORT4N, 0, D3DDECLUSAGE_POSITION, 0},
            {0, 8, D3DDECLTYPE_UBYTE4N, 0, D3DDECLUSAGE_NORMAL, 0},
            {0, 12, D3DDECLTYPE_SHORT2N, 0, D3DDECLUSAGE_TEXCOORD, 0},
            {1, 0, D3DDECLTYPE_FLOAT4, 0, D3DDECLUSAGE_TEXCOORD, 1},
            {1, 16, D3DDECLTYPE_FLOAT4, 0, D3DDECLUSAGE_TEXCOORD, 2},
            {1, 32, D3DDECLTYPE_FLOAT4, 0, D3DDECLUSAGE_TEXCOORD, 3},
            D3DDECL_END()};
        device()->CreateVertexDeclaration(batchInstElements, &batchInstDecl);
        device()->CreateVertexBuffer(kMaxVisInsts * sizeof(InstXform), D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY,
                                     0, D3DPOOL_DEFAULT, &instDynVb, nullptr);

        vs = vertexShader("lit");
        ps = pixelShader("lit");
        batchVs = vertexShader("batch");
        batchPs = pixelShader("batch");
        batchCutoutPs = pixelShader("batch_cutout");
        batchAtlasVs = vertexShader("batch_atlas");
        batchAtlasPs = pixelShader("batch_atlas");
        batchInstVs = vertexShader("batch_inst");
        batchInstAtlasVs = vertexShader("batch_inst_atlas");
        shadowBatchVs = vertexShader("shadow_batch");
        shadowLitVs   = vertexShader("shadow_lit");
        shadowBatchPs = pixelShader("shadow_batch");
        shadowCutoutPs = pixelShader("shadow_cutout");
        skyVs = vertexShader("sky");
        skyPs = pixelShader("sky");
        fxaaVs = vertexShader("fxaa");
        fxaaPs = pixelShader("fxaa");
        waterPs = pixelShader("water");
        if (!decl || !fsDecl || !batchDecl || !vs || !ps || !batchVs || !batchPs || !batchCutoutPs ||
            !shadowBatchVs || !shadowLitVs || !shadowBatchPs || !shadowCutoutPs || !skyVs || !skyPs || !fxaaVs || !fxaaPs)
            return false;

        // Allocate 1280x720 RGBA8 shadow atlas (two 640x720 cascades, fits inside Xenos 720p eDRAM tile budget!) & FXAA scene RT
        if (SUCCEEDED(device()->CreateTexture(1280, 720, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &shadowRT, nullptr)) && shadowRT)
            shadowRT->GetSurfaceLevel(0, &shadowSurf);
        if (SUCCEEDED(device()->CreateTexture(1280, 720, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &sceneRT, nullptr)) && sceneRT)
            sceneRT->GetSurfaceLevel(0, &sceneSurf);

        uint32_t one[16];
        for (uint32_t& t : one) t = 0xFFFFFFFFu;
        white = createTexture(4, 4, one);
        {
            uint32_t flatN[16];
            for (uint32_t& t : flatN) t = 0xFF8080FFu;  // M61: flat tangent-space normal (0,0,1)
            flatNormal = createTexture(4, 4, flatN);
            for (uint32_t& t : flatN) t = 0xFF808080u;
            greyDetail = createTexture(4, 4, flatN);
            groundDetail = loadTexture("textures/detail/ground_detail.dds");
            log("leonida: m61 ground detail map %s", groundDetail ? "loaded" : "missing");
        }
        {
            // M56: 128x128 seamless tropical Leonida ocean wave texture (turquoise-cerulean Atlantic/Keys water)
            std::vector<uint32_t> opx(128 * 128);
            for (int y = 0; y < 128; ++y) {
                const float v = float(y) * (2.0f * kPi / 128.0f);
                for (int x = 0; x < 128; ++x) {
                    const float u = float(x) * (2.0f * kPi / 128.0f);
                    float w = 0.50f * sinf(u * 2.0f + v * 1.0f)
                            + 0.30f * sinf(u * 5.0f - v * 3.0f + 1.2f)
                            + 0.20f * cosf(u * 8.0f + v * 7.0f - 0.7f);
                    float crest = clampf((w + 1.0f) * 0.5f, 0.0f, 1.0f);
                    float foam = crest > 0.91f ? (crest - 0.91f) * 3.5f : 0.0f;
                    uint8_t r = uint8_t(clampf(14.0f + crest * 20.0f + foam * 120.0f, 0.0f, 255.0f));
                    uint8_t g = uint8_t(clampf(48.0f + crest * 32.0f + foam * 105.0f, 0.0f, 255.0f));
                    uint8_t b = uint8_t(clampf(76.0f + crest * 36.0f + foam * 95.0f, 0.0f, 255.0f));
                    opx[size_t(y) * 128 + size_t(x)] = rgba(r, g, b, 230);
                }
            }
            oceanTex = createTexture(128, 128, opx.data());
        }

        // Load real 21-bone skinned Lucia, Jason, and 6 varied Vice City NPCs (keeping legacy .e3m as fallback)
        loadSkinnedRig(skinnedChars[0], "models/characters/lucia.e3s", true);
        loadSkinnedRig(skinnedChars[1], "models/characters/jason.e3s", false);
        const char* npcPaths[6] = {
            "models/characters/npc_f0.e3s", "models/characters/npc_m0.e3s",
            "models/characters/npc_f1.e3s", "models/characters/npc_m1.e3s",
            "models/characters/npc_f2.e3s", "models/characters/npc_m2.e3s",
        };
        for (int ni = 0; ni < 6; ++ni) loadSkinnedRig(npcRigs[ni], npcPaths[ni], (ni % 2) == 0);
        loadCharRig(0, "lucia");
        loadCharRig(1, "jason");
        const char* playerName = getenv("E360_PLAYER");
        activeChar = (playerName && strcmp(playerName, "jason") == 0) ? 1 : 0;

        // Original Leonida Scaleform fonts (data.rpf[6][2]) + uncompressed UI sprites (ttdb_ui.ttpf)
        fontArtDeco = loadFont("fonts/art_deco.e3f");
        fontRobin = loadFont("fonts/robin_bold.e3f");
        fontPricedown = loadFont("fonts/pricedown.e3f");

        uiPortrait[0] = loadTexture("textures/ui/ui_lucia.dds");
        uiPortrait[1] = loadTexture("textures/ui/ui_jason.dds");
        uiFlamingo = loadTexture("textures/ui/ui_flamingo.dds");
        uiWeapon = loadTexture("textures/ui/ui_weapon.dds");
        uiDrive = loadTexture("textures/ui/ui_drive.dds");
        uiPlate = loadTexture("textures/ui/ui_plate.dds");
        blobShadow = loadTexture("textures/ui/blob_shadow.dds");

        // Full-HD #ft Leonida vehicles + 4 real 3D rims/tyres across the district
        Model* mComet = loadModel("models/vehicles/comet.e3m");
        Model* mBanshee = loadModel("models/vehicles/banshee.e3m");
        Model* mPolice = loadModel("models/vehicles/police.e3m");
        vehicles.push_back({"ZORRUSSO", mComet, {-1074.5f, 3.0f, -44.2f}, 0.12f, 0.0f, 0.0f, rgba(255, 70, 95)});
        vehicles.push_back({"COQUETTE", mBanshee, {-1399.5f, 4.0f, -389.5f}, 2.35f, 0.0f, 0.0f, rgba(65, 175, 255)});
        vehicles.push_back({"VCPD STANIER", mPolice, {-1062.5f, 3.0f, 198.5f}, -0.45f, 0.0f, 0.0f, rgba(235, 240, 255)});

        // Spawn 8 ambient Vice City pedestrians strolling along sidewalks near Patio, Street, & Block!
        auto addNpc = [&](int rIdx, Vec3 a, Vec3 b, float spd, float ph0) {
            AmbientNpc npc{};
            npc.rigIdx = rIdx;
            npc.startPos = a;
            npc.endPos = b;
            npc.pos = a;
            Vec3 d = b - a;
            npc.yaw = atan2f(-d.x, -d.z);
            npc.speed = spd;
            npc.anim.phase = ph0;
            npc.anim.walkW = 1.0f;
            npcs.push_back(npc);
        };
        if (!getenv("E360_NO_NPCS")) {
            // Patio / Ocean Promenade sidewalks
            addNpc(0, {-1114.2f, 3.0f, -96.5f}, {-1114.2f, 3.0f, -118.0f}, 1.32f, 0.4f);
            addNpc(1, {-1122.4f, 3.0f, -112.0f}, {-1122.4f, 3.0f, -92.0f}, 1.42f, 2.1f);
            // Washington Beach Street sidewalks
            addNpc(2, {-1079.5f, 3.0f, -52.2f}, {-1098.0f, 3.0f, -52.2f}, 1.38f, 1.1f);
            addNpc(3, {-1094.0f, 3.0f, -41.6f}, {-1076.0f, 3.0f, -41.6f}, 1.48f, 3.7f);
            addNpc(4, {-1064.5f, 3.0f, -60.0f}, {-1064.5f, 3.0f, -22.0f}, 1.30f, 4.9f);
            // Vice Port Block sidewalks
            addNpc(5, {-1396.5f, 4.0f, -376.0f}, {-1382.0f, 4.0f, -364.0f}, 1.36f, 0.8f);
            addNpc(0, {-1410.0f, 4.0f, -370.0f}, {-1394.0f, 4.0f, -356.0f}, 1.44f, 2.6f);
            addNpc(3, {-1065.0f, 3.0f, -10.0f},  {-1065.0f, 3.0f, +38.0f},  1.40f, 1.9f);
        }

        loadProxyPalette();

        std::vector<int16_t> pcm(48000 / 6);
        for (size_t n = 0; n < pcm.size(); n++) {
            float t = float(n) / 48000.0f, env = 1.0f - float(n) / float(pcm.size());
            pcm[n] = int16_t(sinf(2 * kPi * (330 + 660 * t) * t) * env * 9000);
        }
        jumpSound = makeSound(pcm.data(), pcm.size(), 1, 48000);
        // M52: authentic RAGE9 ADAT Opus audio extracted from audio.rpf (zero synthesized ambience)
        ambSound = loadWav("audio/leonida_amb_0.wav");
        missionSound = loadWav("audio/leonida_amb_1.wav");
        if (ambSound) {
            play(ambSound, 0.35f, 1.0f);
            ambTimer = 18.2f;
        }
        // M52: authentic story000_script.rpf[0] mission locations across Leonida
        {
            std::vector<uint8_t> mb;
            if (readFile("story_missions.txt", mb) && !mb.empty()) {
                mb.push_back(0);
                const char* cur = reinterpret_cast<const char*>(mb.data());
                while (*cur) {
                    const char* nl = strchr(cur, '\n');
                    if (*cur != '#' && *cur != '\r' && *cur != '\n') {
                        StoryMarker sm{};
                        if (sscanf(cur, "%f %f %f %u", &sm.x, &sm.y, &sm.z, &sm.idx) == 4) {
                            storyMarkers.push_back(sm);
                        }
                    }
                    if (!nl) break;
                    cur = nl + 1;
                }
                log("leonida: loaded %u authentic story000 mission markers", unsigned(storyMarkers.size()));
            }
        }

        if (const char* sp = getenv("E360_SPAWN")) {
            float sx = pos.x, sz = pos.z, syaw = camYaw, spitch = camPitch;
            if (sscanf(sp, "%f,%f,%f,%f", &sx, &sz, &syaw, &spitch) >= 3) {
                pos.x = sx, pos.z = sz, camYaw = syaw, camPitch = spitch;
                yaw = syaw;
            }
        }
        if (const char* fy = getenv("E360_CHAR_YAW")) {
            sscanf(fy, "%f", &yaw);
        }
        if (const char* cm = getenv("E360_CAM")) {
            sscanf(cm, "%f,%f", &camDistOverride, &camTargetYOverride);
        }
        if (const char* wk = getenv("E360_WALK")) {
            float wx = 0.0f, wz = 0.0f, wspd = 60.0f;
            if (sscanf(wk, "%f,%f,%f", &wx, &wz, &wspd) >= 2) {
                Vec3 wd{wx, 0.0f, wz};
                if (length(wd) > 1e-4f) {
                    autoWalkVel = normalize(wd) * wspd;
                    hasAutoWalk = true;
                    animPhase = 0.9f;
                    playerAnim.phase = 0.9f;
                }
            }
        }
        if (const char* dr = getenv("E360_DRIVE")) {
            if (dr[0] == '1') autoDriveReq = true;
        }
        tileX = int(floorf(pos.x / kTileSize));
        tileZ = int(floorf(pos.z / kTileSize));
        rebuildWindow(tileX, tileZ);
        pos.y = groundAt(pos.x, pos.z) + kPlayerHalfH;
        groundParkedVehicles();
        for (AmbientNpc& npc : npcs) npc.pos.y = groundAt(npc.pos.x, npc.pos.z);
        if (autoDriveReq && !vehicles.empty() && vehicles[0].model) {
            vehicles[0].pos = {pos.x, groundAt(pos.x, pos.z), pos.z};
            activeVehicle = 0;
        }
        log("leonida ready: tiles=%d (missing %d), resident=%u, meshes=%u, textures=%u",
            tilesLoaded, tilesMissing, unsigned(resident.size()), meshesLoaded, texturesLoaded);
        return true;
    }

    void update(float dt) override {
        const Pad& p = pad(0);
        if (p.hit(Back)) quit();
        if (p.hit(X)) hudMode = (hudMode + 1) % 3;
        if (p.hit(LB) && activeVehicle < 0) activeChar = 1 - activeChar;
        if (ambSound) {
            ambTimer -= dt;
            if (ambTimer <= 0.0f) {
                play(ambSound, 0.35f, 1.0f);
                ambTimer = 18.2f;
            }
        }
        if (!storyMarkers.empty()) {
            const StoryMarker& sm = storyMarkers[activeStoryIdx];
            const float dx = pos.x - sm.x, dz = pos.z - sm.z;
            if (dx * dx + dz * dz < 18.0f * 18.0f) {
                if (missionSound) play(missionSound, 0.55f, 1.0f);
                activeStoryIdx = (activeStoryIdx + 1) % storyMarkers.size();
                log("leonida: reached authentic story000 marker #%u -> next #%u (%.1f, %.1f)",
                    sm.idx, storyMarkers[activeStoryIdx].idx,
                    storyMarkers[activeStoryIdx].x, storyMarkers[activeStoryIdx].z);
            }
        }
        if (p.hit(Y)) toggleVehicle();

        camYaw += p.rx * 2.5f * dt;
        camPitch = clampf(camPitch - p.ry * 1.5f * dt, -0.45f, 1.35f);
        idleTime += dt;

        if (activeVehicle >= 0) {
            ParkedVehicle& v = vehicles[size_t(activeVehicle)];
            float throttle = p.rt - p.lt;
            if (fabsf(throttle) < 0.05f && fabsf(p.ly) > 0.05f) throttle = p.ly;
            float steerIn = p.lx;
            if (hasAutoWalk && fabsf(throttle) < 0.05f) {
                v.yaw = atan2f(-autoWalkVel.x, -autoWalkVel.z);
                v.speed = length(autoWalkVel);
                camYaw = lerpf(camYaw, v.yaw, clampf(dt * 4.0f, 0.0f, 1.0f));
            } else {
                const float accel = (throttle >= 0.0f) ? 24.0f : 32.0f;
                v.speed += throttle * accel * dt;
                const float drag = p.held(RB) ? 4.5f : 1.15f;
                v.speed -= v.speed * fminf(1.0f, drag * dt);
                v.speed = clampf(v.speed, -14.0f, 38.0f);
                if (fabsf(v.speed) > 0.35f) {
                    const float turnSign = (v.speed >= 0.0f) ? 1.0f : -1.0f;
                    const float speedFactor = clampf(fabsf(v.speed) / 9.0f, 0.25f, 1.0f);
                    v.yaw += steerIn * 1.95f * speedFactor * turnSign * dt;
                    if (fabsf(p.rx) < 0.05f)
                        camYaw = lerpf(camYaw, v.yaw, clampf(dt * 2.4f, 0.0f, 1.0f));
                }
            }
            v.steer = lerpf(v.steer, steerIn, clampf(dt * 8.0f, 0.0f, 1.0f));
            Vec3 vFwd{-sinf(v.yaw), 0.0f, -cosf(v.yaw)};
            Vec3 nextP = v.pos + vFwd * (v.speed * dt);
            nextP.y = v.pos.y + 0.8f;
            float gFloor = collideRadius(nextP, 1.15f, 0.8f);
            v.pos = {nextP.x, gFloor, nextP.z};
            pos = {v.pos.x, v.pos.y + kPlayerHalfH, v.pos.z};
            yaw = v.yaw;
            moveSpeed = fabsf(v.speed);
            isGrounded = true;
        } else {
            Vec3 prevPos = pos;
            Vec3 fwd{-sinf(camYaw), 0, -cosf(camYaw)}, right{-fwd.z, 0, fwd.x};
            Vec3 move = fwd * p.ly + right * p.lx;
            float speed = p.held(RB) ? 14.0f : 5.4f;
            if (hasAutoWalk && length(move) <= 0.05f) {
                pos += autoWalkVel * dt;
                yaw = atan2f(-autoWalkVel.x, -autoWalkVel.z);
            } else {
                pos += move * (speed * dt);
                if (length(move) > 0.1f) yaw = atan2f(-move.x, -move.z);
            }
            const float floorY = collideRadius(pos, kPlayerRadius, kPlayerHalfH) + kPlayerHalfH;
            isGrounded = pos.y <= floorY + 0.05f;
            if (isGrounded && p.hit(A)) {
                vel.y = 7.0f;
                isGrounded = false;
                play(jumpSound, 0.8f, 1.0f);
                rumble(0, 0.4f, 0.2f);
                rumbleLeft = 0.15f;
            }
            vel.y -= 18.0f * dt;
            pos.y += vel.y * dt;
            if (pos.y < floorY) pos.y = floorY, vel.y = 0, isGrounded = true;

            if (dt > 1e-4f) {
                float dx = pos.x - prevPos.x, dz = pos.z - prevPos.z;
                moveSpeed = sqrtf(dx * dx + dz * dz) / dt;
            }
            if (moveSpeed > 0.25f) animPhase += fminf(moveSpeed, 16.0f) * dt * 0.72f;
            stepCharAnim(playerAnim, moveSpeed, isGrounded, dt);
        }

        // Step ambient sidewalk NPCs
        for (AmbientNpc& npc : npcs) {
            Vec3 goal = (npc.dirSign > 0.0f) ? npc.endPos : npc.startPos;
            Vec3 toGoal{goal.x - npc.pos.x, 0.0f, goal.z - npc.pos.z};
            float dist = length(toGoal);
            if (dist < 0.6f) {
                npc.dirSign = -npc.dirSign;
                goal = (npc.dirSign > 0.0f) ? npc.endPos : npc.startPos;
                toGoal = {goal.x - npc.pos.x, 0.0f, goal.z - npc.pos.z};
                dist = fmaxf(length(toGoal), 0.001f);
            }
            Vec3 dir = toGoal * (1.0f / dist);
            npc.yaw = atan2f(-dir.x, -dir.z);
            npc.pos.x += dir.x * npc.speed * dt;
            npc.pos.z += dir.z * npc.speed * dt;
            npc.pos.y = groundAt(npc.pos.x, npc.pos.z);
            stepCharAnim(npc.anim, npc.speed, true, dt);
        }

        if (rumbleLeft > 0 && (rumbleLeft -= dt) <= 0) rumble(0, 0, 0);

        const float gridOrigin = -float(kTileBias) * kTileSize;
        tileX = stableWorldTile(pos.x, gridOrigin, kTileSize, 2 * kTileBias, tileX + kTileBias) - kTileBias;
        tileZ = stableWorldTile(pos.z, gridOrigin, kTileSize, 2 * kTileBias, tileZ + kTileBias) - kTileBias;
        if (tileX != windowX || tileZ != windowZ) {
            rebuildWindow(tileX, tileZ);
            groundParkedVehicles();
        } else {
            const float scOrigin = -float(2 * kTileBias) * kTexCellSize;
            int scx = stableWorldTile(pos.x, scOrigin, kTexCellSize, 4 * kTileBias, nearCellX + 2 * kTileBias) - 2 * kTileBias;
            int scz = stableWorldTile(pos.z, scOrigin, kTexCellSize, 4 * kTileBias, nearCellZ + 2 * kTileBias) - 2 * kTileBias;
            if (scx != nearCellX || scz != nearCellZ) {
                rebuildNearCells(scx, scz);
                groundParkedVehicles();
            }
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
        statTotalGpuDraws++;
    }

    void drawSmoothSkyDome(Vec3 eye, Vec3 camTarget, Vec3 sunDir) {
        IDirect3DDevice9* d = device();
        Vec3 fwd = normalize(camTarget - eye);
        Vec3 right = normalize(cross({0, 1, 0}, fwd));
        Vec3 up = cross(fwd, right);
        const float tanHalfFov = tanf(30.0f * kPi / 180.0f);
        const float aspect = float(width()) / float(height());
        Vec4 bx{right.x * tanHalfFov * aspect, right.y * tanHalfFov * aspect, right.z * tanHalfFov * aspect, 0.0f};
        Vec4 by{up.x * tanHalfFov, up.y * tanHalfFov, up.z * tanHalfFov, 0.0f};
        Vec4 bz{fwd.x, fwd.y, fwd.z, 0.0f};
        Vec4 lDir{sunDir.x, sunDir.y, sunDir.z, 0.0f};
        Vec4 lCol{2.25f, 1.82f, 1.26f, 1.0f};
        Vec4 sZen{0.11f, 0.36f, 0.78f, 1.0f};
        Vec4 sHor{0.66f, 0.81f, 0.94f, 1.0f};

        d->SetRenderState(D3DRS_ZENABLE, FALSE);
        d->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
        d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
        d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        d->SetVertexDeclaration(fsDecl);
        d->SetVertexShader(skyVs);
        d->SetPixelShader(skyPs);
        setVertexConstants(0, &bx.x, 1);
        setVertexConstants(1, &by.x, 1);
        setVertexConstants(2, &bz.x, 1);
        setPixelConstants(0, &lDir.x, 1);
        setPixelConstants(1, &lCol.x, 1);
        setPixelConstants(2, &sZen.x, 1);
        setPixelConstants(3, &sHor.x, 1);
        d->SetStreamSource(0, fsQuad.vb, 0, sizeof(Vertex));
        d->SetIndices(fsQuad.ib);
        d->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, fsQuad.vertices, 0, fsQuad.triangles);
        statTotalGpuDraws++;
    }

    void drawOceanWater(Vec3 eye, Vec3 sunDir, const Mat4& viewProj) {
        if (!oceanQuad.vb) return;
        IDirect3DDevice9* d = device();
        const float wx = floorf(eye.x / 50.0f) * 50.0f;
        const float wz = floorf(eye.z / 50.0f) * 50.0f;
        d->SetRenderState(D3DRS_ZENABLE, TRUE);
        d->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
        d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
        d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
        d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
        d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        Vec4 lDir{sunDir.x, sunDir.y, sunDir.z, 0.90f};
        Vec4 lCol{2.25f, 1.82f, 1.26f, 1.0f};
        Vec4 lAmb{0.18f, 0.27f, 0.44f, 0.65f};
        Vec4 tint{1.0f, 1.0f, 1.0f, 0.96f};
        Vec4 eyeFog{eye.x, eye.y, eye.z, 0.00038f};
        Vec4 fogHorizon{0.52f, 0.76f, 0.96f, 320.0f};
        Vec4 waterP{0.0f, -1.0f, float(frameIndex()) * 0.03f, 0.0f};
        setPixelConstants(0, &lDir.x, 1);
        setPixelConstants(1, &lCol.x, 1);
        setPixelConstants(2, &lAmb.x, 1);
        setPixelConstants(3, &tint.x, 1);
        setPixelConstants(4, &eyeFog.x, 1);
        setPixelConstants(5, &fogHorizon.x, 1);
        setPixelConstants(12, &waterP.x, 1);
        if (waterPs) {
            Mat4 world = translation({wx, -0.25f, wz});
            Mat4 wvp = world * viewProj;
            d->SetVertexDeclaration(decl);
            d->SetVertexShader(vs);
            d->SetPixelShader(waterPs);
            setVertexConstants(0, wvp.m, 4);
            setVertexConstants(4, world.m, 4);
            d->SetStreamSource(0, oceanQuad.vb, 0, sizeof(Vertex));
            d->SetIndices(oceanQuad.ib);
            d->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, oceanQuad.vertices, 0, oceanQuad.triangles);
            statTotalGpuDraws++;
        } else if (oceanTex) {
            drawMesh(oceanQuad, translation({wx, -0.25f, wz}), viewProj, oceanTex, tint);
        }
        d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
        d->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
        d->SetRenderState(D3DRS_CULLMODE, D3DCULL_CCW);
    }

    void drawContactShadow(Vec3 groundPos, float yawAng, float sx, float sz, float alpha, const Mat4& viewProj) {
        if (!blobShadow || alpha <= 0.01f) return;
        IDirect3DDevice9* d = device();
        d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
        d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
        d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
        d->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
        d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        Vec4 zeroP{0, 0, 0, 0};
        setPixelConstants(12, &zeroP.x, 1);
        Mat4 shWorld = scaling({sx, 1.0f, sz}) * rotationY(yawAng) * translation(groundPos);
        drawMesh(shadowQuad, shWorld, viewProj, blobShadow, {0.0f, 0.0f, 0.0f, alpha});
        d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
        d->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
        d->SetRenderState(D3DRS_CULLMODE, D3DCULL_CCW);
    }

    void drawGlossModel(const Model* m, const Mat4& world, const Mat4& viewProj,
                        Vec3 sunDir, Vec3 eye, float clearcoat, float specBoost, Vec4 charParams = {0, 0, 0, 0}) {
        if (!m || !m->vertices || !m->indices || m->parts.empty()) return;
        IDirect3DDevice9* d = device();
        d->SetVertexDeclaration(modelVertexDeclaration());
        d->SetVertexShader(vs);
        d->SetPixelShader(ps);
        d->SetRenderState(D3DRS_ZENABLE, TRUE);
        d->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
        d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
        d->SetRenderState(D3DRS_CULLMODE, D3DCULL_CCW);

        Mat4 wvp = world * viewProj;
        setVertexConstants(0, wvp.m, 4);
        setVertexConstants(4, world.m, 4);

        Vec4 lDir{sunDir.x, sunDir.y, sunDir.z, specBoost};
        Vec4 lCol{2.25f, 1.82f, 1.26f, 1.0f};
        Vec4 lAmb{0.18f, 0.27f, 0.44f, clearcoat};
        Vec4 ePos{eye.x, eye.y, eye.z, 0.0f};
        Vec4 cpUse = charParams;
        cpUse.w = shadowRT ? 1.0f : 0.0f;
        setPixelConstants(0, &lDir.x, 1);
        setPixelConstants(1, &lCol.x, 1);
        setPixelConstants(2, &lAmb.x, 1);
        setPixelConstants(4, &ePos.x, 1);
        setPixelConstants(12, &cpUse.x, 1);

        static IDirect3DTexture9* sVehGlass = nullptr;
        static IDirect3DTexture9* sVehTyre  = nullptr;
        static IDirect3DTexture9* sVehRim   = nullptr;
        static bool sVehTexInit = false;
        if (!sVehTexInit && clearcoat > 0.35f) {
            sVehTexInit = true;
            sVehGlass = loadTexture("models/vehicles/glass_dark.dds");
            sVehTyre  = loadTexture("models/vehicles/rubber_tyre.dds");
            sVehRim   = loadTexture("models/vehicles/alloy_rim.dds");
        }
        d->SetStreamSource(0, m->vertices, 0, sizeof(ModelVertex));
        d->SetIndices(m->indices);
        bool hasGlass = false;
        for (size_t pi = 0; pi < m->parts.size(); ++pi) {
            const ModelPart& pt = m->parts[pi];
            if (pt.indexCount < 3) continue;
            if (clearcoat > 0.35f && sVehGlass && pt.texture == sVehGlass) { hasGlass = true; continue; }
            Vec4 ld = lDir, la = lAmb;
            if (clearcoat > 0.35f && sVehTyre && pt.texture == sVehTyre) {
                ld.w = 0.08f; la.w = 0.05f;  // Matte vulcanized rubber tire
            } else if (clearcoat > 0.35f && sVehRim && pt.texture == sVehRim) {
                ld.w = 0.62f; la.w = 0.38f;  // Brushed metallic alloy rim
            }
            setPixelConstants(0, &ld.x, 1);
            setPixelConstants(2, &la.x, 1);
            Vec4 tint{pt.color.x, pt.color.y, pt.color.z, 1.0f};
            setPixelConstants(3, &tint.x, 1);
            d->SetTexture(0, pt.texture ? pt.texture : white);
            d->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, m->vertexCount, pt.firstIndex, pt.indexCount / 3);
            statTotalGpuDraws++;
        }
        if (hasGlass) {
            // Pass 2: True alpha-blended dark smoked automotive glass (reveals interior seats/cockpit!)
            d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
            d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
            d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
            d->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
            d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
            Vec4 ldG = lDir; ldG.w = 0.48f;
            Vec4 laG = lAmb; laG.w = 0.40f;
            setPixelConstants(0, &ldG.x, 1);
            setPixelConstants(2, &laG.x, 1);
            for (size_t pi = 0; pi < m->parts.size(); ++pi) {
                const ModelPart& pt = m->parts[pi];
                if (pt.indexCount < 3 || pt.texture != sVehGlass) continue;
                Vec4 tint{pt.color.x, pt.color.y, pt.color.z, 0.62f};
                setPixelConstants(3, &tint.x, 1);
                d->SetTexture(0, pt.texture);
                d->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, m->vertexCount, pt.firstIndex, pt.indexCount / 3);
                statTotalGpuDraws++;
            }
            d->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
            d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
            d->SetRenderState(D3DRS_CULLMODE, D3DCULL_CCW);
        }
    }

    void drawSkinnedRig(SkinnedRig& rig, const CharAnimState& anim, Vec3 footOrigin, float charYaw,
                        Vec3 sunDir, Vec3 eye, const Mat4& viewProj) {
        if (!rig.valid()) return;
        skinCharacterToVB(rig, anim);
        const float gFloor = groundAt(footOrigin.x, footOrigin.z);
        const float hAbove = fmaxf(0.0f, footOrigin.y - gFloor);
        const float shAlpha = clampf(0.32f * expf(-hAbove * 1.1f), 0.0f, 0.32f);
        drawContactShadow({footOrigin.x, gFloor, footOrigin.z}, charYaw, 0.82f, 0.82f, shAlpha, viewProj);

        IDirect3DDevice9* d = device();
        d->SetVertexDeclaration(modelVertexDeclaration());
        d->SetVertexShader(vs);
        d->SetPixelShader(ps);
        d->SetRenderState(D3DRS_ZENABLE, TRUE);
        d->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
        d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
        d->SetRenderState(D3DRS_CULLMODE, D3DCULL_CCW);

        Mat4 world = rotationY(charYaw) * translation(footOrigin);
        Mat4 wvp = world * viewProj;
        setVertexConstants(0, wvp.m, 4);
        setVertexConstants(4, world.m, 4);

        Vec4 lCol{2.25f, 1.82f, 1.26f, 1.0f};
        Vec4 ePos{eye.x, eye.y, eye.z, 0.0f};
        Vec4 tint{1.0f, 1.0f, 1.0f, 1.0f};
        setPixelConstants(1, &lCol.x, 1);
        setPixelConstants(3, &tint.x, 1);
        setPixelConstants(4, &ePos.x, 1);

        d->SetStreamSource(0, rig.dynVb, 0, sizeof(ModelVertex));
        d->SetIndices(rig.ib);
        const unsigned nVerts = unsigned(rig.srcVerts.size());

        for (size_t pi = 0; pi < rig.parts.size(); ++pi) {
            const SkinnedPart& sp = rig.parts[pi];
            if (sp.idxCount < 3) continue;
            // Per-material character response: subsurface warm skin wrap (1), natural hair/eye sheen (2), matte cloth/denim (0)
            Vec4 lDir{sunDir.x, sunDir.y, sunDir.z, (sp.matKind == 2) ? 0.12f : ((sp.matKind == 1) ? 0.07f : 0.09f)};
            Vec4 lAmb{0.20f, 0.29f, 0.44f, (sp.matKind == 2) ? 0.04f : 0.02f};
            const float shFlag = shadowRT ? 1.0f : 0.0f;
            Vec4 cPar = (sp.matKind == 1) ? Vec4{0.42f, 0.10f, 0.05f, shFlag}
                      : ((sp.matKind == 2) ? Vec4{0.10f, 0.12f, 0.16f, shFlag}
                                           : Vec4{0.10f, 0.09f, 0.08f, shFlag});
            setPixelConstants(0, &lDir.x, 1);
            setPixelConstants(2, &lAmb.x, 1);
            setPixelConstants(12, &cPar.x, 1);
            d->SetTexture(0, sp.tex ? sp.tex : white);
            d->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, nVerts, sp.firstIdx, sp.idxCount / 3);
            statTotalGpuDraws++;
        }
    }

    void drawCharacter(int charIdx, Vec3 footOrigin, float charYaw,
                       Vec3 sunDir, Vec3 eye, const Mat4& viewProj) {
        if (skinnedChars[charIdx].valid()) {
            drawSkinnedRig(skinnedChars[charIdx], playerAnim, footOrigin, charYaw, sunDir, eye, viewProj);
            return;
        }
        const CharRig& rig = chars[charIdx];
        if (rig.full) {
            Vec3 origin = footOrigin;
            origin.y -= rig.full->boundsMin.y;
            drawGlossModel(rig.full, rotationY(charYaw) * translation(origin), viewProj, sunDir, eye, 0.06f, 0.15f);
        }
    }

    void drawVehicles(Vec3 sunDir, Vec3 eye, const Mat4& viewProj) {
        for (size_t i = 0; i < vehicles.size(); ++i) {
            const ParkedVehicle& v = vehicles[i];
            if (!v.model) continue;
            if (length(v.pos - eye) > 340.0f) continue;
            Vec3 fwd{-sinf(v.yaw), 0.0f, -cosf(v.yaw)};
            float hFront = groundAt(v.pos.x + fwd.x * 1.6f, v.pos.z + fwd.z * 1.6f);
            float hRear = groundAt(v.pos.x - fwd.x * 1.6f, v.pos.z - fwd.z * 1.6f);
            float slopePitch = atan2f(hFront - hRear, 3.2f);
            float roll = clampf(-v.steer * (v.speed / 28.0f) * 0.08f, -0.09f, 0.09f);
            // Plant rubber tyre patch 1.5 cm onto asphalt + subtle ambient contact AO underneath chassis
            Vec3 plantedPos{v.pos.x, (hFront + hRear) * 0.5f - 0.015f, v.pos.z};
            drawContactShadow({plantedPos.x, plantedPos.y + 0.015f, plantedPos.z}, v.yaw, 2.25f, 4.85f, 0.42f, viewProj);
            Mat4 vWorld = rotationZ(roll) * rotationX(slopePitch) * rotationY(v.yaw) * translation(plantedPos);
            drawGlossModel(v.model, vWorld, viewProj, sunDir, eye, 0.62f, 0.88f, {0.0f, 0.0f, 0.08f, 0.0f});
        }
    }

    static void buildShadowCascadeMatrix(Vec3 focus, Vec3 sunDir, float halfExtent, float zSpan,
                                         Mat4& outLightVP, Vec4 outRows[3]) {
        Mat4 lView = lookAtLH(focus + sunDir * (zSpan * 0.5f), focus, {0, 1, 0});
        // Snap orthographic origin to shadow texels (640x720 per cascade) to eliminate camera-motion shimmer!
        const float stepX = (2.0f * halfExtent) / 640.0f;
        const float stepY = (2.0f * halfExtent) / 720.0f;
        lView.m[12] = floorf(lView.m[12] / stepX + 0.5f) * stepX;
        lView.m[13] = floorf(lView.m[13] / stepY + 0.5f) * stepY;
        outLightVP = lView * orthoBoxLH(halfExtent, halfExtent, 1.0f, zSpan);

        // Convert row-vector clip (x_c, y_c, z_c) -> (u = 0.5*x_c + 0.5, v = -0.5*y_c + 0.5, z = z_c)
        const float* m = outLightVP.m;
        outRows[0] = {m[0] * 0.5f,  m[4] * 0.5f,  m[8] * 0.5f,  m[12] * 0.5f + 0.5f};
        outRows[1] = {-m[1] * 0.5f, -m[5] * 0.5f, -m[9] * 0.5f, -m[13] * 0.5f + 0.5f};
        outRows[2] = {m[2],         m[6],         m[10],        m[14]};
        // Flag w > 0 on row 2? Wait: row 2.w IS m[14]! So pass enable flag via ShNear2 check? Wait: dot(float4(wp,1), ShNear2) uses ShNear2.w!
    }

    void renderShadowPass(Vec3 focus, Vec3 eye, Vec3 sunDir, Vec4 nearRows[3], Vec4 farRows[3]) {
        statShadowDraws = 0;
        statShadowTrisDrawn = 0;
        if (!shadowRT || !shadowSurf) return;
        IDirect3DDevice9* d = device();

        Mat4 nearVP, farVP;
        buildShadowCascadeMatrix(focus, sunDir, 13.0f, 160.0f, nearVP, nearRows);
        Vec3 fwdXZ{focus.x - eye.x, 0.0f, focus.z - eye.z};
        const float fwdLen = sqrtf(fwdXZ.x * fwdXZ.x + fwdXZ.z * fwdXZ.z);
        if (fwdLen > 0.01f) { fwdXZ.x /= fwdLen; fwdXZ.z /= fwdLen; }
        else { fwdXZ = {0.0f, 0.0f, 1.0f}; }
        Vec3 farFocus{focus.x + fwdXZ.x * 38.0f, focus.y, focus.z + fwdXZ.z * 38.0f};
        buildShadowCascadeMatrix(farFocus, sunDir, 118.0f, 320.0f, farVP, farRows);

        d->SetTexture(1, nullptr);
        d->SetRenderTarget(0, shadowSurf);
        d->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFFFFFFFFu, 1.0f, 0);
        d->SetRenderState(D3DRS_ZENABLE, TRUE);
        d->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
        d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);

        // Light-space box test (row-vector ortho matrix: clip = [p 1] * M, w = 1).
        auto outsideCascade = [](const Mat4& lvp, const CellBatch& b) {
            const float* m = lvp.m;
            const float cx = b.center.x * m[0] + b.center.y * m[4] + b.center.z * m[8] + m[12];
            const float ex = fabsf(m[0]) * b.halfExt.x + fabsf(m[4]) * b.halfExt.y + fabsf(m[8]) * b.halfExt.z;
            const float cy = b.center.x * m[1] + b.center.y * m[5] + b.center.z * m[9] + m[13];
            const float ey = fabsf(m[1]) * b.halfExt.x + fabsf(m[5]) * b.halfExt.y + fabsf(m[9]) * b.halfExt.z;
            return cx - ex > 1.0f || cx + ex < -1.0f || cy - ey > 1.0f || cy + ey < -1.0f;
        };

        auto drawCascadeBatches = [&](const Mat4& lvp, DWORD vpX, float maxDist, float minRadius, unsigned budget) {
            D3DVIEWPORT9 vp{vpX, 0, 640, 720, 0.0f, 1.0f};
            d->SetViewport(&vp);
            d->SetVertexDeclaration(batchDecl);
            d->SetVertexShader(shadowBatchVs);
            d->SetPixelShader(shadowBatchPs);
            d->SetRenderState(D3DRS_CULLMODE, D3DCULL_CCW);
            setVertexConstants(0, lvp.m, 4);
            const bool mergedOpaque = !shadowBatches.empty();
            for (const CellBatch& b : shadowBatches) {
                if (outsideCascade(lvp, b)) continue;
                statShadowTrisDrawn += b.triangles;
                float boxConsts[8] = {b.centerScale.x, b.centerScale.y, b.centerScale.z, b.centerScale.w,
                                      b.halfExt.x, b.halfExt.y, b.halfExt.z, b.halfExt.w};
                setVertexConstants(4, boxConsts, 2);
                d->SetStreamSource(0, b.vb, 0, sizeof(CompactVertex));
                d->SetIndices(b.ib);
                d->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, b.vertices, 0, b.triangles);
                statShadowDraws++;
                statTotalGpuDraws++;
            }
            bool boundCut = false;
            unsigned used = 0;
            for (size_t bi = 0; bi < batches.size() && used < budget; ++bi) {
                const CellBatch& b = batches[bi];
                if (b.isGround || b.isSkyline || b.blended || b.lodMode == kBatchFarBox) continue;
                if (mergedOpaque && !b.cutout) continue;  // opaque parts already drawn from shadowBatches
                if (outsideCascade(lvp, b)) continue;
                if (b.radius < minRadius) continue;
                float dFocus = length(b.center - focus) - b.radius;
                if (dFocus > maxDist) continue;
                if (b.cutout != boundCut) {
                    boundCut = b.cutout;
                    d->SetPixelShader(boundCut ? shadowCutoutPs : shadowBatchPs);
                    d->SetRenderState(D3DRS_CULLMODE, boundCut ? D3DCULL_NONE : D3DCULL_CCW);
                }
                if (boundCut) d->SetTexture(0, b.tex ? b.tex : white);
                float boxConsts[8] = {b.centerScale.x, b.centerScale.y, b.centerScale.z, b.centerScale.w,
                                      b.halfExt.x, b.halfExt.y, b.halfExt.z, b.halfExt.w};
                setVertexConstants(4, boxConsts, 2);
                d->SetStreamSource(0, b.vb, 0, sizeof(CompactVertex));
                d->SetIndices(b.ib);
                d->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, b.vertices, 0, b.triangles);
                used++;
                statShadowDraws++;
                statTotalGpuDraws++;
            }
            if (boundCut) d->SetRenderState(D3DRS_CULLMODE, D3DCULL_CCW);
        };

        // Cascade 0 (left 640x720): ultra-crisp near world (+/- 12.5 m = 3.6 cm/texel!) + vehicles + skinned player & nearby NPCs!
        drawCascadeBatches(nearVP, 0, 17.5f, 0.30f, kShadowNearBudget);
        {
            d->SetVertexDeclaration(modelVertexDeclaration());
            d->SetVertexShader(shadowLitVs);
            d->SetPixelShader(shadowBatchPs);
            d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);

            for (size_t vi = 0; vi < vehicles.size(); ++vi) {
                const ParkedVehicle& v = vehicles[vi];
                if (!v.model || length(v.pos - focus) > 28.0f) continue;
                Vec3 fwd{-sinf(v.yaw), 0.0f, -cosf(v.yaw)};
                float hF = groundAt(v.pos.x + fwd.x * 1.6f, v.pos.z + fwd.z * 1.6f);
                float hR = groundAt(v.pos.x - fwd.x * 1.6f, v.pos.z - fwd.z * 1.6f);
                Mat4 vw = rotationX(atan2f(hF - hR, 3.2f)) * rotationY(v.yaw) *
                          translation({v.pos.x, (hF + hR) * 0.5f - 0.015f, v.pos.z});
                Mat4 wlvp = vw * nearVP;
                setVertexConstants(0, wlvp.m, 4);
                d->SetStreamSource(0, v.model->vertices, 0, sizeof(ModelVertex));
                d->SetIndices(v.model->indices);
                for (const ModelPart& pt : v.model->parts) {
                    if (pt.indexCount < 3) continue;
                    d->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, v.model->vertexCount, pt.firstIndex, pt.indexCount / 3);
                    statShadowDraws++;
                    statTotalGpuDraws++;
                }
            }

            auto castSkinnedShadow = [&](SkinnedRig& rig, const CharAnimState& anim, Vec3 footOrigin, float cYaw) {
                if (!rig.valid() || length(footOrigin - focus) > 25.0f) return;
                skinCharacterToVB(rig, anim);
                Mat4 cw = rotationY(cYaw) * translation(footOrigin) * nearVP;
                setVertexConstants(0, cw.m, 4);
                d->SetStreamSource(0, rig.dynVb, 0, sizeof(ModelVertex));
                d->SetIndices(rig.ib);
                const unsigned nv = unsigned(rig.srcVerts.size());
                for (const SkinnedPart& sp : rig.parts) {
                    if (sp.idxCount < 3) continue;
                    d->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, nv, sp.firstIdx, sp.idxCount / 3);
                    statShadowDraws++;
                    statTotalGpuDraws++;
                }
            };
            if (activeVehicle < 0) {
                castSkinnedShadow(skinnedChars[activeChar], playerAnim, {pos.x, pos.y - kPlayerHalfH, pos.z}, yaw);
            }
            for (const AmbientNpc& npc : npcs) {
                if (length(npc.pos - eye) <= 45.0f)
                    castSkinnedShadow(npcRigs[npc.rigIdx], npc.anim, npc.pos, npc.yaw);
            }
            d->SetRenderState(D3DRS_CULLMODE, D3DCULL_CCW);
        }

        // Cascade 1 (right 640x720): wide mid/far architectural & skyline shadows (+/- 118 m, forward-shifted)
        drawCascadeBatches(farVP, 640, 170.0f, 2.5f, kShadowFarBudget);
    }

    void render() override {
        IDirect3DDevice9* d = device();
        statTotalGpuDraws = 0;

        IDirect3DSurface9* backSurf = nullptr;
        d->GetRenderTarget(0, &backSurf);

        const float baseCamDist = (camDistOverride > 0.05f) ? camDistOverride : ((activeVehicle >= 0) ? 6.8f : 5.2f);
        const float baseTargetY = (camTargetYOverride > 0.01f) ? camTargetYOverride : ((activeVehicle >= 0) ? 1.05f : 1.38f);
        Vec3 camTarget{pos.x, (pos.y - kPlayerHalfH) + baseTargetY, pos.z};
        Vec3 desiredEye = camTarget + Vec3{sinf(camYaw) * cosf(camPitch), sinf(camPitch), cosf(camYaw) * cosf(camPitch)} * baseCamDist;
        Vec3 eye = (camDistOverride > 0.05f) ? desiredEye : clipCamera(camTarget, desiredEye);
        static bool cameraTraced = false;
        if (getenv("E360_TRACE_CAMERA") && !cameraTraced) {
            cameraTraced = true;
            log("leonida: camera eye %.6f %.6f %.6f target %.6f %.6f %.6f", eye.x, eye.y, eye.z, camTarget.x, camTarget.y, camTarget.z);
        }
        Mat4 view = lookAtLH(eye, camTarget, {0, 1, 0});
        Mat4 proj = perspectiveLH(60 * kPi / 180, float(width()) / float(height()), 0.18f, kFarPlane);
        Mat4 viewProj = view * proj;

        Vec3 sunDir = normalize({0.78f, 0.41f, -0.47f});
        Vec4 nearRows[3] = {{0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}};
        Vec4 farRows[3]  = {{0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}};
        renderShadowPass(camTarget, eye, sunDir, nearRows, farRows);

        // Render sky + 3D world into sceneRT (for FXAA resolve) or directly into backSurf as fallback
        d->SetRenderTarget(0, sceneSurf ? sceneSurf : backSurf);
        D3DVIEWPORT9 fullVp{0, 0, DWORD(width()), DWORD(height()), 0.0f, 1.0f};
        d->SetViewport(&fullVp);
        d->Clear(0, nullptr, D3DCLEAR_ZBUFFER, 0, 1.0f, 0);

        drawSmoothSkyDome(eye, camTarget, sunDir);

        d->SetRenderState(D3DRS_ZENABLE, TRUE);
        d->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
        d->SetRenderState(D3DRS_CULLMODE, D3DCULL_CCW);
        d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);

        d->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_ANISOTROPIC);
        d->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
        d->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_LINEAR);
        d->SetSamplerState(0, D3DSAMP_MAXANISOTROPY, 8);
        d->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_WRAP);
        d->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_WRAP);

        // Bind 1280x720 RGBA8 shadow atlas at sampler s1 with POINT + CLAMP (never hardware-filter packed RG bytes!)
        d->SetTexture(1, shadowRT);
        // M61 normal map sampler (s2) + strength/green-sign constants (c14). E360_NORMALMAP=0 disables, E360_NORMAL_GSIGN flips green.
        d->SetSamplerState(2, D3DSAMP_MINFILTER, D3DTEXF_ANISOTROPIC);
        d->SetSamplerState(2, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
        d->SetSamplerState(2, D3DSAMP_MIPFILTER, D3DTEXF_LINEAR);
        d->SetSamplerState(2, D3DSAMP_MAXANISOTROPY, 4);
        d->SetSamplerState(2, D3DSAMP_ADDRESSU, D3DTADDRESS_WRAP);
        d->SetSamplerState(2, D3DSAMP_ADDRESSV, D3DTADDRESS_WRAP);
        d->SetTexture(2, flatNormal);
        {
            const char* nsEnv = getenv("E360_NORMALMAP");
            const char* ngEnv = getenv("E360_NORMAL_GSIGN");
            const float nrmParams[4] = {nsEnv ? float(atof(nsEnv)) : 1.0f, ngEnv ? float(atof(ngEnv)) : -1.0f, 0.0f, 0.0f};
            setPixelConstants(14, nrmParams, 1);
        }
        // M61 ground detail map (s3, c15). E360_DETAIL sets strength (default 0.55, 0 disables).
        d->SetSamplerState(3, D3DSAMP_MINFILTER, D3DTEXF_ANISOTROPIC);
        d->SetSamplerState(3, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
        d->SetSamplerState(3, D3DSAMP_MIPFILTER, D3DTEXF_LINEAR);
        d->SetSamplerState(3, D3DSAMP_MAXANISOTROPY, 4);
        d->SetSamplerState(3, D3DSAMP_ADDRESSU, D3DTADDRESS_WRAP);
        d->SetSamplerState(3, D3DSAMP_ADDRESSV, D3DTADDRESS_WRAP);
        d->SetTexture(3, groundDetail ? groundDetail : greyDetail);
        {
            const char* dEnv = getenv("E360_DETAIL");
            const float detParams[4] = {groundDetail ? (dEnv ? float(atof(dEnv)) : 0.55f) : 0.0f, 1.0f / 2.4f, 1.0f / 42.0f, 0.0f};
            setPixelConstants(15, detParams, 1);
        }
        d->SetSamplerState(1, D3DSAMP_MINFILTER, D3DTEXF_POINT);
        d->SetSamplerState(1, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
        d->SetSamplerState(1, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
        d->SetSamplerState(1, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        d->SetSamplerState(1, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);

        Vec4 light{sunDir.x, sunDir.y, sunDir.z, 0.38f};
        Vec4 lightCol{2.75f, 2.12f, 1.34f, 1.0f};
        Vec4 ambient{0.13f, 0.25f, 0.48f, float(shadowRT ? 1.0f : 0.0f)};
        Vec4 eyeFog{eye.x, eye.y, eye.z, 0.00058f};
        Vec4 fogHorizon{0.64f, 0.80f, 0.94f, 240.0f};
        setPixelConstants(0, &light.x, 1);
        setPixelConstants(1, &lightCol.x, 1);
        setPixelConstants(2, &ambient.x, 1);
        setPixelConstants(4, &eyeFog.x, 1);
        setPixelConstants(5, &fogHorizon.x, 1);
        setPixelConstants(6, &nearRows[0].x, 3);
        setPixelConstants(9, &farRows[0].x, 3);

        setLight({sunDir, {1.12f, 0.98f, 0.82f}, {0.36f, 0.44f, 0.58f}});

        drawDistrict(eye, viewProj);
        drawOceanWater(eye, sunDir, viewProj);
        drawVehicles(sunDir, eye, viewProj);
        if (activeVehicle < 0) {
            Vec3 footOrigin{pos.x, pos.y - kPlayerHalfH, pos.z};
            drawCharacter(activeChar, footOrigin, yaw, sunDir, eye, viewProj);
        }
        // Draw nearby animated Vice City sidewalk NPCs (<= 85 m, 1 draw call each!)
        for (const AmbientNpc& npc : npcs) {
            if (length(npc.pos - eye) <= 85.0f) {
                drawSkinnedRig(npcRigs[npc.rigIdx], npc.anim, npc.pos, npc.yaw, sunDir, eye, viewProj);
            }
        }
        d->SetTexture(1, nullptr);

        // FXAA post-process resolve from sceneRT -> backSurf, keeping 2D Scaleform HUD crisp on top!
        if (sceneSurf && sceneRT && backSurf) {
            d->SetRenderTarget(0, backSurf);
            d->SetViewport(&fullVp);
            d->SetRenderState(D3DRS_ZENABLE, FALSE);
            d->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
            d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
            d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
            d->SetVertexDeclaration(fsDecl);
            d->SetVertexShader(fxaaVs);
            d->SetPixelShader(fxaaPs);
            Vec4 invScr{1.0f / float(width()), 1.0f / float(height()), 0.0f, 0.0f};
            setPixelConstants(0, &invScr.x, 1);
            d->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
            d->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
            d->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
            d->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
            d->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
            d->SetTexture(0, sceneRT);
            d->SetStreamSource(0, fsQuad.vb, 0, sizeof(Vertex));
            d->SetIndices(fsQuad.ib);
            d->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, fsQuad.vertices, 0, fsQuad.triangles);
            statTotalGpuDraws++;
            d->SetTexture(0, nullptr);
        }
        if (backSurf) backSurf->Release();

        const unsigned hudBefore = draw2DCallCount();
        drawHud();
        const unsigned hudDraws = draw2DCallCount() - hudBefore;
        statTotalGpuDraws += hudDraws;
        if (logDrawBudget || frameIndex() <= 5 || frameIndex() % 15 == 0) {
            log("leonida: frame %u gpu_draws=%u (world=%u shadow=%u hud=%u) budgetskip=%u",
                unsigned(frameIndex()), statTotalGpuDraws, statDraws, statShadowDraws, hudDraws, statBudgetSkipped);
        }
    }

    void drawDistrict(Vec3 eye, const Mat4& viewProj) {
        statCandidates = statDraws = statTexDraws = statCulledDist = statInstances = statTriangles = statBudgetSkipped = 0;
        statHdDraws = 0;
        statFarLod = statSkyDraws = 0;
        if (batches.empty()) return;

        float planes[6][4];
        frustumPlanes(viewProj, planes);
        cullTree.query(planes, [](size_t) { return true; }, visible);
        statNodes = cullTree.testedNodes;
        statCandidates = unsigned(visible.size());

        drawOrder.clear();
        for (uint32_t id : visible) {
            const CellBatch& b = batches[id];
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
            // M61: screen-size cull. A bounding sphere under 3 px radius at 720p / 60 deg FOV is a speck (birdseye budget).
            if (b.kind != kKindGround && b.kind != kKindSkyline && b.radius * 623.5f < 3.0f * (dist + 0.1f)) { statCulledDist++; continue; }
            // M61: keep blended ground decals (road lane markings, crosswalks, grime) visible across highway interchanges.
            if (b.kind == kKindGround && b.blended && dist > 180.0f) { statCulledDist++; continue; }
            if (b.lodMode != kBatchAlways) {
                const float dx = b.lodX - eye.x, dz = b.lodZ - eye.z;
                const bool farCell = (b.meshRange <= 0.0f) || ((dx * dx + dz * dz) > (b.meshRange * b.meshRange));
                if (b.lodMode == kBatchNearMesh && farCell) continue;
                if (b.lodMode == kBatchFarBox && !farCell) continue;
            }
            float sortKey = dist + (b.cutout ? 10000.0f : 0.0f) - fminf(float(b.triangles) * 0.01f, 35.0f);
            if (b.kind == kKindGround && !b.cutout && !b.blended) sortKey -= 5000.0f;  // M61: opaque ground first, never a hole
            if (b.blended) sortKey = 30000.0f - dist;
            drawOrder.push_back({sortKey, id});
        }
        std::sort(drawOrder.begin(), drawOrder.end());
        if (frameIndex() == 30) {
            if (const char* dumpPath = getenv("E360_DUMP_BATCHES")) {
                if (FILE* df = fopen(dumpPath, "w")) {
                    fprintf(df, "# eye %.2f %.2f %.2f batches %u\n", eye.x, eye.y, eye.z, unsigned(batches.size()));
                    for (const auto& e : drawOrder) {
                        const CellBatch& b = batches[e.second];
                        fprintf(df, "%u %u %016llx %u %u %d %d %d %.1f %.1f %.1f %.1f %.2f\n", e.second, unsigned(b.kind),
                                (unsigned long long)b.texHash, b.triangles, b.vertices, int(b.cutout), int(b.blended),
                                int(b.tex == proxyPalette), b.center.x, b.center.y, b.center.z, b.radius, b.centerScale.w);
                    }
                    fclose(df);
                }
            }
        }

        selectHdTextures(eye);

        IDirect3DDevice9* d = device();
        d->SetVertexDeclaration(batchDecl);
        d->SetVertexShader(batchVs);
        d->SetPixelShader(batchPs);
        d->SetRenderState(D3DRS_CULLMODE, D3DCULL_CCW);
        setVertexConstants(0, viewProj.m, 4);

        IDirect3DTexture9* boundTex = nullptr;
        IDirect3DTexture9* boundNormal = flatNormal;
        bool boundCutout = false, blending = false;
        int boundProg = 0;
        unsigned visK[kKindCount] = {}, skipK[kKindCount] = {}, visPal = 0, visCut = 0, visBlend = 0, visAtlas = 0, visQuadCut = 0, visQuadBlend = 0;
        for (const auto& e : drawOrder) {
            {
                const CellBatch& sb = batches[e.second];
                visK[sb.kind < kKindCount ? sb.kind : 0]++;
                if (sb.tex == proxyPalette) visPal++;
                if (sb.cutout) visCut++;
                if (sb.blended) visBlend++;
                if (sb.atlas >= 0) visAtlas++;
                if (sb.kind == kKindQuad && sb.cutout) visQuadCut++;
                if (sb.kind == kKindQuad && sb.blended) visQuadBlend++;
                if (statDraws >= kDrawBudget) skipK[sb.kind < kKindCount ? sb.kind : 0]++;
            }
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
            const int prog = (b.atlas >= 0 && batchAtlasVs && batchAtlasPs) ? 2 : (b.cutout ? 1 : 0);
            if (prog != boundProg) {
                if ((prog == 2) != (boundProg == 2)) d->SetVertexShader(prog == 2 ? batchAtlasVs : batchVs);
                boundProg = prog;
                d->SetPixelShader(prog == 2 ? batchAtlasPs : (prog == 1 ? batchCutoutPs : batchPs));
            }
            if (b.cutout != boundCutout) {
                boundCutout = b.cutout;
                d->SetRenderState(D3DRS_CULLMODE, boundCutout ? D3DCULL_NONE : D3DCULL_CCW);
            }
            if (prog == 2) {
                const SkyAtlas& at = skyAtlases[size_t(b.atlas)];
                setPixelConstants(12, &at.grid.x, 1);
                setPixelConstants(13, &at.inner.x, 1);
            }
            float boxConsts[8] = {b.centerScale.x, b.centerScale.y, b.centerScale.z, b.centerScale.w,
                                  b.halfExt.x, b.halfExt.y, b.halfExt.z, b.halfExt.w};
            setVertexConstants(4, boxConsts, 2);
            setPixelConstants(3, &b.tint.x, 1);
            IDirect3DTexture9* drawTex = b.tex;
            if (b.texHash && hdAllowed.count(b.texHash)) {
                if (IDirect3DTexture9* hd = hdTexFor(b.texHash)) { drawTex = hd; statHdDraws++; }
            }
            IDirect3DTexture9* nrmTex = flatNormal;
            if (prog == 0 && b.texHash && hdAllowed.count(b.texHash)) {
                if (IDirect3DTexture9* nt = normalTexFor(b.texHash)) { nrmTex = nt; statNormalDraws++; }
            }
            if (nrmTex != boundNormal) {
                d->SetTexture(2, nrmTex);
                boundNormal = nrmTex;
            }
            if (drawTex != boundTex) {
                d->SetTexture(0, drawTex);
                boundTex = drawTex;
            }
            d->SetStreamSource(0, b.vb, 0, sizeof(CompactVertex));
            d->SetIndices(b.ib);
            d->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, b.vertices, 0, b.triangles);
            statDraws++;
            statTotalGpuDraws++;
            if (b.isSkyline) statSkyDraws++;
            if (b.tex != white && b.tex != proxyPalette) statTexDraws++;
            if (b.lodMode == kBatchFarBox) statFarLod++;
            statInstances += b.instances;
            statTriangles += b.triangles;
        }
        if (blending) {
            d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
            d->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
            blending = false;
        }
        // M61: draw GPU-instanced repeated outer-ring archetypes (per-instance frustum + distance + 3px screen-size cull).
        if (!instBatches.empty() && instDynVb && batchInstDecl && batchInstVs && batchInstAtlasVs) {
            struct VisInstDraw { uint32_t batchIdx; uint32_t startOff; uint32_t count; float sortKey; };
            std::vector<VisInstDraw> visInstDraws;
            visInstDraws.reserve(instBatches.size());
            visInstXforms.clear();
            for (uint32_t bi = 0; bi < uint32_t(instBatches.size()); bi++) {
                const InstBatch& ib = instBatches[bi];
                // Broad union-AABB frustum reject
                Vec3 uc = (ib.lo + ib.hi) * 0.5f, ue = (ib.hi - ib.lo) * 0.5f;
                bool outAll = false;
                for (const auto& plane : planes) {
                    float side = plane[0] * uc.x + plane[1] * uc.y + plane[2] * uc.z + plane[3];
                    float ext = fabsf(plane[0]) * ue.x + fabsf(plane[1]) * ue.y + fabsf(plane[2]) * ue.z;
                    if (side + ext < -0.05f) { outAll = true; break; }
                }
                if (outAll) continue;
                const uint32_t startOff = uint32_t(visInstXforms.size());
                float minDist = 1e30f;
                for (uint32_t k = 0; k < ib.instCount && visInstXforms.size() < kMaxVisInsts; k++) {
                    const InstPlacement& pl = instPlacements[ib.instFirst + k];
                    float dist = length(pl.center - eye) - pl.radius;
                    if (dist < 0.0f) dist = 0.0f;
                    if (dist > pl.reach) continue;
                    if (pl.radius * 623.5f < 3.0f * (dist + 0.1f)) continue;
                    bool outP = false;
                    for (const auto& plane : planes) {
                        float side = plane[0] * pl.center.x + plane[1] * pl.center.y + plane[2] * pl.center.z + plane[3];
                        if (side + pl.radius < -0.05f) { outP = true; break; }
                    }
                    if (outP) continue;
                    visInstXforms.push_back(pl.xf);
                    if (dist < minDist) minDist = dist;
                }
                const uint32_t cnt = uint32_t(visInstXforms.size()) - startOff;
                if (cnt > 0) visInstDraws.push_back({bi, startOff, cnt, minDist + (ib.cutout ? 10000.0f : 0.0f)});
            }
            if (!visInstDraws.empty()) {
                std::sort(visInstDraws.begin(), visInstDraws.end(), [](const VisInstDraw& a, const VisInstDraw& b) {
                    return a.sortKey < b.sortKey;
                });
                void* rawInst = nullptr;
                if (SUCCEEDED(instDynVb->Lock(0, unsigned(visInstXforms.size() * sizeof(InstXform)), &rawInst, D3DLOCK_DISCARD)) && rawInst) {
                    memcpy(rawInst, visInstXforms.data(), visInstXforms.size() * sizeof(InstXform));
                    instDynVb->Unlock();
                    d->SetVertexDeclaration(batchInstDecl);
                    int iProg = -1;
                    for (const VisInstDraw& vd : visInstDraws) {
                        if (statDraws >= kDrawBudget) { statBudgetSkipped++; continue; }
                        const InstBatch& ib = instBatches[vd.batchIdx];
                        const int prog = (ib.atlas >= 0) ? 2 : (ib.cutout ? 1 : 0);
                        if (prog != iProg) {
                            d->SetVertexShader(prog == 2 ? batchInstAtlasVs : batchInstVs);
                            d->SetPixelShader(prog == 2 ? batchAtlasPs : (prog == 1 ? batchCutoutPs : batchPs));
                            iProg = prog;
                        }
                        if (ib.cutout != boundCutout) {
                            boundCutout = ib.cutout;
                            d->SetRenderState(D3DRS_CULLMODE, boundCutout ? D3DCULL_NONE : D3DCULL_CCW);
                        }
                        if (prog == 2) {
                            const SkyAtlas& at = skyAtlases[size_t(ib.atlas)];
                            setPixelConstants(12, &at.grid.x, 1);
                            setPixelConstants(13, &at.inner.x, 1);
                        }
                        float boxConsts[8] = {ib.centerScale.x, ib.centerScale.y, ib.centerScale.z, ib.centerScale.w,
                                              ib.halfExt.x, ib.halfExt.y, ib.halfExt.z, ib.halfExt.w};
                        setVertexConstants(4, boxConsts, 2);
                        setPixelConstants(3, &ib.tint.x, 1);
                        if (boundNormal != flatNormal) { d->SetTexture(2, flatNormal); boundNormal = flatNormal; }
                        if (ib.tex != boundTex) { d->SetTexture(0, ib.tex); boundTex = ib.tex; }
                        d->SetStreamSource(0, ib.vb, 0, sizeof(CompactVertex));
                        d->SetStreamSourceFreq(0, D3DSTREAMSOURCE_INDEXEDDATA | vd.count);
                        d->SetStreamSource(1, instDynVb, vd.startOff * sizeof(InstXform), sizeof(InstXform));
                        d->SetStreamSourceFreq(1, D3DSTREAMSOURCE_INSTANCEDATA | 1u);
                        d->SetIndices(ib.ib);
                        d->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0, ib.vertices, 0, ib.triangles);
                        statDraws++;
                        statTotalGpuDraws++;
                        statInstances += vd.count;
                        statTriangles += ib.triangles * vd.count;
                    }
                    d->SetStreamSourceFreq(0, 1);
                    d->SetStreamSourceFreq(1, 1);
                    d->SetStreamSource(1, nullptr, 0, 0);
                    d->SetVertexDeclaration(batchDecl);
                    boundProg = -1;
                }
            }
        }
        if (boundCutout) d->SetRenderState(D3DRS_CULLMODE, D3DCULL_CCW);
        if (boundProg != 0) d->SetVertexShader(batchVs);
        hdTexEndFrame();
        if (frameIndex() <= 5 || frameIndex() % 15 == 0)
            log("leonida: frame %u tile %d,%d pos %.1f,%.2f,%.1f resident %u batches %u cull %u distcull %u draws %u (tex %u sky %u) "
                "instances %u tris %u farlod %u budgetskip %u geom %u KiB hd %u draws %u KiB loads %u evicts %u",
                unsigned(frameIndex()), tileX, tileZ, pos.x, pos.y, pos.z, unsigned(resident.size()), unsigned(batches.size()),
                statCandidates, statCulledDist, statDraws, statTexDraws, statSkyDraws, statInstances, statTriangles,
                statFarLod, statBudgetSkipped, unsigned(batchBytes / 1024), statHdDraws, unsigned(hdBytes / 1024),
                statHdLoads, statHdEvicts);
        if (frameIndex() == 5 || frameIndex() % 45 == 0) logMemoryBreakdown("frame");
        if (frameIndex() <= 5 || frameIndex() % 15 == 0)
            log("leonida: m41c visible sheet %u ground %u sky %u near %u quad %u (cut %u blend %u) prop %u | pal %u cut %u blend %u | "
                "skipped sheet %u ground %u sky %u near %u quad %u prop %u | atlas %u | shadow merged %u (%u KiB, %u tris, %u drawn)",
                visK[0], visK[1], visK[2], visK[3], visK[4], visQuadCut, visQuadBlend, visK[5], visPal, visCut, visBlend,
                skipK[0], skipK[1], skipK[2], skipK[3], skipK[4], skipK[5], visAtlas, unsigned(shadowBatches.size()),
                unsigned(shadowBytes / 1024), statShadowCasterTris, statShadowTrisDrawn);
    }

    void drawStyledText(const Font* f, float x, float y, const char* text, uint32_t col, float sc = 1.0f) {
        const Font* useF = f ? f : defaultFont();
        drawText(useF, x + 1.5f, y + 1.5f, text, rgba(0, 0, 0, 215), sc);
        drawText(useF, x, y, text, col, sc);
    }

    void drawRightStyledText(const Font* f, float rightX, float y, const char* text, uint32_t col, float sc = 1.0f) {
        const Font* useF = f ? f : defaultFont();
        Vec2 sz = measureText(useF, text, sc);
        drawStyledText(useF, rightX - sz.x, y, text, col, sc);
    }

    const char* currentZoneName() const {
        if (pos.z < -1200.0f) return "LEONIDA KEYS";
        if (pos.x < -2100.0f) return "PORT GELLHORN";
        if (pos.x < -1600.0f && pos.z < -600.0f) return "GRASSRIVERS";
        if (pos.z > 800.0f) return "AMBROSIA";
        if (pos.x > -600.0f) return "OCEAN BEACH";
        if (pos.x > -900.0f && pos.z < 120.0f) return "VICE BEACH";
        if (pos.z > 90.0f) return "CATALINA BLVD";
        if (pos.x < -1260.0f) return "VICE PORT DISTRICT";
        if (pos.z < -68.0f) return "OCEAN PROMENADE";
        return "WASHINGTON BEACH";
    }

    void drawRadarMinimap() {
        const float rx = 28.0f, ry = float(height()) - 178.0f;
        const float rw = 212.0f, rh = 138.0f;
        const float cx = rx + rw * 0.5f, cy = ry + rh * 0.58f;
        const float mapScale = 0.64f;

        // Sleek Rockstar dark translucent radar frame + warm urban terrain tint
        drawRect(rx - 3.0f, ry - 3.0f, rw + 6.0f, rh + 19.0f, rgba(8, 10, 14, 215));
        drawRect(rx, ry, rw, rh, rgba(34, 42, 48, 228));

        const float cs = cosf(camYaw), sn = sinf(camYaw);
        auto toRadar = [&](float wx, float wz, float& sx, float& sy) -> bool {
            const float dx = wx - pos.x, dz = wz - pos.z;
            const float rxLocal = (-dx * cs + dz * sn) * mapScale;
            const float ryLocal = (dx * sn + dz * cs) * mapScale;
            sx = cx + rxLocal;
            sy = cy + ryLocal;
            return (sx >= rx + 4.0f && sx <= rx + rw - 4.0f && sy >= ry + 4.0f && sy <= ry + rh - 4.0f);
        };

        // Plot realistic 9 m wide road corridors & intersections inside the radar
        const int gx0 = int(floorf((pos.x - 140.0f) / 64.0f)), gx1 = int(floorf((pos.x + 140.0f) / 64.0f));
        const int gz0 = int(floorf((pos.z - 140.0f) / 64.0f)), gz1 = int(floorf((pos.z + 140.0f) / 64.0f));
        for (int gx = gx0; gx <= gx1; ++gx) {
            float wx = float(gx) * 64.0f;
            float x0, y0, x1, y1;
            toRadar(wx, pos.z - 105.0f, x0, y0);
            toRadar(wx, pos.z + 105.0f, x1, y1);
            x0 = clampf(x0, rx + 3.0f, rx + rw - 3.0f); y0 = clampf(y0, ry + 3.0f, ry + rh - 3.0f);
            x1 = clampf(x1, rx + 3.0f, rx + rw - 3.0f); y1 = clampf(y1, ry + 3.0f, ry + rh - 3.0f);
            drawLine(x0, y0, x1, y1, 6.0f, rgba(78, 86, 96, 220));
        }
        for (int gz = gz0; gz <= gz1; ++gz) {
            float wz = float(gz) * 64.0f;
            float x0, y0, x1, y1;
            toRadar(pos.x - 105.0f, wz, x0, y0);
            toRadar(pos.x + 105.0f, wz, x1, y1);
            x0 = clampf(x0, rx + 3.0f, rx + rw - 3.0f); y0 = clampf(y0, ry + 3.0f, ry + rh - 3.0f);
            x1 = clampf(x1, rx + 3.0f, rx + rw - 3.0f); y1 = clampf(y1, ry + 3.0f, ry + rh - 3.0f);
            drawLine(x0, y0, x1, y1, 6.0f, rgba(78, 86, 96, 220));
        }

        // Plot nearby architectural building footprints
        unsigned plotted = 0;
        for (size_t i = 0; i < resident.size() && plotted < 140; ++i) {
            const Inst& n = resident[i];
            if (n.radius < 6.5f || n.radius > 85.0f) continue;
            if (fabsf(n.center.x - pos.x) > 135.0f || fabsf(n.center.z - pos.z) > 135.0f) continue;
            float sx, sy;
            if (!toRadar(n.center.x, n.center.z, sx, sy)) continue;
            float bw = clampf(n.radius * mapScale * 0.72f, 4.0f, 22.0f);
            float xL = fmaxf(rx + 2.0f, sx - bw * 0.5f);
            float yT = fmaxf(ry + 2.0f, sy - bw * 0.5f);
            float xR = fminf(rx + rw - 2.0f, sx + bw * 0.5f);
            float yB = fminf(ry + rh - 2.0f, sy + bw * 0.5f);
            if (xR > xL && yB > yT) {
                drawRect(xL, yT, xR - xL, yB - yT, rgba(114, 124, 136, 225));
                plotted++;
            }
        }

        // Plot parked vehicle blips
        for (size_t vi = 0; vi < vehicles.size(); ++vi) {
            if (int(vi) == activeVehicle || !vehicles[vi].model) continue;
            float vx, vy;
            if (toRadar(vehicles[vi].pos.x, vehicles[vi].pos.z, vx, vy)) {
                drawRect(vx - 4.0f, vy - 4.0f, 8.0f, 8.0f, Black);
                drawRect(vx - 3.0f, vy - 3.0f, 6.0f, 6.0f, vehicles[vi].blipColor);
            }
        }

        // M52: Plot active authentic story000_script.rpf[0] mission blip (clamped to radar edge if distant)
        if (!storyMarkers.empty()) {
            const StoryMarker& sm = storyMarkers[activeStoryIdx];
            float mx = 0.0f, my = 0.0f;
            if (!toRadar(sm.x, sm.z, mx, my)) {
                const float dx = sm.x - pos.x, dz = sm.z - pos.z;
                const float cs = cosf(camYaw), sn = sinf(camYaw);
                const float lx = dx * cs - dz * sn;
                const float lz = dx * sn + dz * cs;
                const float ang = atan2f(lx, -lz);
                mx = clampf(cx + sinf(ang) * (rw * 0.45f), rx + 7.0f, rx + rw - 7.0f);
                my = clampf(cy - cosf(ang) * (rh * 0.45f), ry + 7.0f, ry + rh - 7.0f);
            }
            drawRect(mx - 5.0f, my - 5.0f, 10.0f, 10.0f, Black);
            drawRect(mx - 4.0f, my - 4.0f, 8.0f, 8.0f, rgba(255, 212, 48, 255));
        }

        // Crisp white/gold player heading chevron
        const float relYaw = yaw - camYaw;
        const float dirX = sinf(-relYaw), dirY = -cosf(-relYaw);
        const float tipX = cx + dirX * 8.5f, tipY = cy + dirY * 8.5f;
        const float lX = cx - dirX * 5.0f - dirY * 5.5f, lY = cy - dirY * 5.0f + dirX * 5.5f;
        const float rX = cx - dirX * 5.0f + dirY * 5.5f, rY = cy - dirY * 5.0f - dirX * 5.5f;
        drawLine(lX, lY, tipX, tipY, 2.5f, White);
        drawLine(rX, rY, tipX, tipY, 2.5f, White);
        drawLine(lX, lY, rX, rY, 2.0f, rgba(255, 222, 96));

        // Radar border + North ('N') compass badge using extracted Robin Pro Bold
        drawRectOutline(rx, ry, rw, rh, 1.5f, rgba(215, 224, 234, 185));
        float nx = cx + sinf(camYaw) * (rw * 0.44f);
        float ny = cy - cosf(camYaw) * (rh * 0.44f);
        nx = clampf(nx, rx + 9.0f, rx + rw - 9.0f);
        ny = clampf(ny, ry + 9.0f, ry + rh - 9.0f);
        drawRect(nx - 8.0f, ny - 8.0f, 16.0f, 16.0f, rgba(10, 12, 16, 235));
        drawStyledText(fontRobin, nx - 5.0f, ny - 9.0f, "N", White, 0.78f);

        // Authentic GTA V Xbox 360 3-segment Health (green) / Armor (blue) / Special (Vice pink/gold) strip
        const float barY = ry + rh + 4.0f, barH = 9.0f;
        drawRect(rx, barY, 104.0f, barH, rgba(28, 58, 34, 220));
        drawRect(rx, barY, 98.0f, barH, rgba(88, 206, 102, 255));
        drawRect(rx + 107.0f, barY, 51.0f, barH, rgba(26, 52, 78, 220));
        drawRect(rx + 107.0f, barY, 44.0f, barH, rgba(76, 172, 242, 255));
        const uint32_t specCol = (activeChar == 0) ? rgba(246, 108, 184, 255) : rgba(246, 194, 68, 255);
        drawRect(rx + 161.0f, barY, 51.0f, barH, rgba(60, 38, 60, 220));
        drawRect(rx + 161.0f, barY, 47.0f, barH, specCol);
    }

    void drawRetailScaleformHud() {
        const float rightEdge = float(width()) - 28.0f;

        // Top-right Rockstar Scaleform HUD: Pricedown cash + crisp protagonist portrait & weapon icon
        const float portSz = 50.0f;
        const float portX = rightEdge - portSz;
        const float portY = 22.0f;
        const uint32_t accent = (activeChar == 0) ? rgba(246, 108, 184, 240) : rgba(92, 196, 255, 240);
        drawRect(portX - 2.0f, portY - 2.0f, portSz + 4.0f, portSz + 4.0f, rgba(8, 10, 14, 215));
        drawRectOutline(portX - 2.0f, portY - 2.0f, portSz + 4.0f, portSz + 4.0f, 2.0f, accent);
        if (IDirect3DTexture9* port = uiPortrait[activeChar])
            drawSprite(port, portX, portY, portSz, portSz);

        drawRightStyledText(fontArtDeco, portX - 12.0f, 20.0f,
                            (activeChar == 0) ? "LUCIA" : "JASON", rgba(246, 248, 252), 0.78f);
        drawRightStyledText(fontPricedown, portX - 12.0f, 44.0f,
                            (activeChar == 0) ? "$2,480" : "$1,920", rgba(114, 226, 126), 0.80f);

        if (activeVehicle >= 0) {
            if (uiDrive) drawSprite(uiDrive, rightEdge - 38.0f, portY + portSz + 6.0f, 38.0f, 38.0f);
        } else {
            if (uiWeapon) drawSprite(uiWeapon, rightEdge - 42.0f, portY + portSz + 6.0f, 42.0f, 38.0f);
        }

        // Bottom-right authentic GTA V vehicle/speed + street/district callout in Leonida Art Deco & Robin Pro Bold
        const float botY = float(height()) - 66.0f;
        if (activeVehicle >= 0) {
            const ParkedVehicle& v = vehicles[size_t(activeVehicle)];
            const int mph = int(fabsf(v.speed) * 2.237f + 0.5f);
            char vehBuf[64];
            snprintf(vehBuf, sizeof vehBuf, "%s  %d MPH", v.label, mph);
            drawRightStyledText(fontArtDeco, rightEdge, botY - 26.0f, vehBuf, rgba(255, 224, 118), 0.82f);
        }
        drawRightStyledText(fontArtDeco, rightEdge, botY + 2.0f, currentZoneName(), White, 0.78f);
        drawRightStyledText(fontRobin, rightEdge, botY + 28.0f, "VICE CITY, LEONIDA", rgba(196, 212, 228), 0.74f);

        // Top-left context-sensitive vehicle entry prompt (only when standing beside a car, like GTA V)
        if (activeVehicle < 0) {
            for (size_t i = 0; i < vehicles.size(); ++i) {
                float dx = vehicles[i].pos.x - pos.x, dz = vehicles[i].pos.z - pos.z;
                if (dx * dx + dz * dz < 7.5f * 7.5f && vehicles[i].model) {
                    char prompt[64];
                    snprintf(prompt, sizeof prompt, "Press Y to enter %s", vehicles[i].label);
                    Vec2 psz = measureText(fontRobin ? fontRobin : defaultFont(), prompt, 0.88f);
                    drawRect(26.0f, 24.0f, psz.x + 22.0f, 32.0f, rgba(8, 10, 14, 205));
                    drawStyledText(fontRobin, 37.0f, 29.0f, prompt, rgba(244, 246, 250), 0.88f);
                    break;
                }
            }
        }
    }

    void drawHud() {
        begin2D();
        if (hudMode == 0) {
            end2D();
            return;
        }
        drawRadarMinimap();
        drawRetailScaleformHud();

        // Developer profiler overlay strictly in hudMode == 2 ([X] toggle) so retail gameplay stays 100% clean
        if (hudMode == 2) {
            drawRect(24.0f, 22.0f, 440.0f, 118.0f, rgba(8, 12, 18, 195));
            char line1[96], line2[96], line3[96], line4[96];
            snprintf(line1, sizeof line1, "LEONIDA X360  |  %s %.0f FPS  tile %d,%d",
                     platformName(), fpsSmoothed, tileX, tileZ);
            snprintf(line2, sizeof line2, "Draws %u / %u (tex %u sky %u)  Skip %u",
                     statDraws, kDrawBudget, statTexDraws, statSkyDraws, statBudgetSkipped);
            snprintf(line3, sizeof line3, "Tris %u  Geom %u KiB  Tex %u  Inst %u",
                     statTriangles, unsigned(batchBytes / 1024), texturesLoaded, statInstances);
            snprintf(line4, sizeof line4, "Pos %.0f, %.0f  Meshes %u  Batches %u",
                     pos.x, pos.z, meshInstances, unsigned(batches.size()));
            drawStyledText(fontRobin, 34.0f, 28.0f, line1, rgba(255, 208, 96), 0.82f);
            drawStyledText(fontRobin, 34.0f, 52.0f, line2, rgba(146, 244, 158), 0.82f);
            drawStyledText(fontRobin, 34.0f, 76.0f, line3, White, 0.80f);
            drawStyledText(fontRobin, 34.0f, 100.0f, line4, rgba(198, 212, 228), 0.80f);
        }
        end2D();
    }

    void shutdown() override {
        rumble(0, 0, 0);
        releaseBatches();
        for (int k = 0; k < 2; ++k) skinnedChars[k].release();
        for (int k = 0; k < 6; ++k) npcRigs[k].release();
        if (shadowSurf) shadowSurf->Release(), shadowSurf = nullptr;
        if (shadowRT) shadowRT->Release(), shadowRT = nullptr;
        if (sceneSurf) sceneSurf->Release(), sceneSurf = nullptr;
        if (sceneRT) sceneRT->Release(), sceneRT = nullptr;
        if (proxyPalette) proxyPalette->Release(), proxyPalette = nullptr;
        if (fsDecl) fsDecl->Release(), fsDecl = nullptr;
        if (batchDecl) batchDecl->Release(), batchDecl = nullptr;
        if (batchInstDecl) batchInstDecl->Release(), batchInstDecl = nullptr;
        if (instDynVb) instDynVb->Release(), instDynVb = nullptr;
        if (decl) decl->Release(), decl = nullptr;
        for (auto& kv : meshCache) delete kv.second;
        for (auto& kv : hdMeshCache) delete kv.second;
        for (auto& kv : shadowMeshCache) delete kv.second;
        hdMeshCache.clear();
        meshCache.clear();
        shadowMeshCache.clear();
        for (auto& kv : closePatchMeshCache) delete kv.second;
        closePatchMeshCache.clear();
        for (auto& kv : skyPatchMeshCache) delete kv.second;
        skyPatchMeshCache.clear();
        worldTexCache.clear();
        closeTexCache.clear();
        skyTexCache.clear();
        terrainSheetTexCache.clear();
        log("leonida: bye (tiles loaded %d, resident %u)", tilesLoaded, unsigned(resident.size()));
    }
};

E360_GAME(LeonidaGame)
