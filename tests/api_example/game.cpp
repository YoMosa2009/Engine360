// Compiled by tools/test_all.sh: the minimal example from docs/API.md must keep building.
#include "e360/e360.h"   // Engine360 public API

class ColorGame : public e360::Game {
    uint32_t color = 0xFF204080;  // 0xAARRGGBB
public:
    bool init() override { return true; }

    void update(float dt) override {
        if (e360::pad().hit(e360::A)) {
            color = (color == 0xFF204080) ? 0xFFFF4040 : 0xFF204080;
        }
    }

    void render() override {
        // Engine presents after render(); clear the target manually.
        e360::device()->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, color, 1.0f, 0);
    }
};

E360_GAME(ColorGame)
