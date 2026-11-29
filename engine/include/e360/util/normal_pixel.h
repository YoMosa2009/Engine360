// Engine360 utility (origin: Fortnite360 engine/src/normal_pixel.h; see docs/PROVENANCE.md).
// A8L8 / xsdk R8G8 (ENDIAN_NONE): byte channels, independent of CPU endian.
#pragma once
#include <cstdint>
inline void storeNormalXY(uint8_t* pixel,uint8_t x,uint8_t y) {
    pixel[0]=x;
    pixel[1]=y;
}
