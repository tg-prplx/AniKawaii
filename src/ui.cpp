#include "ui.h"
#include "plat.h"
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_MULTIPLE_MASTERS_H
#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>

namespace ui {
static constexpr float PI = 3.14159265f;
static constexpr int ATLAS = 1024;

uint32_t PINK, PINK2, LILAC, GRAD, PINK_D, PINK_L, LILAC_L, INK, INK2, SURF, SURF2, ROW, BG0, BG1;
static bool dark_;
static uint32_t mix(uint32_t a, uint32_t b, float t);
void set_dark(bool d) {
    dark_ = d;
    PINK = d ? 0x6C7BE8 : 0xFF6FA5;   PINK2 = d ? 0x7F8CF0 : 0xFF9AC0;  LILAC = d ? 0x5F6685 : 0xB79CF0;   GRAD = d ? 0x5867D0 : 0xC7A2F5;
    PINK_D = d ? 0xA3AEFF : 0xE84E8A; PINK_L = d ? 0x363C5C : 0xFFD3E4; LILAC_L = d ? 0x2B3047 : 0xE9DFFF;
    INK = d ? 0xECEEF6 : 0x54365C;    INK2 = d ? 0x9AA0B8 : 0x927299;
    SURF = d ? 0x232634 : 0xFFFFFF;   SURF2 = d ? 0x1D202C : 0xFFF4F9;  ROW = d ? 0x2B2F40 : 0xFFF0F6;
    BG0 = d ? 0x171922 : 0xFFE6F0;    BG1 = d ? 0x12131B : 0xE8E0FF;
}
bool dark() { return dark_; }
uint32_t bg_at(float y) { return mix(BG0, BG1, y / gfx::H); }
uint32_t tint(uint32_t a) { return mix(a, dark_ ? 0xFFFFFF : 0x35184A, dark_ ? .45f : .42f); }
static FT_Library lib;
static FT_Face face[2];
static gfx::Tex* atlas;
static int ax, ay, arow;
static bool atlas_full;
struct Glyph { short x, y, w, h, l, t; float adv; };
static std::unordered_map<uint64_t, Glyph> glyphs;
static std::vector<gfx::Vtx> vb;
static std::vector<gfx::TVtx> tb;

bool init(std::string& err) {
    if (FT_Init_FreeType(&lib)) { err = "FreeType"; return false; }
    const std::string path = plat::asset_path("Nunito.ttf");
    for (int i = 0; i < 2; i++) {
        if (FT_New_Face(lib, path.c_str(), 0, &face[i])) { err = "font"; return false; }
        FT_Fixed w = (i ? 900 : 700) * 65536;
        FT_Set_Var_Design_Coordinates(face[i], 1, &w);
    }
    atlas = gfx::create(ATLAS, ATLAS, gfx::A8);
    if (!atlas) { err = "atlas"; return false; }
    memset(atlas->px, 0, size_t(atlas->stride) * ATLAS);
    return true;
}
void shutdown() {
    if (atlas) gfx::destroy(atlas);
    atlas = nullptr;
    for (auto& f : face) if (f) { FT_Done_Face(f); f = nullptr; }
    if (lib) FT_Done_FreeType(lib);
    lib = nullptr;
}
void begin_frame(double) {
    if (!atlas_full) return;
    glyphs.clear(); // the GPU is idle here, start the atlas over
    memset(atlas->px, 0, size_t(atlas->stride) * ATLAS);
    ax = ay = arow = 0;
    atlas_full = false;
}

static uint32_t next_cp(const char*& p, const char* e) {
    unsigned char c = (unsigned char)*p++;
    if (c < 0x80) return c;
    int n = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    uint32_t v = n ? c & (0x3F >> n) : '?';
    while (n-- && p < e && ((unsigned char)*p & 0xC0) == 0x80) v = v << 6 | ((unsigned char)*p++ & 0x3F);
    return v;
}
static const Glyph* glyph(uint32_t cp, int size, Font f) {
    if (cp == 0xA0) cp = ' ';
    uint64_t key = uint64_t(cp) << 16 | uint64_t(size) << 1 | f;
    auto it = glyphs.find(key);
    if (it != glyphs.end()) return &it->second;
    FT_Face fc = face[f];
    FT_UInt idx = FT_Get_Char_Index(fc, cp);
    if (!idx) {
        if (cp != '?' && cp > 0x20 && cp != 0xFE0F && cp != 0x200B) return glyph('?', size, f);
        return nullptr;
    }
    FT_Set_Pixel_Sizes(fc, 0, FT_UInt(size));
    if (FT_Load_Glyph(fc, idx, FT_LOAD_RENDER | FT_LOAD_NO_HINTING)) return nullptr;
    FT_Bitmap& b = fc->glyph->bitmap;
    int w = int(b.width), h = int(b.rows);
    if (ax + w + 2 > ATLAS) { ax = 0; ay += arow; arow = 0; }
    if (ay + h + 2 > ATLAS) { atlas_full = true; return nullptr; }
    for (int y = 0; y < h; y++) memcpy(atlas->px + (ay + 1 + y) * atlas->stride + ax + 1, b.buffer + y * b.pitch, size_t(w));
    Glyph g{short(ax + 1), short(ay + 1), short(w), short(h), short(fc->glyph->bitmap_left), short(fc->glyph->bitmap_top), fc->glyph->linearHoriAdvance / 65536.f};
    ax += w + 2; arow = std::max(arow, h + 2);
    return &(glyphs[key] = g);
}

float text_w(int size, const std::string& s, Font f) {
    float w = 0;
    for (const char *p = s.data(), *e = p + s.size(); p < e;) if (auto* g = glyph(next_cp(p, e), size, f)) w += g->adv;
    return w;
}
float text(float x, float y, int size, uint32_t col, const std::string& s, Font f) {
    float x0 = x = std::round(x), base = std::round(y + size * 1.0f);
    tb.clear();
    for (const char *p = s.data(), *e = p + s.size(); p < e;) {
        auto* g = glyph(next_cp(p, e), size, f);
        if (!g) continue;
        if (g->w) {
            float l = std::round(x) + g->l, t = base - g->t, r = l + g->w, b = t + g->h, k = 1.f / ATLAS;
            float u0 = g->x * k, v0 = g->y * k, u1 = (g->x + g->w) * k, v1 = (g->y + g->h) * k;
            gfx::TVtx q[6] = {{l, t, u0, v0}, {r, t, u1, v0}, {l, b, u0, v1}, {r, t, u1, v0}, {r, b, u1, v1}, {l, b, u0, v1}};
            tb.insert(tb.end(), q, q + 6);
        }
        x += g->adv;
    }
    if (!tb.empty()) gfx::tex_tris(atlas, tb.data(), tb.size(), col);
    return x - x0;
}
void text_c(float cx, float y, int size, uint32_t col, const std::string& s, Font f) { text(cx - text_w(size, s, f) / 2, y, size, col, s, f); }

std::string fit(const std::string& s, int size, float w, Font f) {
    if (text_w(size, s, f) <= w) return s;
    float acc = text_w(size, "…", f);
    const char *b = s.data(), *p = b, *e = b + s.size();
    while (p < e) {
        const char* q = p;
        auto* g = glyph(next_cp(q, e), size, f);
        acc += g ? g->adv : 0;
        if (acc > w) break;
        p = q;
    }
    std::string r(b, p);
    while (!r.empty() && (r.back() == ' ' || r.back() == ',' || r.back() == ':')) r.pop_back();
    return r + "…";
}
std::vector<std::string> wrap(const std::string& s, int size, float w, size_t maxl, Font f) {
    std::vector<std::string> out;
    std::string cur;
    float cw = 0, space = text_w(size, " ", f);
    bool more = false;
    auto flush = [&] { if (maxl && out.size() == maxl) { more = true; return; } out.push_back(cur); cur.clear(); cw = 0; };
    for (size_t i = 0; i < s.size() && !more;) {
        if (s[i] == '\n') { if (!cur.empty()) flush(); i++; continue; }
        if (s[i] == ' ') { i++; continue; }
        size_t e = s.find_first_of(" \n", i);
        if (e == std::string::npos) e = s.size();
        std::string word = s.substr(i, e - i);
        float ww = text_w(size, word, f);
        if (!cur.empty() && cw + space + ww > w) { flush(); if (more) break; }
        if (!cur.empty()) { cur += ' '; cw += space; }
        cur += word; cw += ww;
        i = e;
    }
    if (!cur.empty() && !more) flush();
    if (more && !out.empty()) {
        std::string& l = out.back();
        while (!l.empty() && (l.back() == '.' || l.back() == ',' || l.back() == ' ')) l.pop_back();
        l = text_w(size, l + "…", f) <= w ? l + "…" : fit(l, size, w - text_w(size, "…", f), f);
    }
    return out;
}

// ---------------------------------------------------------------- shapes
static uint32_t mix(uint32_t a, uint32_t b, float t) {
    uint32_t r = 0;
    for (int i = 0; i < 32; i += 8) r |= uint32_t(float(a >> i & 255) + (float(b >> i & 255) - float(a >> i & 255)) * t + .5f) << i;
    return r;
}
static void out() { if (!vb.empty()) gfx::tris(vb.data(), vb.size()); vb.clear(); }
static void T(gfx::Vtx a, gfx::Vtx b, gfx::Vtx c) { vb.push_back(a); vb.push_back(b); vb.push_back(c); }

void rect(float x, float y, float w, float h, uint32_t a, uint32_t b) {
    T({x, y, a}, {x + w, y, a}, {x, y + h, b}); T({x + w, y, a}, {x + w, y + h, b}, {x, y + h, b}); out();
}
static void rr(float x, float y, float w, float h, float r, uint32_t c0, uint32_t c1, bool horiz) {
    if (w <= 0 || h <= 0) return;
    r = std::min(r, std::min(w, h) / 2);
    auto V = [&](float px, float py) -> gfx::Vtx { float t = horiz ? (px - x) / w : (py - y) / h; return {px, py, c0 == c1 ? c0 : mix(c0, c1, std::min(1.f, std::max(0.f, t)))}; };
    int n = r < 6 ? 4 : r < 20 ? 7 : 12;
    gfx::Vtx c = V(x + w / 2, y + h / 2), first{}, prev{};
    for (int q = 0; q < 4; q++) {
        float cx = q == 0 || q == 3 ? x + w - r : x + r, cy = q < 2 ? y + h - r : y + r;
        for (int i = 0; i <= n; i++) {
            float a = (q + float(i) / n) * PI / 2;
            gfx::Vtx v = V(cx + std::cos(a) * r, cy + std::sin(a) * r);
            if (q || i) T(c, prev, v); else first = v;
            prev = v;
        }
    }
    T(c, prev, first);
    out();
}
void rrect(float x, float y, float w, float h, float r, uint32_t a, uint32_t b) { rr(x, y, w, h, r, a, b, false); }
void hgrad(float x, float y, float w, float h, float r, uint32_t a, uint32_t b) { rr(x, y, w, h, r, a, b, true); }
void shadow(float x, float y, float w, float h, float r, float k) {
    for (int i = 4; i >= 1; i--) rrect(x - i * 1.5f, y - i * 1.5f + 4, w + i * 3, h + i * 3, r + i * 1.5f, dark_ ? rgba(0x000000, .07f * k) : rgba(0xB0508A, .045f * k));
}
void ellipse(float cx, float cy, float rx, float ry, uint32_t c, float rot) {
    int n = std::max(rx, ry) < 5 ? 12 : std::max(rx, ry) < 20 ? 22 : 40;
    float s = std::sin(rot), k = std::cos(rot);
    auto P = [&](int i) -> gfx::Vtx { float a = 2 * PI * i / n, x = std::cos(a) * rx, y = std::sin(a) * ry; return {cx + x * k - y * s, cy + x * s + y * k, c}; };
    for (int i = 0; i < n; i++) T({cx, cy, c}, P(i), P(i + 1));
    out();
}
void tri(float a, float b, float c, float d, float e, float f, uint32_t col) { T({a, b, col}, {c, d, col}, {e, f, col}); out(); }
static void stroke(const float* p, int n, float th, uint32_t c) { // polyline with shared joints and round caps
    float h = th / 2;
    gfx::Vtx l{}, r{};
    for (int i = 0; i < n; i++) {
        int a = std::max(0, i - 1), b = std::min(n - 1, i + 1);
        float dx = p[b * 2] - p[a * 2], dy = p[b * 2 + 1] - p[a * 2 + 1], len = std::sqrt(dx * dx + dy * dy);
        if (len < 1e-4f) len = 1;
        dx *= h / len; dy *= h / len;
        gfx::Vtx nl{p[i * 2] - dy, p[i * 2 + 1] + dx, c}, nr{p[i * 2] + dy, p[i * 2 + 1] - dx, c};
        if (i) { T(l, r, nl); T(r, nr, nl); }
        l = nl; r = nr;
    }
    out();
    if (th > 1.5f) { circle(p[0], p[1], h, c); circle(p[n * 2 - 2], p[n * 2 - 1], h, c); }
}
void line(float x0, float y0, float x1, float y1, float th, uint32_t c) { float p[4] = {x0, y0, x1, y1}; stroke(p, 2, th, c); }
void arc(float cx, float cy, float r, float th, float a0, float a1, uint32_t c) {
    float p[66];
    int n = std::min(32, std::max(6, int(std::fabs(a1 - a0) * std::sqrt(r) * 2.2f)));
    for (int i = 0; i <= n; i++) { float a = a0 + (a1 - a0) * i / n; p[i * 2] = cx + std::cos(a) * r; p[i * 2 + 1] = cy + std::sin(a) * r; }
    stroke(p, n + 1, th, c);
}
void heart(float cx, float cy, float s, uint32_t c) {
    auto P = [&](int i) -> gfx::Vtx {
        float a = 2 * PI * i / 32, q = std::sin(a);
        return {cx + s * q * q * q, cy - s * (13 * std::cos(a) - 5 * std::cos(2 * a) - 2 * std::cos(3 * a) - std::cos(4 * a)) / 16.f, c};
    };
    for (int i = 0; i < 32; i++) T({cx, cy, c}, P(i), P(i + 1));
    out();
}
void mark(float cx, float cy, float s, uint32_t c) { if (dark_) circle(cx, cy, s * .62f, c); else heart(cx, cy, s, c); }
void star(float cx, float cy, float r, uint32_t c, float rot) {
    auto P = [&](int i) -> gfx::Vtx { float a = rot - PI / 2 + i * PI / 5, q = i & 1 ? r * .52f : r; return {cx + std::cos(a) * q, cy + std::sin(a) * q, c}; };
    for (int i = 0; i < 10; i++) T({cx, cy, c}, P(i), P(i + 1));
    out();
}
void petal(float cx, float cy, float s, float rot, uint32_t c) {
    static const float q[9][2] = {{0, 1}, {-.5f, .45f}, {-.62f, -.2f}, {-.35f, -.85f}, {0, -.6f}, {.35f, -.85f}, {.62f, -.2f}, {.5f, .45f}, {0, 1}};
    float sn = std::sin(rot) * s, cs = std::cos(rot) * s;
    auto P = [&](int i) -> gfx::Vtx { return {cx + q[i][0] * cs - q[i][1] * sn, cy + q[i][0] * sn + q[i][1] * cs, c}; };
    for (int i = 0; i < 8; i++) T({cx, cy, c}, P(i), P(i + 1));
    out();
}
void image(gfx::Tex* t, float x, float y, float w, float h, float a, float u0, float v0, float u1, float v1) {
    gfx::TVtx q[6] = {{x, y, u0, v0}, {x + w, y, u1, v0}, {x, y + h, u0, v1}, {x + w, y, u1, v0}, {x + w, y + h, u1, v1}, {x, y + h, u0, v1}};
    gfx::tex_tris(t, q, 6, rgba(WHITE, a));
}

// ---------------------------------------------------------------- mascot
static void ear(float bx, float by, float w, float h, float lean, uint32_t outer, uint32_t inner) {
    float tx = bx + lean, ty = by - h;
    tri(bx - w / 2, by, bx + w / 2, by, tx, ty, outer);
    line(bx - w / 2, by, tx, ty, w * .16f, outer);
    line(bx + w / 2, by, tx, ty, w * .16f, outer);
    tri(bx - w * .26f, by, bx + w * .26f, by, bx + lean * .8f, by - h * .72f, inner);
}
void cat(float cx, float cy, float r, Mood m, double t) {
    cy += float(std::sin(t * 2.2)) * r * .03f;
    uint32_t fur = rgba(0xFFFDFE), line_c = rgba(0x54365C), blush = rgba(0xFF9DC0, .75f), inner = rgba(0xFFB0CD);
    float tw = m == HAPPY || m == LOVE ? float(std::max(0., std::sin(t * 3.1) - .8)) * r * .4f : 0;
    float droop = m == SAD ? r * .22f : 0;
    float o = std::max(1.5f, r * .06f); // soft outline keeps the white fur readable on white
    uint32_t edge = rgba(0xF3A9CB);
    ear(cx - r * .62f, cy - r * .48f, r * .72f + o * 2, r * .78f - droop + o * 1.4f, -r * .2f - tw - droop, edge, edge);
    ear(cx + r * .62f, cy - r * .48f, r * .72f + o * 2, r * .78f - droop + o * 1.4f, r * .2f + droop, edge, edge);
    ellipse(cx, cy, r * 1.12f + o, r * .92f + o, edge);
    ear(cx - r * .62f, cy - r * .48f, r * .72f, r * .78f - droop, -r * .2f - tw - droop, fur, inner);
    ear(cx + r * .62f, cy - r * .48f, r * .72f, r * .78f - droop, r * .2f + droop, fur, inner);
    ellipse(cx, cy, r * 1.12f, r * .92f, fur);
    ellipse(cx - r * .68f, cy + r * .27f, r * .2f, r * .12f, blush);
    ellipse(cx + r * .68f, cy + r * .27f, r * .2f, r * .12f, blush);
    float ex = r * .42f, ey = cy + r * .02f, th = std::max(1.6f, r * .085f);
    bool blink = std::fmod(t, 4.1) < .13;
    for (int s = -1; s <= 1; s += 2) {
        float x = cx + s * ex;
        if (m == LOVE) heart(x, ey, r * .23f * (1 + .1f * float(std::sin(t * 6))), rgba(PINK_D));
        else if (m == SLEEPY) arc(x, ey - r * .06f, r * .17f, th, .25f, PI - .25f, line_c);
        else if (blink || (m == WINK && s > 0)) arc(x, ey + r * .1f, r * .17f, th, PI + .25f, 2 * PI - .25f, line_c);
        else {
            ellipse(x, ey, r * .165f, r * .22f, line_c);
            circle(x - r * .05f, ey - r * .08f, r * .07f, rgba(WHITE));
            circle(x + r * .06f, ey + r * .08f, r * .035f, rgba(WHITE));
            if (m == SAD) { ellipse(x + s * r * .12f, ey + r * .3f, r * .06f, r * .1f, rgba(0x8CD3FF)); }
        }
    }
    float my = cy + r * .3f, mr = r * .1f;
    ellipse(cx, my - r * .06f, r * .06f, r * .045f, rgba(PINK_D));
    if (m == SAD) arc(cx, my + r * .2f, r * .12f, th * .8f, PI + .4f, 2 * PI - .4f, line_c);
    else { arc(cx - mr, my, mr, th * .8f, .1f, PI - .1f, line_c); arc(cx + mr, my, mr, th * .8f, .1f, PI - .1f, line_c); }
    // bow
    float bx = cx + r * .62f, by = cy - r * .78f, bs = r * .25f;
    ellipse(bx - bs * .8f, by, bs * .85f, bs * .6f, rgba(PINK), .45f);
    ellipse(bx + bs * .8f, by, bs * .85f, bs * .6f, rgba(PINK), -.1f);
    circle(bx, by, bs * .42f, rgba(PINK_D));
    if (m == SLEEPY) for (int i = 0; i < 3; i++) {
        float p = float(std::fmod(t * .5 + i / 3., 1.));
        int sz = int(r * (.26f + .2f * p));
        if (sz > 7) text(cx + r * (1.05f + p * .5f), cy - r * (.5f + p * 1.1f), sz, rgba(LILAC, std::sin(p * PI)), "z", BLACK);
    }
}
void ears(float x, float y, float w, uint32_t c, double t) {
    float s = w * .24f, tw = float(std::max(0., std::sin(t * 2.7) - .85)) * s;
    ear(x + w * .2f, y + 5, s, s * .9f, -s * .18f - tw, c, rgba(PINK_L));
    ear(x + w * .8f, y + 5, s, s * .9f, s * .18f + tw, c, rgba(PINK_L));
}
void moon(float cx, float cy, float r, uint32_t c, uint32_t bg) { circle(cx, cy, r, c); circle(cx + r * .48f, cy - r * .3f, r * .82f, bg); }
void sun(float cx, float cy, float r, uint32_t c) {
    circle(cx, cy, r * .58f, c);
    for (int i = 0; i < 8; i++) { float a = i * PI / 4, s = std::sin(a), k = std::cos(a); line(cx + k * r * .85f, cy + s * r * .85f, cx + k * r * 1.1f, cy + s * r * 1.1f, r * .2f, c); }
}

// ---------------------------------------------------------------- pad icons
float pad(float x, float cy, Pad b, float s) {
    uint32_t w = rgba(WHITE), lr = rgba(dark_ ? 0x4A5068 : 0x8A6C96);
    float th = s * .2f, q = s * .42f;
    if (b == P_OK || b == P_BACK) b = (b == P_OK) == plat::ok_is_cross() ? P_OK : P_BACK; // P_OK draws the cross
    if (b == P_L || b == P_R || b == P_START) {
        std::string l = b == P_L ? "L" : b == P_R ? "R" : "START";
        float wd = text_w(int(s * 1.35f), l, BLACK) + s * 1.3f;
        rrect(x, cy - s * .9f, wd, s * 1.8f, s * .6f, lr);
        text(x + s * .65f, cy - s * .88f, int(s * 1.35f), w, l, BLACK);
        return wd;
    }
    float cx = x + s;
    static const uint32_t col[4] = {0x8FA8F5, 0xFF7F8F, 0xF08FD0, 0x62CDB0};
    circle(cx, cy, s, b == P_DPAD ? lr : rgba(col[b]));
    if (b == P_OK) { line(cx - q, cy - q, cx + q, cy + q, th, w); line(cx - q, cy + q, cx + q, cy - q, th, w); }
    else if (b == P_BACK) arc(cx, cy, s * .5f, th, 0, 2 * PI, w);
    else if (b == P_SQ) { line(cx - q, cy - q, cx + q, cy - q, th, w); line(cx + q, cy - q, cx + q, cy + q, th, w); line(cx + q, cy + q, cx - q, cy + q, th, w); line(cx - q, cy + q, cx - q, cy - q, th, w); }
    else if (b == P_TRI) { float k = s * .5f; line(cx, cy - k, cx + k * .95f, cy + k * .65f, th, w); line(cx + k * .95f, cy + k * .65f, cx - k * .95f, cy + k * .65f, th, w); line(cx - k * .95f, cy + k * .65f, cx, cy - k, th, w); }
    else { line(cx - q * 1.2f, cy, cx + q * 1.2f, cy, th * 1.7f, w); line(cx, cy - q * 1.2f, cx, cy + q * 1.2f, th * 1.7f, w); }
    return s * 2;
}
float hint(float x, float cy, Pad b, const std::string& l, uint32_t col) {
    float w = pad(x, cy, b);
    return w + 7 + text(x + w + 7, cy - 11, 17, col, l) + 20;
}
float hint_w(Pad b, const std::string& l) {
    float w = b == P_L || b == P_R || b == P_START ? text_w(14, b == P_L ? "L" : b == P_R ? "R" : "START", BLACK) + 14.3f : 22;
    return w + 7 + text_w(17, l) + 20;
}

void background(double t, bool petals) {
    using gfx::W; using gfx::H;
    rect(0, 0, W, H, rgba(BG0), rgba(BG1));
    if (dark_) return;
    for (int i = 0; i < 7; i++) { // soft clouds
        float x = std::fmod(i * 173.f + float(t) * (3 + i % 3), W + 240.f) - 120, y = 90 + (i * 97) % 420;
        circle(x, y, 60 + (i * 31) % 50, rgba(WHITE, .22f));
    }
    if (!petals) return;
    for (int i = 0; i < 8; i++) {
        float sp = 16 + (i * 7) % 15, y = std::fmod(i * 83.f + float(t) * sp, H + 40.f) - 20;
        float x = std::fmod(i * 127.f + float(t) * 9 + std::sin(float(t) * .7f + i) * 26, W + 40.f) - 20;
        petal(x, y, 6 + i % 5, float(t) * (.4f + i % 4 * .15f) + i, rgba(i % 3 ? 0xFFA9C9 : 0xFFFFFF, .6f));
    }
}
}
