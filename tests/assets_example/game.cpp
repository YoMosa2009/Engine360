// The docs/ASSETS.md example, kept compiling by tools/test_all.sh (it is built, not run: it has no assets).
#include <e360/draw.h>
using namespace e360;

class MyGame : public Game {
    Model* ship = nullptr;
    IDirect3DTexture9* logo = nullptr;
    int score = 0;
public:
    bool init() override {
        ship = loadModel("models/ship.e3m");          // from assets/models/ship.glb
        logo = loadTexture("ui/logo.dds");            // from assets/ui/logo.png (uncompressed, ui/ folder)
        return ship && logo;
    }
    void update(float) override { if (pad(0).hit(A)) score += 100; }
    void render() override {
        device()->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, D3DCOLOR_ARGB(255, 20, 24, 40), 1.0f, 0);
        Mat4 viewProj = lookAtLH({0, 2, -6}, {0, 0, 0}, {0, 1, 0}) *
                        perspectiveLH(60 * kPi / 180, float(width()) / float(height()), 0.1f, 100.0f);
        drawModel(ship, rotationY(float(time())), viewProj);
        begin2D();
        drawSprite(logo, 20, 20, 256, 64);
        drawTextf(20, 100, rgba(255, 220, 0), "SCORE %d", score);
        end2D();
    }
};
E360_GAME(MyGame)
