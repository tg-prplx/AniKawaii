// Account logic (Api + Store + Sync) against host/fake_account.py. Run through host/test_account.sh.
#include "../src/json.h"
#include "../src/plat.h"
#include "../src/store.h"
#include <cmath>
#include <cstdio>
#include <filesystem>
extern std::string g_host_data, g_host_assets;
static int fails = 0;
#define CHECK(c, ...) do { bool ok_ = (c); if (!ok_) fails++; printf(ok_ ? "ok   " : "FAIL "); printf(__VA_ARGS__); puts(""); } while (0)
static Json fake(const char* cmd, const std::string& body = "") {
    Http h; std::string out; Json j;
    if (!h.call("POST", std::string("https://localhost:8443/fake/") + cmd, body, "", out) || !Json::parse(out, j)) { printf("FAIL fake %s: %s\n", cmd, h.error.c_str()); fails++; }
    return j;
}
static bool has(const Json& list, int id) { for (auto& x : list.a) if (x.i() == id) return true; return false; }
static std::string log_text(const Json& s) { std::string t; for (auto& l : s["log"].a) t += l.s + "\n"; return t; }
static Sync sync(Store& st, bool full = true) { Api api; api.token = st.token; Sync s = st.begin_sync(full); s.run(api); if (s.expired) st.sign_out(); else st.apply(s); st.save(); return s; }
static Card card(int id, const char* n) { Card c; c.id = id; c.name = n; return c; }
static Episode ep(double n, const char* id = "") { Episode e; e.ordinal = n; e.id = id; return e; }

