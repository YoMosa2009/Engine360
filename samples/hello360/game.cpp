// hello360: the Engine360 starter game. A cube you drive around a checkered floor.
//   Left stick / WASD: move      Right stick / arrows: orbit the camera
//   A / Space: jump (with a sound and a short rumble)      Back / Esc: quit
// Copy this folder to start a new game (tools/new_game.py does it for you).
#include <e360/draw.h>  // e360.h + math.h + 2D/text/model helpers
#include <math.h>
#include <vector>

using namespace e360;

namespace {
struct Vertex { float px, py, pz, nx, ny, nz, u, v; };  // FLOAT attributes only: identical on every platform

void addQuad(std::vector<Vertex>& v, std::vector<uint16_t>& idx, Vec3 c, Vec3 du, Vec3 dv, Vec3 n, float uvScale) {
    uint16_t base = uint16_t(v.size());
    Vec3 corners[4] = {c - du - dv, c - du + dv, c + du + dv, c + du - dv};
    float uv[4][2] = {{0, uvScale}, {0, 0}, {uvScale, 0}, {uvScale, uvScale}};
    for (int i = 0; i < 4; i++) v.push_back({corners[i].x, corners[i].y, corners[i].z, n.x, n.y, n.z, uv[i][0], uv[i][1]});
    // Clockwise when seen from the front: the D3D default (D3DCULL_CCW culls the back).
    uint16_t q[6] = {0, 1, 2, 0, 2, 3};
    for (uint16_t i : q) idx.push_back(uint16_t(base + i));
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
}  // namespace

class Hello360 : public Game {
    Mesh cube, floor;
    IDirect3DVertexDeclaration9* decl = nullptr;
    IDirect3DVertexShader9* vs = nullptr;
    IDirect3DPixelShader9* ps = nullptr;
    IDirect3DTexture9 *checker = nullptr, *white = nullptr;
    Sound* jumpSound = nullptr;
    Vec3 pos{0, 0.5f, 0}, vel{};
    float yaw = 0, camYaw = 0.6f, camPitch = 0.45f, spin = 0, rumbleLeft = 0;

public:
    void configure(Config& c) override { c.title = "hello360 (Engine360 sample)"; }

    bool init() override {
        std::vector<Vertex> v;
        std::vector<uint16_t> i;
        const float h = 0.5f;
        addQuad(v, i, {0, h, 0}, {h, 0, 0}, {0, 0, h}, {0, 1, 0}, 1);    // top    (y up)
        addQuad(v, i, {0, -h, 0}, {-h, 0, 0}, {0, 0, h}, {0, -1, 0}, 1); // bottom
        addQuad(v, i, {h, 0, 0}, {0, 0, h}, {0, h, 0}, {1, 0, 0}, 1);    // +x
        addQuad(v, i, {-h, 0, 0}, {0, 0, -h}, {0, h, 0}, {-1, 0, 0}, 1); // -x
        addQuad(v, i, {0, 0, h}, {-h, 0, 0}, {0, h, 0}, {0, 0, 1}, 1);   // +z
        addQuad(v, i, {0, 0, -h}, {h, 0, 0}, {0, h, 0}, {0, 0, -1}, 1);  // -z
        cube.create(v, i);
        v.clear(), i.clear();
        addQuad(v, i, {0, 0, 0}, {20, 0, 0}, {0, 0, 20}, {0, 1, 0}, 10);
        floor.create(v, i);

        D3DVERTEXELEMENT9 elements[] = {
            {0, 0, D3DDECLTYPE_FLOAT3, 0, D3DDECLUSAGE_POSITION, 0},
            {0, 12, D3DDECLTYPE_FLOAT3, 0, D3DDECLUSAGE_NORMAL, 0},
            {0, 24, D3DDECLTYPE_FLOAT2, 0, D3DDECLUSAGE_TEXCOORD, 0},
            D3DDECL_END()};
        device()->CreateVertexDeclaration(elements, &decl);
        vs = vertexShader("lit");
        ps = pixelShader("lit");
        if (!decl || !vs || !ps) return false;

        std::vector<uint32_t> texels(64 * 64);
        for (int y = 0; y < 64; y++)
            for (int x = 0; x < 64; x++) texels[y * 64 + x] = ((x / 8 + y / 8) & 1) ? 0xFFE8E8E8u : 0xFF5A6E8Cu;
        checker = createTexture(64, 64, texels.data());
        uint32_t one[16];
        for (uint32_t& t : one) t = 0xFFFFFFFFu;
        white = createTexture(4, 4, one);

        // A short rising "boop", generated so the sample needs no files. Games use loadWav("sounds/x.wav").
        std::vector<int16_t> pcm(48000 / 6);
        for (size_t n = 0; n < pcm.size(); n++) {
            float t = float(n) / 48000.0f, env = 1.0f - float(n) / float(pcm.size());
            pcm[n] = int16_t(sinf(2 * kPi * (330 + 660 * t) * t) * env * 9000);
        }
        jumpSound = makeSound(pcm.data(), pcm.size(), 1, 48000);
        log("hello360 ready: %u + %u triangles", cube.triangles, floor.triangles);
        return true;
    }

