// Drives the real app with scripted buttons against the live API and saves screenshots.
#include "../src/app.h"
#include "../src/gfx.h"
#include <cstdio>
#include <filesystem>
namespace gfx { void dump(const char*); extern bool g_draw; extern long g_tris, g_verts; }
extern std::string g_host_data, g_host_assets;
static App app;
static int bad = 0;
static std::string dir;
static void step(const Input& in, bool draw = false) { gfx::g_draw = draw; app.frame(in); plat::sleep_ms(draw ? 1 : 8); }
static void run(double s) { double t = plat::now(); while (plat::now() - t < s) step({}); }
static void press(uint32_t b, int n = 1) { while (n--) { Input i; i.held = i.pressed = i.repeat = b; step(i); run(.06); } }
static void settle(double max = 90) { double t = plat::now(); run(.15); while (!app.idle() && plat::now() - t < max) step({}); run(.45); }
static void shot(const char* n) {
    static int before = 0;
    int now = Api::requests(), sent = now - before;
    before = now;
    if (sent > 25) { bad++; printf("FAIL %s: %d API requests since the last screen\n", n, sent); } // a screen that reloads itself forever
    step({}, true); gfx::dump((dir + "/" + n + ".ppm").c_str()); printf("%-14s tris %ld verts %ld requests %d\n", n, gfx::g_tris, gfx::g_verts, sent);
}
static void playing(double max = 25) { double t = plat::now(); while (app.player_state() == Player::LOADING && plat::now() - t < max) step({}); }
static bool fake(const char* cmd, const std::string& body = "") { Http h; std::string out; return h.call("POST", std::string("https://localhost:8443/fake/") + cmd, body, "", out); }

// Signing in and everything that needs an account, against host/fake_account.py
static void account_tour() {
    fake("reset"); fake("fav", "{\"id\":9542}"); fake("mark", "{\"id\":8452,\"ep\":2,\"time\":592,\"ago\":300}"); fake("mark", "{\"id\":8452,\"ep\":1,\"time\":1380,\"seen\":true,\"ago\":900}");
    settle();
    press(B_L); run(.4); shot("a01_signed_out");
    press(B_L); press(B_RIGHT, 3); run(.3); shot("a02_collections_signed_out");
    press(B_R); press(B_OK); run(1.5); shot("a03_code");
    press(B_START); run(3); shot("a04_code_light"); press(B_START);
    fake("accept"); run(6); settle(); shot("a05_signed_in");
    run(2); press(B_L); press(B_LEFT, 3); settle(); shot("a06_history");
    press(B_DOWN); press(B_OK); settle(); shot("a07_release_marks");
    press(B_TRI); run(.3); shot("a08_menu"); press(B_UP); press(B_OK); run(.3); shot("a09_pick_collection");
    press(B_OK); settle(); run(.5); shot("a10_in_collection");
    press(B_TRI); press(B_DOWN); press(B_OK); settle(); shot("a11_franchise"); press(B_OK); settle(); press(B_BACK); run(.2); press(B_BACK); settle();
    press(B_BACK); run(.3); press(B_UP); run(.2); shot("a12_sections_focus"); press(B_RIGHT, 2); settle(); shot("a13_watching");
    press(B_R); run(.3); press(B_SQ); run(.3); shot("a14_confirm_out"); press(B_SQ); settle(); run(.3); shot("a15_out");
    fake("set", "{\"ttl\":4}"); run(3); press(B_OK); run(9); shot("a16_code_given_up"); int a = Api::requests(); run(5); if (Api::requests() != a) { bad++; puts("FAIL still asking for codes"); }
    fake("set", "{\"ttl\":300}"); press(B_OK); run(1); shot("a17_code_again");
}
static void tour() {
    run(.05); shot("00_loading");
    settle(); shot("01_new");
    press(B_UP); press(B_RIGHT); settle(); shot("02_recommended"); press(B_RIGHT); settle(); press(B_DOWN); run(.3); shot("03_random");
    press(B_R); settle(); shot("04_schedule");
    press(B_R); settle(); shot("05_catalog");
    press(B_TRI); settle(); press(B_DOWN); press(B_RIGHT); press(B_DOWN, 7); run(.3); shot("06_filter");
    press(B_OK); settle(); shot("07_filtered");
    press(B_R); run(.3); shot("08_search_empty");
    press(B_OK); settle(); run(2.4); shot("09_search");
    press(B_OK); settle(); shot("10_release");
    press(B_TRI); run(.2); shot("11_menu"); press(B_OK); run(.2); shot("12_about"); press(B_BACK);
    press(B_TRI); press(B_DOWN); press(B_OK); settle(); shot("13_franchise"); press(B_BACK); settle();
    press(B_OK); run(.05); shot("14_player_load"); playing(); press(B_UP, 2); run(.6); playing(); run(1.5); press(B_SELECT); run(.2); shot("15_player");
    press(B_SQ); run(.4); playing(); run(2.8); press(B_SELECT); run(.2); shot("16_480p");
    press(B_BACK); run(2.4); settle(); shot("17_release_after");
    press(B_BACK); press(B_R); run(.3); settle(); shot("18_mine"); press(B_SQ); press(B_RIGHT); press(B_UP); press(B_RIGHT); run(.4); shot("19_favs");
    for (int i = 0; i < 6; i++) { press(B_R); settle(); int a = Api::requests(); run(1.5); int b = Api::requests() - a; printf("tab +%d idle: %d requests\n", i + 1, b); if (b) { bad++; puts("FAIL a screen must be quiet once it is loaded"); } }
    press(B_START); run(3); settle(); shot("20_light_favs"); press(B_R); run(.3); shot("21_light_profile"); press(B_R); press(B_L); press(B_L, 4); run(.4); settle(); shot("22_light_schedule");
}
int main(int n, char** v) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    dir = v[1];
    bool account = n > 2 && std::string(v[2]) == "account";
    if (n > 4) { g_host_data = v[3]; g_host_assets = v[4]; }
    std::filesystem::remove_all(g_host_data);
    std::string err;
    gfx::init();
    if (!app.init(err)) { puts(err.c_str()); return 1; }
    if (account) account_tour(); else tour();
    app.shutdown();
    puts(bad ? "preview FAILED" : "preview done");
    return bad != 0;
}