int main(int, char** v) {
    g_host_data = v[1]; g_host_assets = v[2];
    std::filesystem::remove_all(g_host_data);
    plat::make_dirs(); net_global_init();
    CHECK(parse_time("1970-01-02T00:00:01+00:00") == 86401 && parse_time("2026-12-13T23:24:37+00:00") == 1797204277 && parse_time("2026-12-14T02:24:37+03:00") == 1797204277 && parse_time("2024-02-29T12:00:00Z") == 1709208000 && !parse_time("x"), "iso time");
    { std::string a = plat::random_id(), b = plat::random_id(); CHECK(a != b && a.size() == 36, "device id %s", a.c_str()); }
    fake("reset");
    Api api;
    // --- code
    std::string dev = plat::random_id(), code;
    double sec = 0;
    CHECK(api.login_code(dev, code, sec) && code == "000001" && sec > 100, "code %s for %.0f s", code.c_str(), sec);
    CHECK(api.login_poll(dev, code) == Api::WAITING, "waiting");
    CHECK(api.login_poll(dev, "999999") == Api::EXPIRED, "unknown code = expired");
    CHECK(api.login_poll(plat::random_id(), code) == Api::EXPIRED, "another device cannot use the code");
    fake("accept");
    CHECK(api.login_poll(dev, code) == Api::ACCEPTED && !api.token.empty(), "accepted");
    Account a;
    CHECK(api.profile(a) && a.id == 777 && a.name == "Тестер", "profile %s", a.name.c_str());
    // --- first sign-in with a file written by version 1.00
    { FILE* f = fopen(plat::data_path("kawaii.json").c_str(), "w");
      fputs("{\"hd\":false,\"dark\":true,\"favs\":[{\"id\":8452,\"year\":2004,\"name\":\"Блич\",\"poster\":\"/p.jpg\"}],\"history\":[{\"id\":8452,\"year\":2004,\"name\":\"Блич\",\"poster\":\"/p.jpg\",\"ep\":\"2\",\"ord\":2,\"pos\":592,\"dur\":1384}],\"eps\":{\"8452:1\":[1380,1384],\"8452:2\":[592,1384]}}", f); fclose(f); }
    Store st;
    st.load();
    CHECK(!st.hd && st.is_fav(8452) && st.seen(8452, 1) && !st.seen(8452, 2) && !st.signed_in(), "file from 1.00 is read");
    fake("fav", "{\"id\":9542}");
    fake("mark", "{\"id\":9542,\"ep\":3,\"time\":300,\"ago\":3600}");
    st.sign_in(api.token, a);
    Sync s = sync(st);
    Json j = fake("state");
    CHECK(s.error.empty(), "first sync: %s", s.error.c_str());
    CHECK(has(j["favs"], 8452) && has(j["favs"], 9542), "account got the local favourite, kept its own");
    CHECK(st.is_fav(8452) && st.is_fav(9542) && st.favs.size() == 2, "console got the account's favourite");
    CHECK(j["marks"]["8452:1"].at(1).yes() && j["marks"]["8452:2"].at(0).num() == 592 && !j["marks"]["8452:2"].at(1).yes(), "old progress was sent with ids looked up");
    double p = 0;
    st.watched(9542, 3, &p);
    CHECK(p == 300 && st.last(9542) && st.last(9542)->ep == "3" && st.history.size() == 2, "progress from the account: %.0f", p);
    // --- nothing changed = nothing sent
    s = sync(st);
    CHECK(s.add.empty() && s.del.empty() && s.eps.empty(), "second sync has nothing to send");
    // --- newer side wins
    st.progress(card(9542, "x"), ep(3), 500, 1400);
    fake("mark", "{\"id\":9542,\"ep\":3,\"time\":400,\"ago\":600}");
    sync(st); st.watched(9542, 3, &p);
    CHECK(p == 500 && fake("state")["marks"]["9542:3"].at(0).num() == 500, "newer console position wins");
    st.progress(card(9542, "x"), ep(3), 510, 1400);
    fake("mark", "{\"id\":9542,\"ep\":3,\"time\":900,\"ago\":-60}");
    sync(st); st.watched(9542, 3, &p);
    CHECK(p == 900 && fake("state")["marks"]["9542:3"].at(0).num() == 900, "newer account position wins");
    // --- watched flag survives a second viewing
    st.progress(card(8452, "Блич"), ep(1), 100, 1384);
    sync(st, false);
    j = fake("state");
    CHECK(j["marks"]["8452:1"].at(0).num() == 100 && j["marks"]["8452:1"].at(1).yes() && st.seen(8452, 1), "rewatching keeps the episode watched");
    // --- offline
    fake("set", "{\"down\":true}");
    st.toggle_fav(card(8452, "Блич")); st.toggle_fav(card(10085, "Фрирен 2")); st.progress(card(10085, "Фрирен 2"), ep(1), 60, 1400);
    s = sync(st);
    CHECK(!s.error.empty() && st.signed_in() && !st.is_fav(8452) && st.is_fav(10085), "offline: %s", s.error.c_str());
    Store re; re.load();
    CHECK(re.signed_in() && !re.is_fav(8452) && re.is_fav(10085) && re.account.name == "Тестер", "changes survive a restart");
    fake("set", "{\"down\":false}");
    s = sync(re);
    j = fake("state");
    CHECK(s.error.empty() && !has(j["favs"], 8452) && has(j["favs"], 10085) && has(j["favs"], 9542) && j["marks"]["10085:1"].at(0).num() == 60, "queued changes are delivered later");
    CHECK(!re.is_fav(8452) && re.favs.size() == 2, "removed favourite does not come back");
    // --- change made while a sync is running
    { Api x; x.token = re.token; Sync q = re.begin_sync(true); q.run(x); re.toggle_fav(card(9542, "x")); re.progress(card(10085, "Фрирен 2"), ep(1), 77, 1400); re.apply(q); }
    re.watched(10085, 1, &p);
    CHECK(!re.is_fav(9542) && p == 77, "a change during a sync is not lost");
    sync(re);
    CHECK(!has(fake("state")["favs"], 9542) && fake("state")["marks"]["10085:1"].at(0).num() == 77, "and is sent next time");
    // --- collections
    api.token = re.token;
    CHECK(api.set_collection(8452, C_WATCHING) && api.set_collection(9542, C_PLANNED) && api.set_collection(9542, C_WATCHED), "set collections");
    sync(re);
    CHECK(re.collections.size() == 2 && re.collections[8452] == C_WATCHING && re.collections[9542] == C_WATCHED, "collections arrive");
    { std::vector<Card> c; bool more = true; CHECK(api.collection_page(C_WATCHED, 1, c, more) && c.size() == 1 && c[0].id == 9542 && !more, "collection page"); }
    CHECK(api.set_collection(9542, C_NONE) && (sync(re), re.collections.size() == 1), "removed from a collection");
    // --- too many requests
    { fake("set", "{\"busy\":2}"); double t0 = plat::now(); Account x; bool ok = api.profile(x); CHECK(ok && plat::now() - t0 > 1.9 && plat::now() - t0 < 4, "429 is waited out: %.1f s", plat::now() - t0);
      fake("set", "{\"busy\":9}"); CHECK(!api.profile(x) && api.http_status() == 429, "endless 429 gives up: %s", api.error.c_str()); fake("set", "{\"busy\":0}"); }
    // --- one release
    { Release r; CHECK(api.release(9542, r) && r.marks.size() == 1 && r.marks[0].pos == 900 && !r.episodes[0].id.empty(), "release brings marks"); }
    // --- revoked
    fake("revoke");
    s = sync(re);
    CHECK(s.expired && !re.signed_in() && re.is_fav(10085) && re.collections.empty(), "revoked key signs out, lists stay");
    CHECK(!std::filesystem::exists(g_host_data + "account.json"), "key file is gone");
    // --- same user again: changes made signed out are sent
    re.toggle_fav(card(8452, "Блич"));
    CHECK(!api.login_password("tester", "nope") && api.error == "Логин или пароль не подошли", "wrong password: %s", api.error.c_str());
    CHECK(api.login_password("tester", "p@ss \"word\"") && api.profile(a), "password sign-in");
    re.sign_in(api.token, a); sync(re);
    CHECK(has(fake("state")["favs"], 8452) && has(fake("state")["favs"], 10085), "signed-out changes are sent after signing in again");
    CHECK(api.logout(), "logout");
    re.sign_out();
    // --- another person
    fake("set", "{\"favs\":[],\"marks\":{},\"coll\":{}}");
    api.login_code(dev, code, sec); fake("accept", "{\"user\":5}"); api.login_poll(dev, code); api.profile(a);
    CHECK(a.id == 5 && a.name == "tester", "no nickname -> login");
    re.sign_in(api.token, a); sync(re);
    CHECK(!fake("state")["favs"].size() && re.favs.empty() && re.history.empty(), "another account does not receive somebody else's lists");
    std::string log = log_text(fake("state"));
    CHECK(log.find("LEAK") == std::string::npos, "the key only went to account calls");
    puts(fails ? "FAILED" : "ALL OK");
    return fails != 0;
}
