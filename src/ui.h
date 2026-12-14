// Drawing toolkit: text, rounded shapes, icons, the cat and the sakura petals.
#pragma once
#include "gfx.h"
#include <string>
#include <vector>

namespace ui {
using gfx::rgba;
// Light theme = kawaii. Dark theme = discreet: calm colours, no cat, ears, hearts or petals.
constexpr uint32_t MINT = 0x6FD6BE, LEMON = 0xFFC857, WHITE = 0xFFFFFF;
extern uint32_t PINK, PINK2, LILAC, GRAD, PINK_D, PINK_L, LILAC_L, INK, INK2, SURF, SURF2, ROW, BG0, BG1;
void set_dark(bool dark);
bool dark();
uint32_t bg_at(float y); // background colour at a given height
uint32_t tint(uint32_t accent); // readable text colour on a surface tinted with the accent

bool init(std::string& err);
void shutdown();
void begin_frame(double t);

enum Font { BOLD, BLACK };
float text(float x, float y, int size, uint32_t col, const std::string& s, Font f = BOLD); // y = top of the line; returns width
float text_w(int size, const std::string& s, Font f = BOLD);
void text_c(float cx, float y, int size, uint32_t col, const std::string& s, Font f = BOLD);
std::string fit(const std::string& s, int size, float w, Font f = BOLD); // ellipsis
std::vector<std::string> wrap(const std::string& s, int size, float w, size_t max_lines = 0, Font f = BOLD);

void rect(float x, float y, float w, float h, uint32_t top, uint32_t bottom);
inline void rect(float x, float y, float w, float h, uint32_t c) { rect(x, y, w, h, c, c); }
void rrect(float x, float y, float w, float h, float r, uint32_t top, uint32_t bottom);
inline void rrect(float x, float y, float w, float h, float r, uint32_t c) { rrect(x, y, w, h, r, c, c); }
void hgrad(float x, float y, float w, float h, float r, uint32_t left, uint32_t right);
void shadow(float x, float y, float w, float h, float r, float strength = 1);
void ellipse(float cx, float cy, float rx, float ry, uint32_t c, float rot = 0);
inline void circle(float cx, float cy, float r, uint32_t c) { ellipse(cx, cy, r, r, c); }
void line(float x0, float y0, float x1, float y1, float th, uint32_t c);
void arc(float cx, float cy, float r, float th, float a0, float a1, uint32_t c);
void tri(float x0, float y0, float x1, float y1, float x2, float y2, uint32_t c);
void heart(float cx, float cy, float s, uint32_t c);
void mark(float cx, float cy, float s, uint32_t c); // heart, or a plain dot in the dark theme
void star(float cx, float cy, float r, uint32_t c, float rot = 0);
void petal(float cx, float cy, float s, float rot, uint32_t c);
void image(gfx::Tex* t, float x, float y, float w, float h, float alpha = 1, float u0 = 0, float v0 = 0, float u1 = 1, float v1 = 1);

enum Mood { HAPPY, SLEEPY, SAD, LOVE, WINK };
void cat(float cx, float cy, float r, Mood m, double t);
void ears(float x, float y, float w, uint32_t c, double t); // ears on top of a card
void moon(float cx, float cy, float r, uint32_t c, uint32_t bg);
void sun(float cx, float cy, float r, uint32_t c);

enum Pad { P_OK, P_BACK, P_SQ, P_TRI, P_L, P_R, P_DPAD, P_START };
float pad(float x, float cy, Pad b, float s = 11);                      // returns width
float hint(float x, float cy, Pad b, const std::string& label, uint32_t col); // icon + label, returns advance
float hint_w(Pad b, const std::string& label);
void background(double t, bool petals = true);
}
