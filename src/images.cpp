#include "images.h"
#include "api.h"
#include "plat.h"
#include <jpeglib.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <csetjmp>
#include <cstdio>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace images {
static constexpr size_t MAX_TEX = 48;
static constexpr int THREADS = 2, MAX_JPEG = 6 << 20;
struct Pixels { int w = 0, h = 0; std::vector<uint8_t> d; };
struct Entry { gfx::Tex* tex = nullptr; enum { WAIT, BUSY, DONE, BAD } st = WAIT; uint64_t used = 0; Pixels px; double retry = 0; };
static std::mutex m;
static std::unordered_map<std::string, Entry> map_;
static std::atomic<bool> quit{false};
static plat::Thread th[THREADS];
static uint64_t frame_no = 1;

struct JErr { jpeg_error_mgr mgr; jmp_buf jb; };
static bool decode(const std::string& j, Pixels& out) {
    jpeg_decompress_struct c;
    JErr e;
    std::vector<uint8_t> row(6000 * 3); // sized before setjmp
    c.err = jpeg_std_error(&e.mgr);
    e.mgr.error_exit = [](j_common_ptr p) { longjmp(((JErr*)p->err)->jb, 1); };
    e.mgr.output_message = [](j_common_ptr) {};
    if (setjmp(e.jb)) { jpeg_destroy_decompress(&c); return false; }
    jpeg_create_decompress(&c);
    jpeg_mem_src(&c, (const unsigned char*)j.data(), (unsigned long)j.size());
    jpeg_read_header(&c, TRUE);
    if (!c.image_width || c.image_width > 6000 || c.image_height > 6000) { jpeg_destroy_decompress(&c); return false; }
    c.scale_num = 1;
    for (c.scale_denom = 1; c.scale_denom < 8 && c.image_width / (c.scale_denom * 2) >= 200; c.scale_denom *= 2) {}
    c.out_color_space = JCS_RGB;
    jpeg_start_decompress(&c);
    int w = out.w = int(c.output_width), h = out.h = int(c.output_height);
    out.d.resize(size_t(w) * size_t(h) * 4);
    while (int(c.output_scanline) < h) {
        uint8_t* o = &out.d[size_t(c.output_scanline) * size_t(w) * 4];
        JSAMPROW r = row.data();
        jpeg_read_scanlines(&c, &r, 1);
        for (int x = 0; x < w; x++) { o[x * 4] = r[x * 3]; o[x * 4 + 1] = r[x * 3 + 1]; o[x * 4 + 2] = r[x * 3 + 2]; o[x * 4 + 3] = 255; }
    }
    jpeg_finish_decompress(&c);
    jpeg_destroy_decompress(&c);
    float R = w * .09f; // bake anti-aliased rounded corners into alpha
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        float dx = std::max(R - (x + .5f), (x + .5f) - (w - R)), dy = std::max(R - (y + .5f), (y + .5f) - (h - R));
        if (dx > 0 && dy > 0) out.d[size_t(y * w + x) * 4 + 3] = uint8_t(255 * std::min(1.f, std::max(0.f, R - std::sqrt(dx * dx + dy * dy) + .5f)));
    }
    return true;
}
static std::string cache_file(const std::string& path) {
    uint64_t h = 1469598103934665603ull;
    for (unsigned char c : path) h = (h ^ c) * 1099511628211ull;
    char b[40];
    snprintf(b, sizeof b, "cache/%08x%08x.jpg", unsigned(h >> 32), unsigned(h));
    return plat::data_path(b);
}
static void worker() {
    Http http;
    while (!quit) {
        std::string path;
        {
            std::lock_guard<std::mutex> l(m);
            uint64_t best = 0;
            for (auto& kv : map_) if (kv.second.st == Entry::WAIT && kv.second.used >= best && kv.second.used + 20 > frame_no) { best = kv.second.used; path = kv.first; }
            if (!path.empty()) map_[path].st = Entry::BUSY;
        }
        if (path.empty()) { plat::sleep_ms(15); continue; }
        std::string file = cache_file(path), body;
        Pixels px;
        bool ok = false;
        if (FILE* f = fopen(file.c_str(), "rb")) {
            char buf[16384];
            for (size_t n; (n = fread(buf, 1, sizeof buf, f)) > 0 && body.size() < MAX_JPEG;) body.append(buf, n);
            fclose(f);
            ok = decode(body, px);
        }
        if (!ok) {
            body.clear();
            ok = http.get(media_url(path), [&](const uint8_t* p, size_t n) { if (body.size() < MAX_JPEG) body.append((const char*)p, n); }, [] { return quit.load(); }) && decode(body, px);
            if (ok) if (FILE* f = fopen(file.c_str(), "wb")) {
                bool w = fwrite(body.data(), 1, body.size(), f) == body.size();
                fclose(f);
                if (!w) remove(file.c_str());
            }
        }
        std::lock_guard<std::mutex> l(m);
        Entry& e = map_[path];
        e.st = ok ? Entry::DONE : Entry::BAD;
        e.px = std::move(px);
        e.retry = plat::now() + 15;
    }
}
void init() { quit = false; for (auto& t : th) t = plat::thread_start("kawaii_img", 0, 2, worker); }
void shutdown() {
    quit = true;
    for (auto& t : th) if (t) { plat::thread_join(t); t = nullptr; }
    for (auto& kv : map_) if (kv.second.tex) gfx::destroy(kv.second.tex);
    map_.clear();
}
gfx::Tex* get(const std::string& p) {
    if (p.empty()) return nullptr;
    std::lock_guard<std::mutex> l(m);
    Entry& e = map_[p];
    e.used = frame_no;
    if (e.st == Entry::BAD && plat::now() > e.retry) e.st = Entry::WAIT;
    return e.tex;
}
bool failed(const std::string& p) { std::lock_guard<std::mutex> l(m); auto i = map_.find(p); return p.empty() || (i != map_.end() && i->second.st == Entry::BAD); }
int pending() { std::lock_guard<std::mutex> l(m); int n = 0; for (auto& kv : map_) n += kv.second.st == Entry::WAIT || kv.second.st == Entry::BUSY || !kv.second.px.d.empty(); return n; }
void tick() {
    std::lock_guard<std::mutex> l(m);
    frame_no++;
    int uploads = 0;
    size_t live = 0;
    for (auto& kv : map_) {
        Entry& e = kv.second;
        if (!e.px.d.empty() && uploads < 2) {
            e.tex = gfx::create(e.px.w, e.px.h, gfx::RGBA);
            if (e.tex) for (int y = 0; y < e.px.h; y++) std::copy_n(&e.px.d[size_t(y * e.px.w) * 4], size_t(e.px.w) * 4, e.tex->px + y * e.tex->stride);
            else e.st = Entry::BAD;
            e.px = Pixels();
            uploads++;
        }
        live += e.tex != nullptr;
    }
    while (live > MAX_TEX) { // least recently drawn first
        auto old = map_.end();
        for (auto i = map_.begin(); i != map_.end(); ++i) if (i->second.tex && (old == map_.end() || i->second.used < old->second.used)) old = i;
        if (old == map_.end() || old->second.used + 2 >= frame_no) break;
        gfx::destroy(old->second.tex);
        map_.erase(old);
        live--;
    }
    if (map_.size() > 600) for (auto i = map_.begin(); i != map_.end();) i = !i->second.tex && i->second.st != Entry::BUSY && i->second.px.d.empty() && i->second.used + 600 < frame_no ? map_.erase(i) : std::next(i);
}
}
