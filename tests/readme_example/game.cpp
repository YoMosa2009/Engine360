// The README.md example, kept compiling (and run for 10 frames) by tools/test_all.sh.
#include <e360/draw.h>
using namespace e360;

class MyGame : public Game {
    float x = 600;
public:
    bool init() override { return true; }
    void update(float dt) override { x += pad(0).lx * 300 * dt; if (pad(0).hit(Back)) quit(); }
    void render() override {
        device()->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, D3DCOLOR_ARGB(255, 30, 40, 70), 1.0f, 0);
        begin2D();
        drawRect(x, 340, 80, 40, rgba(255, 160, 40));
        drawText(40, 40, "Hello, Xbox 360!", White, 2);
        end2D();
    }
};
E360_GAME(MyGame)
