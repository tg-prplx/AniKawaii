// Core checks: JSON, URLs, demuxer against ffprobe reference, live API, real playback with seeks.
#include "../src/api.h"
#include "../src/json.h"
#include "../src/player.h"
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
namespace gfx { // headless textures
Tex* create(int w, int h, Fmt f) { auto* t = new Tex; t->w = w; t->h = h; t->fmt = f; t->stride = w * (f == A8 ? 1 : 4); t->px = (uint8_t*)calloc(1, size_t(t->stride * h)); return t; }
void destroy(Tex* t) { free(t->px); delete t; }
}
#include <atomic>
extern std::atomic<double> g_host_peak; extern std::atomic<long> g_host_blocks;
static int bad = 0;
#define CHECK(c, ...) do { bool ok_ = (c); if (!ok_) bad++; printf("%s ", ok_ ? "ok  " : "FAIL"); printf(__VA_ARGS__); puts(""); } while (0)
static bool run(Player& p, double sec, double until = 1e9) {
    double t0 = plat::now(); SpsInfo s;
    while (plat::now() - t0 < sec) { p.frame(s); if (p.state() == Player::FAILED || p.state() == Player::ENDED) return false; if (p.state() == Player::PLAYING && p.pos() >= until) return true; plat::sleep_ms(16); }
    return true;
}
static double wait_play(Player& p) { double t0 = plat::now(); SpsInfo s; while (p.state() == Player::LOADING && plat::now() - t0 < 30) { p.frame(s); plat::sleep_ms(16); } return plat::now() - t0; }
int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    Json j;
    CHECK(Json::parse(R"({"a":[1,-2.5e1,null,true],"s":"П😀\n\"x\/"})", j) && j["a"].at(1).n == -25 && j["s"].s == "П😀\n\"x/", "json unicode + numbers");
    for (const char* b : {"", "{", "[1,", "{\"a\":}", "\"\\u12", "[1]x", "nul", "{\"a\" 1}", "-"}) CHECK(!Json::parse(b, j), "json rejects %s", b);
    CHECK(!Json::parse(std::string(100000, '['), j), "json depth limit");
    CHECK(Json::parse(Json::quote("a\"\\\n\tя"), j) && j.s == "a\"\\\n\tя", "json quote roundtrip");
    CHECK(resolve_url("https://h.x/a/b.m3u8?q=/z", "c.ts") == "https://h.x/a/c.ts", "relative url");
    CHECK(resolve_url("https://h.x/a/b", "/c.ts") == "https://h.x/c.ts", "rooted url");
    auto m = parse_m3u8("#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=1\nlow/i.m3u8\n", "https://h/x.m3u8");
    CHECK(m.variant == "https://h/low/i.m3u8" && m.segs.empty(), "master playlist");
    for (int a = 1; a < argc; a++) {
        std::ifstream f(argv[a], std::ios::binary);
        std::vector<uint8_t> d{std::istreambuf_iterator<char>(f), {}};
        for (size_t step : {size_t(7), size_t(188), size_t(1000), d.size()}) {
            TsDemux x; int v = 0, au = 0; SpsInfo s; bool sps = false; int64_t lv = -1, la = -1; bool mono = true;
            x.on_video = [&](AU&& u) { if (!v) sps = find_sps(u.data.data(), u.data.size(), s); v++; if (u.dts <= lv) mono = false; lv = u.dts; };
            x.on_audio = [&](AU&& u) { au++; if (u.pts <= la) mono = false; la = u.pts; };
            for (size_t i = 0; i < d.size(); i += step) x.feed(&d[i], std::min(step, d.size() - i));
            x.flush();
            CHECK(sps && mono, "demux %s step %zu: video=%d audio=%d %dx%d coded %dx%d refs=%d sar=%d:%d %dHz %dch", argv[a], step, v, au, s.w, s.h, s.coded_w, s.coded_h, s.refs, s.sar_w, s.sar_h, x.audio.rate, x.audio.channels);
        }
        srand(1); // corrupted input must not crash
        for (int k = 0; k < 40; k++) { auto c = d; for (int q = 0; q < 3000; q++) c[size_t(rand()) % c.size()] = uint8_t(rand()); TsDemux x; SpsInfo s; x.on_video = [&](AU&& u) { find_sps(u.data.data(), u.data.size(), s); }; x.on_audio = [](AU&&) {}; x.feed(c.data(), c.size()); x.flush(); }
        CHECK(true, "fuzz survived");
    }
    net_global_init();
    Api api; std::vector<Card> c; bool more = false; std::vector<Genre> g;
    CHECK(api.latest(c) && c.size() > 10, "latest: %zu, first \"%s\" %s", c.size(), c.empty() ? "" : c[0].name.c_str(), c.empty() ? "" : c[0].badge.c_str());
    if (c.empty()) printf("     status %ld error %s\n", api.http_status(), api.error.c_str());
    CHECK(api.genres(g) && g.size() > 10, "genres: %zu", g.size());
    { std::vector<Card> r, n, f, d[7]; std::string name; size_t days = 0;
      CHECK(api.recommended(r) && r.size() > 5, "recommended: %zu", r.size());
      r.clear(); CHECK(api.recommended(r, 8452) && r.size() > 5, "similar: %zu", r.size());
      CHECK(api.random(n) && n.size() > 5, "random: %zu", n.size());
      CHECK(api.franchise(10085, f, name) && f.size() >= 2 && f[0].id == 9542, "franchise \"%s\": %zu", name.c_str(), f.size());
      bool ok = api.schedule(d); for (auto& x : d) days += x.size();
      CHECK(ok && days > 10, "schedule: %zu in a week", days); }
    std::vector<Card> k; CatalogQuery q; q.search = "наруто";
    CHECK(api.catalog(q, k, more) && !k.empty(), "search: %zu, \"%s\"", k.size(), k.empty() ? "" : k[0].name.c_str());
    k.clear(); q = {}; q.sort = 1; q.genre = 8; q.page = 2;
    CHECK(api.catalog(q, k, more) && k.size() == 24 && more, "catalog page 2, genre filter: %zu", k.size());
    Release r;
    CHECK(api.release(10339, r) && !r.episodes.empty(), "release: %s, %zu episodes, opening %d..%d", r.name.c_str(), r.episodes.size(), r.episodes.back().op_start, r.episodes.back().op_stop);
    Release none; CHECK(!api.release(99999999, none), "missing release -> \"%s\"", api.error.c_str());
    for (bool hd : {true, false}) {
        printf("-- playback %s\n", hd ? "720p" : "480p");
        Player p;
        p.open(r.episodes[0].url(hd), 0);
        double w = wait_play(p); int d0 = 0;
        CHECK(p.state() == Player::PLAYING, "started in %.2fs, duration %.0f (%s)", w, p.duration(), p.error().c_str());
        double a0 = p.pos(), t0 = plat::now(); run(p, 5); double rate = (p.pos() - a0) / (plat::now() - t0);
        CHECK(rate > .95 && rate < 1.05, "clock rate %.3f", rate);
        auto st = p.stats(); CHECK(st.decoded > 100 && st.dropped <= 2, "decoded %d dropped %d buffered %.0fs", st.decoded, st.dropped, p.buffered());
        CHECK(g_host_peak > .001, "audio is not silent, peak %.3f", g_host_peak.load());
        p.seek(p.pos() + 10); w = wait_play(p); CHECK(p.state() == Player::PLAYING && p.pos() > 14 && p.pos() < 18, "soft seek +10 -> %.2f in %.2fs", p.pos(), w);
        p.seek(700); d0 = p.stats().decoded; w = wait_play(p); printf("     far seek decoded %d frames\n", p.stats().decoded - d0); CHECK(p.state() == Player::PLAYING && p.pos() > 699.9 && p.pos() < 701, "far seek -> %.2f in %.2fs", p.pos(), w);
        run(p, 1.5); p.seek(p.pos() - 10); w = wait_play(p); CHECK(p.pos() > 691 && p.pos() < 692.5, "back seek -> %.2f in %.2fs", p.pos(), w);
        p.toggle_pause(); run(p, .3); double a = p.pos(); run(p, .7); CHECK(p.state() == Player::PAUSED && p.pos() == a, "pause holds %.2f", p.pos());
        p.seek(a + 5); wait_play(p); run(p, .3); CHECK(p.state() == Player::PAUSED, "seek while paused"); p.toggle_pause();
        for (int i = 0; i < 25; i++) { p.seek(rand() % 1400); run(p, .05 * (rand() % 6)); }
        wait_play(p); CHECK(p.state() == Player::PLAYING, "seek storm survived, pos %.1f", p.pos());
        p.seek(1e9); wait_play(p); double e0 = plat::now(); run(p, 20); CHECK(p.state() == Player::ENDED, "reached the end at %.2f of %.2f after %.1fs", p.pos(), p.duration(), plat::now() - e0);
    }
    { Player p; p.open("https://anilibria.top/nope.m3u8", 0); run(p, 15); CHECK(p.state() == Player::FAILED, "bad url -> \"%s\"", p.error().c_str()); }
    { Player p; p.open(r.episodes[0].url(true), 300); plat::sleep_ms(300); double t = plat::now(); p.close(); CHECK(plat::now() - t < 1.5, "quick close %.2fs", plat::now() - t); }
    printf("%s\n", bad ? "SOME CHECKS FAILED" : "ALL OK");
    return bad != 0;
}
