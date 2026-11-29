// Engine360 internal hooks between engine/src files (not part of the public API).
#pragma once
#include <e360/e360.h>

namespace e360 {
namespace detail {
void drawFrameEnd();   // draw2d.cpp: flush 2D work a game left open (called after Game::render)
void drawShutdown();   // draw2d.cpp + assets.cpp: release engine-owned textures, fonts, models and buffers
void assetsShutdown();
uint32_t loadLE32(const uint8_t* p);
uint16_t loadLE16(const uint8_t* p);
float loadLEFloat(const uint8_t* p);
}  // namespace detail
}  // namespace e360
