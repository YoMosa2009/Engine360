// Engine360 Direct3D 11 backend: games see the same Direct3D 9 subset as on Xbox 360 and browser
// (engine/platform/xbox360/include/d3d9.h), implemented by engine/platform/d3d11/d3d11.cpp on top of D3D11.
#pragma once
#include <stdint.h>
#include <windows.h>
#ifndef MAKEFOURCC
#define MAKEFOURCC(a, b, c, d) ((DWORD)(BYTE)(a) | ((DWORD)(BYTE)(b) << 8) | ((DWORD)(BYTE)(c) << 16) | ((DWORD)(BYTE)(d) << 24))
#endif
#include "../../xbox360/include/d3d9.h"