    void update(float dt) override {
        const Pad& p = pad(0);
        if (p.hit(Back)) quit();
        camYaw += p.rx * 2.5f * dt;
        camPitch = clampf(camPitch - p.ry * 1.5f * dt, 0.1f, 1.3f);
        // Move relative to the camera: forward is away from it.
        Vec3 fwd{-sinf(camYaw), 0, -cosf(camYaw)}, right{fwd.z * -1, 0, fwd.x};
        Vec3 move = fwd * p.ly + right * p.lx;
        float speed = 5.0f;
        pos += move * (speed * dt);
        if (length(move) > 0.1f) yaw = atan2f(move.x, move.z);
        bool grounded = pos.y <= 0.5001f;
        if (grounded && p.hit(A)) {
            vel.y = 6.0f;
            play(jumpSound, 0.8f, 1.0f);
            rumble(0, 0.4f, 0.2f);
            rumbleLeft = 0.15f;
        }
        vel.y -= 18.0f * dt;
        pos.y += vel.y * dt;
        if (pos.y < 0.5f) pos.y = 0.5f, vel.y = 0;
        pos.x = clampf(pos.x, -19.5f, 19.5f), pos.z = clampf(pos.z, -19.5f, 19.5f);
        if (rumbleLeft > 0 && (rumbleLeft -= dt) <= 0) rumble(0, 0, 0);
        spin += dt;
    }

    void draw(const Mesh& m, const Mat4& world, const Mat4& viewProj, IDirect3DTexture9* tex, Vec4 tint) {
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
        d->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
        d->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
        d->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_WRAP);
        d->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_WRAP);
        d->SetVertexDeclaration(decl);
        d->SetVertexShader(vs);
        d->SetPixelShader(ps);

        Vec3 eye = pos + Vec3{sinf(camYaw) * cosf(camPitch), sinf(camPitch), cosf(camYaw) * cosf(camPitch)} * 7.0f;
        Mat4 view = lookAtLH(eye, pos, {0, 1, 0});
        Mat4 proj = perspectiveLH(60 * kPi / 180, float(width()) / float(height()), 0.1f, 200.0f);
        Mat4 viewProj = view * proj;
        Vec4 light{0.45f, 0.8f, 0.4f, 0}, lightCol{0.9f, 0.85f, 0.75f, 1}, ambient{0.35f, 0.4f, 0.5f, 1};
        Vec3 l = normalize({light.x, light.y, light.z});
        light = {l.x, l.y, l.z, 0};
        setPixelConstants(0, &light.x, 1);
        setPixelConstants(1, &lightCol.x, 1);
        setPixelConstants(2, &ambient.x, 1);

        draw(floor, Mat4::identity(), viewProj, checker, {1, 1, 1, 1});
        draw(cube, rotationY(yaw) * translation(pos), viewProj, white, {1.0f, 0.55f, 0.15f, 1});
        for (int k = 0; k < 6; k++) {  // a ring of spinning cubes
            float a = k * kPi / 3 + spin * 0.3f;
            Mat4 w = scaling({0.6f, 0.6f, 0.6f}) * rotationY(spin * 1.5f + k) * rotationX(spin) *
                     translation({cosf(a) * 8, 1.2f + 0.4f * sinf(spin * 2 + k), sinf(a) * 8});
            draw(cube, w, viewProj, checker, {0.5f + 0.1f * k, 0.9f, 1.0f - 0.1f * k, 1});
        }

        // HUD: 2D text and rectangles on top of the 3D scene.
        begin2D();
        drawRect(16, 16, 360, 72, rgba(0, 0, 0, 140));
        drawText(28, 26, "hello360", rgba(255, 200, 80), 1.5f);
        drawTextf(28, 58, White, "%s  |  height %.1f m", platformName(), pos.y - 0.5f);
        end2D();
    }

    void shutdown() override {
        rumble(0, 0, 0);
        log("hello360: bye");
    }
};

E360_GAME(Hello360)
