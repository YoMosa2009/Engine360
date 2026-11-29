// DDS compression blocks stay little-endian in data360. xsdk's DXT fetch
// descriptor uses ENDIAN_8IN16, so upload native-order 16-bit pairs, as its
// tests/test_formats.c encodes endpoints, selector words and DXT5 alpha words.
#pragma once
#include <cstddef>
#include <cstdint>

inline void xenonDdsToNative(void* data, size_t bytes) {
    auto* p = static_cast<uint8_t*>(data);
    for (size_t i = 0; i + 1 < bytes; i += 2) {
        uint8_t b = p[i];
        p[i] = p[i + 1];
        p[i + 1] = b;
    }
}
