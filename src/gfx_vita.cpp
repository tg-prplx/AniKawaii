#include "gfx.h"
#include <vita2d.h>
#include <cstring>

namespace gfx {
bool init() {
    if (vita2d_init_advanced_with_msaa(4 * 1024 * 1024, SCE_GXM_MULTISAMPLE_4X) < 0) return false;
    vita2d_set_clear_color(RGBA8(0, 0, 0, 255));
    vita2d_set_vblank_wait(1);
    return true;
}
void shutdown() { vita2d_wait_rendering_done(); vita2d_fini(); }
void begin() {
    // The vertex pool, the glyph atlas and video textures are all reused, so the GPU has to be idle.
    vita2d_wait_rendering_done();
    vita2d_start_drawing();
    vita2d_clear_screen();
}
void end() {
    vita2d_end_drawing();
    vita2d_common_dialog_update();
    vita2d_swap_buffers();
}
void tris(const Vtx* v, size_t n) {
    auto* o = (vita2d_color_vertex*)vita2d_pool_memalign(unsigned(n * sizeof(vita2d_color_vertex)), sizeof(vita2d_color_vertex));
    if (!o) return;
    for (size_t i = 0; i < n; i++) o[i] = {v[i].x, v[i].y, .5f, v[i].c};
    vita2d_draw_array(SCE_GXM_PRIMITIVE_TRIANGLES, o, n);
}
void tex_tris(Tex* t, const TVtx* v, size_t n, uint32_t tint) {
    auto* o = (vita2d_texture_vertex*)vita2d_pool_memalign(unsigned(n * sizeof(vita2d_texture_vertex)), sizeof(vita2d_texture_vertex));
    if (!o) return;
    for (size_t i = 0; i < n; i++) o[i] = {v[i].x, v[i].y, .5f, v[i].u, v[i].v};
    vita2d_draw_array_textured((vita2d_texture*)t->priv, SCE_GXM_PRIMITIVE_TRIANGLES, o, n, tint);
}
Tex* create(int w, int h, Fmt f) {
    SceGxmTextureFormat g = f == RGBA ? SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR : SCE_GXM_TEXTURE_FORMAT_U8_R111;
    // NV12 = w*h luma + w*h/2 chroma: allocated as a taller 8-bit texture, then described to the GPU as BT.709 YUV.
    vita2d_texture* v = vita2d_create_empty_texture_format(unsigned(w), unsigned(f == VIDEO ? h * 3 / 2 : h), g);
    if (!v) return nullptr;
    if (f == VIDEO && sceGxmTextureInitLinear(&v->gxm_tex, vita2d_texture_get_datap(v), SCE_GXM_TEXTURE_FORMAT_YVU420P2_CSC1, unsigned(w), unsigned(h), 0) < 0) {
        vita2d_free_texture(v);
        return nullptr;
    }
    vita2d_texture_set_filters(v, SCE_GXM_TEXTURE_FILTER_LINEAR, SCE_GXM_TEXTURE_FILTER_LINEAR);
    auto* t = new Tex;
    t->w = w; t->h = h; t->fmt = f;
    t->stride = f == VIDEO ? w : int(vita2d_texture_get_stride(v));
    t->px = (uint8_t*)vita2d_texture_get_datap(v);
    t->priv = v;
    return t;
}
void destroy(Tex* t) { if (t) { vita2d_free_texture((vita2d_texture*)t->priv); delete t; } }
}
