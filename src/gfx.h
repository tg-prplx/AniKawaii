// Minimal triangle renderer interface. Backends: gfx_vita.cpp (vita2d/GXM), host/gfx_host.cpp.
#pragma once
#include <cstddef>
#include <cstdint>

namespace gfx {
constexpr int W = 960, H = 544;
enum Fmt { RGBA, VIDEO, A8 }; // VIDEO: whatever the decoder writes, NV12 on Vita, RGBX on the desktop
struct Vtx { float x, y; uint32_t c; };
struct TVtx { float x, y, u, v; };
struct Tex { int w = 0, h = 0, stride = 0; Fmt fmt = RGBA; uint8_t* px = nullptr; void* priv = nullptr; }; // stride in bytes

bool init();
void shutdown();
void begin();            // previous frame is fully rendered once this returns
void end();
void tris(const Vtx* v, size_t n);
void tex_tris(Tex* t, const TVtx* v, size_t n, uint32_t tint);
// Create / destroy on the render thread only.
Tex* create(int w, int h, Fmt fmt);
void destroy(Tex* t);

inline uint32_t rgba(uint32_t rgb, float a = 1.f) {
    if (a < 0) a = 0;
    if (a > 1) a = 1;
    return (uint32_t(a * 255.f + .5f) << 24) | ((rgb & 0xff) << 16) | (rgb & 0xff00) | ((rgb >> 16) & 0xff);
}
}
