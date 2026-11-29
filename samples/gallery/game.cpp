// gallery: every Engine360 drawing helper on one screen. Models from .obj / .gltf / .glb, textures from .png (DXT1,
// DXT5 and uncompressed), a sprite sheet, rotated sprites, rectangles, lines and text in the built-in font and in a
// loaded .e3f font. Source art is in assets/ (made by make_source_assets.py); the build converts it into data/.
//   Left stick / WASD: move the ship      Back / Esc: quit
#include <e360/draw.h>
#include <math.h>

using namespace e360;

class Gallery : public Game {
    Model *crate = nullptr, *pyramid = nullptr, *gem = nullptr;
    IDirect3DTexture9 *bricks = nullptr, *glass = nullptr, *ship = nullptr, *coins = nullptr;
    Font* bigFont = nullptr;  // optional: data/fonts/title.e3f (tools/e360_assets.py font <some.ttf> ...)
    float shipX = 900, shipY = 520, t = 0;

public:
    void configure(Config& c) override { c.title = "gallery (Engine360 sample)"; }

    bool init() override {
        crate = loadModel("models/crate.e3m");
        pyramid = loadModel("models/pyramid.e3m");
        gem = loadModel("models/gem.e3m");
        bricks = loadTexture("textures/bricks.dds");
        glass = loadTexture("textures/glass.dds");
        ship = loadTexture("sprites/ship.dds");
        coins = loadTexture("sprites/coin_sheet.dds");
        bigFont = loadFont("fonts/title.e3f");  // not shipped with the sample; drawn with the built-in font if missing
        bool ok = crate && pyramid && gem && bricks && glass && ship && coins;
        log("gallery: assets %s (font %s)", ok ? "ok" : "MISSING", bigFont ? "loaded" : "built-in only");
        Light light;
        light.direction = {-0.4f, 0.9f, -0.5f};
        setLight(light);
        return ok;
    }

    void update(float dt) override {
        const Pad& p = pad(0);
        if (p.hit(Back)) quit();
        shipX = clampf(shipX + p.lx * 400 * dt, 0, float(width()) - 64);
        shipY = clampf(shipY - p.ly * 400 * dt, 0, float(height()) - 64);
        t = float(frameIndex()) / 60.0f;  // frame-based so screenshots are repeatable
    }

    void render() override {
        IDirect3DDevice9* d = device();
        d->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, D3DCOLOR_ARGB(255, 32, 36, 52), 1.0f, 0);

        // 3D: three converted models.
        Mat4 view = lookAtLH({0, 1.6f, -4.2f}, {0, 0.3f, 0}, {0, 1, 0});
        Mat4 viewProj = view * perspectiveLH(50 * kPi / 180, float(width()) / float(height()), 0.1f, 100.0f);
        drawModel(crate, rotationY(t * 0.7f) * rotationX(0.3f) * translation({-1.6f, 0.3f, 0}), viewProj);
        drawModel(pyramid, rotationY(-t * 0.5f) * translation({0, -0.2f, 0}), viewProj);
        drawModel(gem, rotationY(t * 1.3f) * translation({1.6f, 0.4f + 0.15f * sinf(t * 2), 0}), viewProj,
                  {1.0f, 0.9f, 1.0f, 1});

        // 2D on top.
        begin2D();
        drawRect(0, 0, float(width()), 64, rgba(0, 0, 0, 160));
        if (bigFont) drawText(bigFont, 24, 10, "Engine360 gallery", rgba(255, 230, 120));
        else drawText(24, 16, "Engine360 gallery", rgba(255, 230, 120), 2);
        drawTextf(float(width()) - 300, 24, White, "%s / %s", platformName(), backendName());

        drawSprite(bricks, 40, 100, 192, 192);                       // DXT1 with mipmaps
        drawSprite(glass, 136, 196, 192, 192, rgba(255, 255, 255, 230));  // DXT5: alpha gradient over the bricks
        drawRectOutline(36, 96, 200, 200, 4, rgba(255, 255, 255, 120));
        drawText(40, 400, "DXT1 + DXT5", rgba(200, 220, 255));

        setSpriteFilter(false);  // pixel art
        for (int i = 0; i < 6; i++) drawSpriteFrame(coins, 8, 1, int(t * 10) + i, 40.0f + i * 56, 450, 48, 48);
        Sprite s;
        s.x = shipX, s.y = shipY, s.w = 64, s.h = 64, s.rotation = sinf(t) * 0.5f;
        drawSprite(ship, s);
        for (int i = 0; i < 5; i++) {
            Sprite small;
            small.x = 1000.0f + i * 50, small.y = 120, small.w = small.h = 32, small.rotation = t * (i + 1) * 0.6f;
            small.color = rgba(255, 255 - i * 40, 120 + i * 30);
            drawSprite(ship, small);
        }
        setSpriteFilter(true);

        setBlend(Blend::Additive);
        for (int i = 0; i < 12; i++) {
            float a = t + i * kPi / 6;
            drawLine(1100, 360, 1100 + cosf(a) * 110, 360 + sinf(a) * 110, 3, rgba(80, 160, 255, 200));
        }
        setBlend(Blend::Alpha);

        const char* help = "Left stick / WASD: move the ship\nBack / Esc: quit";
        Vec2 size = measureText(defaultFont(), help);
        drawRect(30, float(height()) - size.y - 40, size.x + 20, size.y + 20, rgba(0, 0, 0, 140));
        drawText(40, float(height()) - size.y - 30, help, rgba(220, 220, 220));
        drawText(40, 560, "ABCDEFGHIJKLMNOPQRSTUVWXYZ 0123456789\nabcdefghijklmnopqrstuvwxyz !?.,:;'\"()[]{}<>+-*/=_#%&@$^~|\\`",
                 rgba(160, 255, 160));
        end2D();
    }
};

E360_GAME(Gallery)
