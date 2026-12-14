// Software rasteriser with 2x2 supersampling: renders the real UI code into a PPM for review.
#include "../src/gfx.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>
namespace gfx {
static constexpr int S = 2, SW = W * S, SH = H * S;
static std::vector<float> fb(size_t(SW* SH * 3));
long g_tris = 0, g_verts = 0;
bool g_draw = true;
bool init() { return true; }
void shutdown() {}
void begin() { g_tris = g_verts = 0; }
void end() {}
static void px(int x, int y, float r, float g, float b, float a) { float* p = &fb[size_t(y * SW + x) * 3]; p[0] += (r - p[0]) * a; p[1] += (g - p[1]) * a; p[2] += (b - p[2]) * a; }
template <class F> static void raster(const float* x, const float* y, F f) {
    float ar = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
    if (std::fabs(ar) < 1e-6f) return;
    int x0 = std::max(0, int(std::min({x[0], x[1], x[2]}))), x1 = std::min(SW - 1, int(std::max({x[0], x[1], x[2]})) + 1);
    int y0 = std::max(0, int(std::min({y[0], y[1], y[2]}))), y1 = std::min(SH - 1, int(std::max({y[0], y[1], y[2]})) + 1);
    auto edge = [&](int a, int b, float qx, float qy, bool& tie) { // shared edges are drawn exactly once
        float dx = x[b] - x[a], dy = y[b] - y[a], e = dx * (qy - y[a]) - dy * (qx - x[a]);
        if (ar < 0) { e = -e; dx = -dx; dy = -dy; }
        tie = e == 0 && !(dy < 0 || (dy == 0 && dx > 0));
        return e;
    };
    for (int j = y0; j <= y1; j++) for (int i = x0; i <= x1; i++) {
        bool t0, t1, t2;
        float qx = i + .5f, qy = j + .5f, a = edge(1, 2, qx, qy, t0), b = edge(2, 0, qx, qy, t1), c = edge(0, 1, qx, qy, t2);
        if (a < 0 || b < 0 || c < 0 || t0 || t1 || t2) continue;
        float k = 1 / std::fabs(ar);
        f(i, j, a * k, b * k, c * k);
    }
}
static float ch(uint32_t c, int s) { return float(c >> s & 255); }
void tris(const Vtx* v, size_t n) {
    g_tris += long(n / 3); g_verts += long(n);
    if (!g_draw) return;
    for (size_t t = 0; t + 2 < n; t += 3) {
        const Vtx* q = v + t;
        float x[3], y[3];
        for (int i = 0; i < 3; i++) { x[i] = q[i].x * S; y[i] = q[i].y * S; }
        raster(x, y, [&](int i, int j, float a, float b, float c) {
            auto m = [&](int s) { return ch(q[0].c, s) * a + ch(q[1].c, s) * b + ch(q[2].c, s) * c; };
            px(i, j, m(0), m(8), m(16), m(24) / 255);
        });
    }
}
void tex_tris(Tex* T, const TVtx* v, size_t n, uint32_t tint) {
    g_tris += long(n / 3); g_verts += long(n);
    if (!g_draw) return;
    auto at = [&](int x, int y, float* o) {
        x = std::min(std::max(x, 0), T->w - 1); y = std::min(std::max(y, 0), T->h - 1);
        if (T->fmt == A8) { o[0] = o[1] = o[2] = 255; o[3] = T->px[y * T->stride + x]; return; }
        const uint8_t* p = T->px + y * T->stride + x * 4;
        o[0] = p[0]; o[1] = p[1]; o[2] = p[2]; o[3] = T->fmt == VIDEO ? 255 : p[3];
    };
    for (size_t t = 0; t + 2 < n; t += 3) {
        const TVtx* q = v + t;
        float x[3], y[3];
        for (int i = 0; i < 3; i++) { x[i] = q[i].x * S; y[i] = q[i].y * S; }
        raster(x, y, [&](int i, int j, float a, float b, float c) {
            float u = (q[0].u * a + q[1].u * b + q[2].u * c) * T->w - .5f, w = (q[0].v * a + q[1].v * b + q[2].v * c) * T->h - .5f;
            int iu = int(std::floor(u)), iv = int(std::floor(w));
            float fu = u - iu, fv = w - iv, s[4][4], r[4];
            at(iu, iv, s[0]); at(iu + 1, iv, s[1]); at(iu, iv + 1, s[2]); at(iu + 1, iv + 1, s[3]);
            for (int k = 0; k < 4; k++) r[k] = (s[0][k] * (1 - fu) + s[1][k] * fu) * (1 - fv) + (s[2][k] * (1 - fu) + s[3][k] * fu) * fv;
            px(i, j, r[0] * ch(tint, 0) / 255, r[1] * ch(tint, 8) / 255, r[2] * ch(tint, 16) / 255, r[3] / 255 * ch(tint, 24) / 255);
        });
    }
}
Tex* create(int w, int h, Fmt f) { auto* t = new Tex; t->w = w; t->h = h; t->fmt = f; t->stride = w * (f == A8 ? 1 : 4); t->px = (uint8_t*)calloc(1, size_t(t->stride * h)); return t; }
void destroy(Tex* t) { free(t->px); delete t; }
void dump(const char* path) {
    std::vector<uint8_t> o(size_t(W * H * 3));
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) for (int c = 0; c < 3; c++) {
        float s = 0;
        for (int j = 0; j < S; j++) for (int i = 0; i < S; i++) s += fb[size_t((y * S + j) * SW + x * S + i) * 3 + size_t(c)];
        o[size_t(y * W + x) * 3 + size_t(c)] = uint8_t(std::min(255.f, std::max(0.f, s / (S * S) + .5f)));
    }
    FILE* f = fopen(path, "wb");
    fprintf(f, "P6 %d %d 255\n", W, H);
    fwrite(o.data(), 1, o.size(), f);
    fclose(f);
}
}
