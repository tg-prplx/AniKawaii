#include "app.h"
#include "images.h"
#include "qr_link.h"
#include "ui.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>

using namespace ui;
using gfx::W;
using gfx::H;

static constexpr int COLS = 6;
static constexpr float CW = 138, CH = 197, CELL_X = (W - 48 - CW) / (COLS - 1.f), CELL_Y = 246, GRID_Y = 122, GRID_B = 506;
static constexpr int EP_ROWS = 5;
static constexpr float EP_H = 46, EP_Y = 270, RX = 268;

static std::string mmss(double s) {
    int v = std::max(0, int(s));
    char b[24];
    if (v >= 3600) snprintf(b, sizeof b, "%d:%02d:%02d", v / 3600, v / 60 % 60, v % 60);
    else snprintf(b, sizeof b, "%d:%02d", v / 60, v % 60);
    return b;
}
static void approach(float& v, float to, double dt, float speed = 14) { v += (to - v) * float(1 - std::exp(-dt * speed)); if (std::fabs(to - v) < .3f) v = to; }

// ---------------------------------------------------------------- lifecycle and background jobs
bool App::init(std::string& err) {
    plat::make_dirs();
    plat::prune_cache(plat::data_path("cache"), 400);
    net_global_init();
    if (!ui::init(err)) return false;
    store_.load();
    set_dark(store_.dark);
    sync_local_tabs();
    images::init();
    th_[L_MAIN] = plat::thread_start("kawaii_api", 0, 2, [this] { worker(L_MAIN); });
    th_[L_ACCOUNT] = plat::thread_start("kawaii_account", 0, 2, [this] { worker(L_ACCOUNT); });
    section_[SCHEDULE] = plat::weekday();
    load_tab(true);
    start_sync(true);
    return true;
}
void App::shutdown() {
    if (screen_ == PLAYER) leave_player();
    store_.save();
    quit_ = true;
    for (auto& t : th_) if (t) { plat::thread_join(t); t = nullptr; }
    images::shutdown();
    ui::shutdown();
}
void App::job(std::function<Done(Api&)> w, Lane lane) {
    std::string token = store_.token;
    std::lock_guard<std::mutex> l(jm_);
    busy_++;
    jobs_[lane].push_back([w = std::move(w), token](Api& api) { api.token = token; api.error.clear(); return w(api); });
}
void App::worker(Lane lane) {
    Api api;
    api.stop = [this] { return quit_.load(); };
    while (!quit_) {
        std::function<Done(Api&)> w;
        { std::lock_guard<std::mutex> l(jm_); auto& q = jobs_[lane]; if (!q.empty()) { w = std::move(q.front()); q.pop_front(); } }
        if (!w) { plat::sleep_ms(10); continue; }
        Done d = w(api);
        std::lock_guard<std::mutex> l(jm_);
        done_.push_back(std::move(d));
    }
}
void App::pump() {
    std::deque<Done> d;
    { std::lock_guard<std::mutex> l(jm_); d.swap(done_); }
    for (auto& f : d) { f(); busy_--; }
}
bool App::idle() { return busy_ == 0 && images::pending() == 0; }

// ---------------------------------------------------------------- data loading
static const char* const kDays[] = {"Пн", "Вт", "Ср", "Чт", "Пт", "Сб", "Вс"};
std::string App::section_name(Tab t, int i) const {
    if (t == NEW) return i == S_LATEST ? "Новые серии" : i == S_RECOMMENDED ? "Рекомендуем" : "Случайное";
    if (t == SCHEDULE) return i == plat::weekday() ? std::string(kDays[i]) + ", сегодня" : kDays[i];
    return i == S_CONTINUE ? "Продолжить" : i == S_FAVS ? "Любимое" : kCollectionNames[i - S_COLLECTIONS + 1];
}
void App::sync_local_tabs() {
    auto put = [](Grid& g, std::vector<Card> v) { g.items = std::move(v); g.loaded = true; g.sel = std::min(g.sel, std::max(0, int(g.items.size()) - 1)); };
    std::vector<Card> f = store_.favs, h;
    for (auto& c : f) { c.badge = c.year ? std::to_string(c.year) : ""; c.progress = -1; } // may have been added from the history
    put(grids_[MINE][S_FAVS], f);
    for (auto& i : store_.history) {
        h.push_back(i.card);
        h.back().badge = i.ep + " серия";
        h.back().progress = i.dur > 0 ? float(std::min(1., i.pos / i.dur)) : 0;
    }
    put(grids_[MINE][S_CONTINUE], h);
}
static void add_new(std::vector<Card>& to, const std::vector<Card>& v) {
    for (auto& c : v) if (std::none_of(to.begin(), to.end(), [&](const Card& x) { return x.id == c.id; })) to.push_back(c);
}
void App::load_tab(bool reset) {
    Tab tab = tab_;
    int sec = section_[tab], gen = 0;
    if (tab == PROFILE || (tab == MINE && (sec < S_COLLECTIONS || !store_.signed_in()))) return;
    if (tab == SEARCH && search_.search.empty()) return;
    if (tab == SCHEDULE) { // one answer fills the whole week, there are no further pages
        if (!reset) return;
        for (auto& g : grids_[tab]) { gen = g.gen + 1; int sel = g.sel; g = Grid(); g.gen = gen; g.sel = sel; g.loading = true; }
        job([this, gen](Api& api) -> Done {
            auto v = std::make_shared<std::array<std::vector<Card>, SECTIONS>>();
            std::vector<Card> days[7];
            bool ok = api.schedule(days);
            for (size_t i = 0; i < 7; i++) (*v)[i] = days[i];
            std::string e = api.error;
            plat::log("api: schedule -> %s", ok ? "ok" : e.c_str());
            return [=] {
                for (size_t i = 0; i < 7; i++) {
                    Grid& g = grids_[SCHEDULE][i];
                    if (g.gen != gen) return;
                    g.loading = false;
                    if (ok) { g.items = (*v)[i]; g.loaded = true; g.sel = std::min(g.sel, std::max(0, int(g.items.size()) - 1)); } else g.error = e;
                }
            };
        });
        return;
    }
    Grid& g = grids_[tab][sec];
    if (reset) { gen = g.gen + 1; g = Grid(); g.gen = gen; }
    else if (g.loading || !g.more) return;
    g.loading = true;
    g.error.clear();
    gen = g.gen;
    int page = g.page + 1;
    CatalogQuery q = tab == SEARCH ? search_ : cat_;
    q.page = page;
    job([this, tab, sec, gen, page, q](Api& api) -> Done {
        auto v = std::make_shared<std::vector<Card>>();
        bool more = false, ok = tab == MINE ? api.collection_page(sec - S_COLLECTIONS + 1, page, *v, more) : tab != NEW ? api.catalog(q, *v, more) :
                                sec == S_LATEST ? api.latest(*v) : sec == S_RECOMMENDED ? api.recommended(*v) : api.random(*v);
        std::string e = api.error;
        return [=] {
            Grid& g = grids_[tab][sec];
            plat::log("api: tab %d.%d page %d -> %s, %d items", int(tab), sec, page, ok ? "ok" : e.c_str(), int(v->size()));
            if (g.gen != gen) return;
            g.loading = false;
            if (!ok) { g.error = e; return; }
            g.loaded = true; g.page = page; g.more = more;
            add_new(g.items, *v);
        };
    });
}
// Where "back" leads. A franchise can be walked forever, so very old steps are forgotten.
void App::remember() {
    nav_.push_back({screen_, card_, screen_ == LIST ? list_ : Grid(), list_title_});
    if (nav_.size() > 24) nav_.erase(nav_.begin() + 1);
}
void App::go_back() {
    focus_at_ = t_;
    if (nav_.empty()) { screen_ = HOME; return; }
    Nav n = std::move(nav_.back());
    nav_.pop_back();
    screen_ = n.screen;
    if (screen_ == LIST) { list_ = std::move(n.list); list_title_ = n.title; }
    if (screen_ == RELEASE) { card_ = n.card; load_release(); }
}
void App::open_release(const Card& c) {
    remember();
    card_ = c;
    screen_ = RELEASE;
    load_release();
}
void App::open_list(const std::string& title, std::function<bool(Api&, std::vector<Card>&)> load) {
    remember();
    screen_ = LIST;
    list_title_ = title;
    list_ = Grid();
    int gen = list_.gen = ++list_gen_;
    list_.loading = true;
    focus_at_ = t_;
    job([this, gen, load](Api& api) -> Done {
        auto v = std::make_shared<std::vector<Card>>();
        bool ok = load(api, *v);
        std::string e = api.error;
        return [=] {
            if (screen_ != LIST || list_.gen != gen) return;
            list_.loading = false;
            if (!ok) { list_.error = e; return; }
            list_.loaded = true;
            add_new(list_.items, *v);
        };
    });
}
void App::toggle_fav(const Card& c) {
    store_.toggle_fav(c); store_.save();
    toast(store_.is_fav(c.id) ? "Добавлено в любимое" : "Убрано из любимого");
    sync_local_tabs();
    start_sync(false);
}
void App::load_release() {
    rel_ = Release();
    static_cast<Card&>(rel_) = card_;
    title_lines_ = wrap(card_.name, 26, W - RX - 28, 2, BLACK);
    desc_.clear(); about_.clear();
    rel_error_.clear(); rel_loading_ = true;
    ep_sel_ = 0; ep_scroll_ = 0;
    int gen = ++rel_gen_, id = card_.id;
    job([this, gen, id](Api& api) -> Done {
        auto r = std::make_shared<Release>();
        bool ok = api.release(id, *r);
        std::string e = api.error;
        return [=] {
            if (gen != rel_gen_) return;
            rel_loading_ = false;
            if (!ok) { rel_error_ = e; return; }
            rel_ = *r;
            card_ = rel_;
            store_.apply_marks(rel_); store_.save();
            title_lines_ = wrap(rel_.name, 26, W - RX - 28, 2, BLACK);
            desc_ = wrap(rel_.description, 16, W - RX - 28, title_lines_.size() > 1 ? 2 : 3);
            about_ = wrap(rel_.description, 18, 700);
            ep_sel_ = episode_to_continue();
            ep_scroll_ = float(std::max(0, std::min(ep_sel_ - 2, int(rel_.episodes.size()) - EP_ROWS)));
        };
    });
}
int App::episode_to_continue() const {
    auto* h = store_.last(rel_.id);
    if (!h) return 0;
    for (size_t i = 0; i < rel_.episodes.size(); i++) if (std::fabs(rel_.episodes[i].ordinal - h->ordinal) < .01) {
        double pos = 0;
        float w = store_.watched(rel_.id, h->ordinal, &pos);
        bool done = store_.seen(rel_.id, h->ordinal) && (w > .92f || pos < 10); // not in the middle of watching it again
        return int(done && i + 1 < rel_.episodes.size() ? i + 1 : i);
    }
    return 0;
}
void App::toggle_theme() {
    store_.dark = !store_.dark;
    store_.touch(); store_.save();
    set_dark(store_.dark);
    toast(store_.dark ? "Тёмная тема" : "Светлая тема");
}
void App::ask_search() {
    go_tab(SEARCH);
    ime_ = IME_SEARCH;
    plat::ime_open("Название аниме", search_.search);
}
void App::ime_done(const std::string& s) {
    auto kind = ime_;
    ime_ = IME_OFF;
    if (s.empty()) { user_.clear(); return; }
    if (kind == IME_SEARCH) { search_.search = s; load_tab(true); }
    else if (kind == IME_USER) { user_ = s; pass_at_ = t_ + .3; } // let the first dialog disappear
    else login_by_password(s);
}

// ---------------------------------------------------------------- menus
void App::open_menu(const std::string& title, std::vector<MenuItem> items, int sel) {
    menu_title_ = title; menu_ = std::move(items); menu_sel_ = sel; modal_ = MENU;
}
void App::release_menu() {
    std::vector<MenuItem> m;
    int id = card_.id, c = store_.collections.count(id) ? store_.collections[id] : int(C_NONE);
    if (!about_.empty()) m.push_back({"Описание", [this] { modal_ = ABOUT; about_scroll_ = 0; }});
    m.push_back({"Вся франшиза", [this, id] { open_list("Франшиза", [id](Api& api, std::vector<Card>& v) { std::string name; return api.franchise(id, v, name); }); }});
    m.push_back({"Похожее", [this, id] { open_list("Похожее", [id](Api& api, std::vector<Card>& v) { return api.recommended(v, id); }); }});
    m.push_back({c ? std::string("Коллекция: ") + kCollectionNames[c] : "Добавить в коллекцию", [this] { collection_menu(); }});
    open_menu(card_.name, m);
}
void App::collection_menu() {
    if (!store_.signed_in()) {
        open_menu("Коллекции хранятся в аккаунте", {{"Войти", [this] { nav_.clear(); screen_ = HOME; go_tab(PROFILE); }}, {"Не сейчас", [] {}}});
        return;
    }
    std::vector<MenuItem> m;
    int id = card_.id, now = store_.collections.count(id) ? store_.collections[id] : int(C_NONE);
    for (int c = 1; c < C_COUNT; c++) m.push_back({kCollectionNames[c], [this, id, c] { set_collection(id, c); }});
    if (now) m.push_back({"Убрать из коллекции", [this, id] { set_collection(id, C_NONE); }});
    open_menu("В какую коллекцию?", m, now ? now - 1 : 0);
}
void App::set_collection(int id, int c) {
    int old = store_.collections.count(id) ? store_.collections[id] : int(C_NONE);
    if (old == c) return;
    auto put = [this, id](int v) {
        if (v) store_.collections[id] = v; else store_.collections.erase(id);
        store_.touch(); store_.save();
        collections_gen_++;
        for (int i = S_COLLECTIONS; i < SECTIONS; i++) { auto& g = grids_[MINE][i]; int gen = g.gen + 1; g = Grid(); g.gen = gen; }
    };
    put(c);
    toast(c ? std::string("Коллекция: ") + kCollectionNames[c] : "Убрано из коллекции");
    std::string token = store_.token;
    job([=](Api& api) -> Done {
        bool ok = api.set_collection(id, c), denied = api.denied();
        std::string e = api.error;
        return [=] {
            if (ok || store_.token != token) return;
            put(old);
            toast("Не сохранилось: " + e);
            if (denied) start_sync(true);
        };
    }, L_ACCOUNT);
}

// ---------------------------------------------------------------- account
void App::start_sync(bool full, bool loud) {
    if (!store_.signed_in()) return;
    if (syncing_) { sync_again_ = true; return; }
    auto s = std::make_shared<Sync>(store_.begin_sync(full));
    if (!full && s->add.empty() && s->del.empty() && s->eps.empty()) return;
    syncing_ = true;
    (full ? sync_at_ : pushed_at_) = t_;
    int cgen = collections_gen_;
    std::string token = store_.token;
    job([=](Api& api) -> Done {
        s->run(api);
        bool denied = api.denied();
        return [=] {
            syncing_ = false;
            bool again = sync_again_;
            sync_again_ = false;
            if (store_.token != token) { if (again) start_sync(true); return; }
            plat::log("sync: full %d, sent %d favourites %d marks, got %d favourites %d history %d collections, %s", int(full), int(s->add.size() + s->del.size()), int(s->eps.size()),
                      int(s->favs.size()), int(s->history.size()), int(s->collections.size()), s->error.empty() ? "ok" : s->error.c_str());
            if (s->expired) { store_.sign_out(); sync_local_tabs(); toast("Вход устарел, войди ещё раз"); return; }
            if (cgen != collections_gen_) s->collections_ok = false; // changed by hand meanwhile, the next sync will see it
            if (s->collections_ok && s->collections != store_.collections)
                for (int i = S_COLLECTIONS; i < SECTIONS; i++) { auto& g = grids_[MINE][i]; int gen = g.gen + 1; g = Grid(); g.gen = gen; }
            store_.apply(*s); store_.save();
            sync_local_tabs();
            sync_error_ = s->error;
            if (loud) toast(s->error.empty() ? "Всё синхронизировано" : s->error);
            if (!full && denied) start_sync(true); // finds out whether the sign-in is still valid
            else if (again) start_sync(false);
        };
    }, L_ACCOUNT);
}
void App::signed_in(const std::string& token, const Account& a) {
    login_ = LOGIN_OFF; login_gen_++; login_error_.clear(); sync_error_.clear();
    store_.sign_in(token, a);
    sync_local_tabs();
    toast("Вход выполнен: " + a.name);
    start_sync(true);
}
void App::sign_out() {
    job([](Api& api) -> Done { api.logout(); return [] {}; }, L_ACCOUNT); // carries the key, which is forgotten right here
    store_.sign_out();
    for (int i = S_COLLECTIONS; i < SECTIONS; i++) { auto& g = grids_[MINE][i]; int gen = g.gen + 1; g = Grid(); g.gen = gen; }
    toast("Ты вышел из аккаунта");
}
void App::login_by_code(bool again) {
    login_error_.clear();
    codes_ = again ? codes_ + 1 : 1;
    if (codes_ > 3) { login_ = LOGIN_OFF; login_gen_++; polling_ = false; login_error_ = "Код так и не подтвердили. Попробуй ещё раз"; return; } // a console forgotten on the table
    device_ = plat::random_id();
    if (device_.empty()) { login_error_ = "Консоль не выдала случайное число"; return; }
    login_ = LOGIN_ASKING;
    int gen = ++login_gen_;
    std::string device = device_;
    job([=](Api& api) -> Done {
        std::string code;
        double sec = 0;
        bool ok = api.login_code(device, code, sec);
        std::string e = api.error;
        return [=] {
            if (gen != login_gen_) return;
            if (!ok) { login_ = LOGIN_OFF; login_error_ = e; return; }
            login_ = LOGIN_CODE; code_ = code; code_until_ = t_ + sec - 2; poll_at_ = t_ + 4; polling_ = false;
        };
    }, L_ACCOUNT);
}
void App::poll_login() {
    if (polling_) return;
    polling_ = true;
    int gen = login_gen_;
    std::string device = device_, code = code_;
    job([=](Api& api) -> Done {
        auto r = api.login_poll(device, code);
        Account a;
        std::string e = api.error, token;
        if (r == Api::ACCEPTED) { token = api.token; if (!api.profile(a)) { r = Api::FAILED; e = api.error; } }
        return [=] {
            if (gen != login_gen_) return;
            polling_ = false;
            poll_at_ = t_ + 4;
            login_error_ = r == Api::FAILED ? e : "";
            if (r == Api::ACCEPTED) signed_in(token, a);
            else if (r == Api::EXPIRED) code_until_ = t_; // tick_account() asks for a fresh one
            else if (!token.empty()) { login_ = LOGIN_OFF; login_gen_++; } // the code is spent, start over
        };
    }, L_ACCOUNT);
}
void App::login_by_password(const std::string& password) {
    login_ = LOGIN_ASKING;
    login_error_.clear();
    int gen = ++login_gen_;
    std::string user = user_;
    user_.clear();
    job([=](Api& api) -> Done {
        Account a;
        bool ok = api.login_password(user, password) && api.profile(a);
        std::string e = api.error, token = api.token;
        return [=] {
            if (gen != login_gen_) return;
            login_ = LOGIN_OFF;
            if (ok) signed_in(token, a); else login_error_ = e;
        };
    }, L_ACCOUNT);
}
void App::tick_account() {
    if (pass_at_ >= 0 && t_ >= pass_at_) { pass_at_ = -1; ime_ = IME_PASS; plat::ime_open("Пароль", "", plat::IME_PASSWORD); }
    if (login_ == LOGIN_CODE) {
        if (t_ >= code_until_) { if (screen_ == HOME && tab_ == PROFILE) login_by_code(true); else { login_ = LOGIN_OFF; login_gen_++; polling_ = false; } }
        else if (t_ >= poll_at_) poll_login();
    }
    if (store_.signed_in() && screen_ != PLAYER && t_ - sync_at_ > 600) start_sync(true);
}

// ---------------------------------------------------------------- playback control
void App::play(int i, bool resume) {
    if (i < 0 || i >= int(rel_.episodes.size())) return;
    if (rel_.blocked) { toast("Этот релиз закрыт правообладателем или регионом"); return; }
    auto& e = rel_.episodes[size_t(i)];
    double pos = 0;
    if (resume) { float w = store_.watched(rel_.id, e.ordinal, &pos); if (w > .92f || pos < 10) pos = 0; }
    ep_ = ep_sel_ = i;
    screen_ = PLAYER;
    seek_to_ = -1;
    hud_at_ = t_; saved_at_ = t_;
    player_.open(e.url(store_.hd), pos);
    if (pos > 0) toast("Продолжаем с " + mmss(pos));
}
void App::save_progress(bool force) {
    if (!force && t_ - saved_at_ < 10) return;
    saved_at_ = t_;
    auto s = player_.state();
    if (player_.duration() <= 0 || s == Player::FAILED) return;
    double p = s == Player::ENDED ? player_.duration() : player_.pos();
    if (p < 5) return;
    store_.progress(card_, rel_.episodes[size_t(ep_)], p, player_.duration());
    store_.save();
    if (force || t_ - pushed_at_ > 30) start_sync(false);
}
void App::leave_player() {
    save_progress(true);
    player_.close();
    sync_local_tabs();
    screen_ = RELEASE;
}

// ---------------------------------------------------------------- update
void App::frame(const Input& in) {
    double n = plat::now();
    dt_ = std::min(.1, std::max(0., n - t_));
    t_ = n;
    gfx::begin();
    ui::begin_frame(t_);
    images::tick();
    pump();
    tick_account();
    update(in);
    hits_.clear();
    if (screen_ == PLAYER) draw_player();
    else {
        background(t_);
        if (screen_ == RELEASE) draw_release(); else draw_home();
    }
    if (modal_ != NONE) { in_modal_ = true; draw_modal(); in_modal_ = false; }
    draw_toast();
    gfx::end();
}
void App::update(const Input& in) {
    if (ime_) {
        std::string s;
        int r = plat::ime_poll(s);
        if (r) ime_done(r > 0 ? s : "");
        return;
    }
    touch_x_ = in.tx;
    if (in.tap) for (size_t i = hits_.size(); i-- > 0;) {
        auto& h = hits_[i];
        if (in.tx >= h.x && in.tx < h.x + h.w && in.ty >= h.y && in.ty < h.y + h.h) { auto fn = h.fn; if (fn) fn(); return; }
    }
    if (in.pressed & B_START && screen_ != PLAYER) { toggle_theme(); return; }
    if (modal_ != NONE) return update_modal(in);
    switch (screen_) {
    case HOME: case LIST: update_home(in); break;
    case RELEASE: update_release(in); break;
    case PLAYER: update_player(in); break;
    }
}
void App::update_home(const Input& input) {
    Input in = input;
    if (screen_ == LIST) { if (in.pressed & B_BACK) { go_back(); return; } }
    else {
        if (in.pressed & (B_L | B_R)) go_tab(Tab((tab_ + (in.pressed & B_R ? 1 : TABS - 1)) % TABS));
        if (tab_ == PROFILE) { update_profile(in); return; }
        if (int n = sections(tab_)) { // up from the first row lands on the sections
            bool empty = grid().items.empty();
            if (!section_focus_ && !empty && in.pressed & B_UP && grid().sel < COLS) { section_focus_ = true; in.pressed = in.repeat = 0; }
            if (section_focus_ || empty) {
                if (in.repeat & (B_LEFT | B_RIGHT)) { // stay on the sections, also when the next one is not empty
                    go_section((section_[tab_] + (in.repeat & B_RIGHT ? 1 : n - 1)) % n);
                    section_focus_ = true;
                    return;
                }
                if (section_focus_ && !empty) {
                    if (in.pressed & (B_DOWN | B_OK | B_BACK)) section_focus_ = false;
                    in.pressed &= ~uint32_t(B_OK);
                }
                in.repeat = 0;
            }
        }
    }
    Grid& g = grid();
    if (screen_ == HOME && !g.loaded && !g.loading && g.error.empty()) load_tab(true);
    int n = int(g.items.size()), old = g.sel;
    if (n) {
        if (in.repeat & B_LEFT && g.sel > 0) g.sel--;
        if (in.repeat & B_RIGHT && g.sel + 1 < n) g.sel++;
        if (in.repeat & B_UP && g.sel >= COLS) g.sel -= COLS;
        if (in.repeat & B_DOWN) { if (g.sel + COLS < n) g.sel += COLS; else if (g.sel / COLS < (n - 1) / COLS) g.sel = n - 1; }
    }
    float maxs = std::max(0.f, float((n + COLS - 1) / COLS) * CELL_Y - (GRID_B - GRID_Y));
    if (g.sel != old) {
        focus_at_ = t_;
        float y = float(g.sel / COLS) * CELL_Y;
        if (y < g.target) g.target = y;
        if (y + CELL_Y > g.target + GRID_B - GRID_Y) g.target = y + CELL_Y - (GRID_B - GRID_Y);
    }
    if (in.touching && in.dy != 0) g.target -= in.dy;
    g.target = std::min(std::max(g.target, 0.f), maxs);
    approach(g.scroll, g.target, dt_);
    if (screen_ == HOME && n && (g.sel / COLS + 3 > (n - 1) / COLS || g.target > maxs - CELL_Y) && g.error.empty()) load_tab(false);

    if (in.pressed & B_OK) {
        if (n) { Card c = g.items[size_t(g.sel)]; open_release(c); return; }
        if (screen_ == LIST) return;
        if (!g.error.empty()) { load_tab(true); return; }
        if (tab_ == SEARCH && !g.loading) ask_search();
        else if (tab_ == MINE && section_[MINE] >= S_COLLECTIONS && !store_.signed_in()) { go_tab(PROFILE); return; }
    }
    if (in.pressed & B_TRI && screen_ == HOME) {
        if (tab_ == SEARCH) ask_search();
        else if (tab_ == CATALOG) {
            modal_ = FILTER; f_col_ = 0; f_sort_ = cat_.sort; f_genre_ = 0; f_scroll_ = 0;
            for (size_t i = 0; i < genres_.size(); i++) if (genres_[i].id == cat_.genre) f_genre_ = int(i) + 1;
            if (genres_.empty() && !genres_loading_) {
                genres_loading_ = true;
                job([this](Api& api) -> Done {
                    auto v = std::make_shared<std::vector<Genre>>();
                    api.genres(*v);
                    return [=] { genres_ = *v; genres_loading_ = false; };
                });
            }
        } else if (tab_ == MINE) { if (store_.signed_in()) { start_sync(true, true); load_tab(true); } }
        else load_tab(true);
    }
    if (in.pressed & B_SQ && n) { Card c = g.items[size_t(g.sel)]; toggle_fav(c); }
}
void App::update_profile(const Input& in) {
    if (store_.signed_in()) {
        if (in.pressed & B_OK) { if (syncing_) toast("Уже синхронизирую"); else start_sync(true, true); }
        if (in.pressed & B_SQ) { if (t_ - sign_out_at_ < 3) sign_out(); else { sign_out_at_ = t_; toast("Нажми ещё раз, чтобы выйти"); } }
        return;
    }
    if (login_ == LOGIN_OFF) {
        if (in.pressed & B_OK) login_by_code();
        if (in.pressed & B_TRI) { login_error_.clear(); ime_ = IME_USER; plat::ime_open("Логин или почта", "", plat::IME_LOGIN); }
        return;
    }
    if (in.pressed & B_BACK) { login_ = LOGIN_OFF; login_gen_++; polling_ = false; }
    else if (login_ == LOGIN_CODE && in.pressed & B_OK) poll_login();
}
void App::update_release(const Input& in) {
    int n = int(rel_.episodes.size());
    if (in.pressed & B_BACK) { go_back(); return; }
    if (!rel_error_.empty()) { if (in.pressed & B_OK) load_release(); return; }
    if (n) {
        if (in.repeat & B_UP) ep_sel_ = ep_sel_ > 0 ? ep_sel_ - 1 : in.pressed & B_UP ? n - 1 : 0;
        if (in.repeat & B_DOWN) ep_sel_ = ep_sel_ + 1 < n ? ep_sel_ + 1 : in.pressed & B_DOWN ? 0 : n - 1;
        if (in.repeat & (B_L | B_LEFT)) ep_sel_ = std::max(0, ep_sel_ - 10);
        if (in.repeat & (B_R | B_RIGHT)) ep_sel_ = std::min(n - 1, ep_sel_ + 10);
        if (in.touching && in.dy != 0 && in.ty > EP_Y) ep_scroll_ -= in.dy / EP_H;
        else if (in.repeat) { if (ep_sel_ < ep_scroll_) ep_scroll_ = float(ep_sel_); if (ep_sel_ > ep_scroll_ + EP_ROWS - 1) ep_scroll_ = float(ep_sel_ - EP_ROWS + 1); }
        ep_scroll_ = std::min(std::max(ep_scroll_, 0.f), float(std::max(0, n - EP_ROWS)));
        if (!in.touching) ep_scroll_ = std::round(ep_scroll_);
        if (in.pressed & B_OK) { play(ep_sel_, true); return; }
    }
    if (in.pressed & B_SQ) toggle_fav(card_);
    if (in.pressed & B_TRI && !rel_loading_) release_menu();
}
void App::update_player(const Input& in) {
    auto st = player_.state();
    auto& e = rel_.episodes[size_t(ep_)];
    if (in.pressed) hud_at_ = t_;
    if (in.pressed & B_BACK) { leave_player(); return; }
    if (st == Player::FAILED) {
        if (in.pressed & B_OK) play(ep_, true);
        if (in.pressed & B_SQ) { store_.hd = !store_.hd; store_.touch(); play(ep_, true); }
        return;
    }
    if (st == Player::ENDED) {
        save_progress(true);
        if (ep_ + 1 < int(rel_.episodes.size())) { play(ep_ + 1, false); toast("Серия " + rel_.episodes[size_t(ep_)].number()); }
        else { leave_player(); toast("Это была последняя серия"); }
        return;
    }
    if (st == Player::PLAYING) { plat::keep_awake(); save_progress(false); }
    if (in.pressed & B_OK) { player_.toggle_pause(); if (player_.paused()) save_progress(true); }

    double dur = player_.duration(), pos = seek_to_ >= 0 ? seek_to_ : player_.pos(), step = 0;
    if (in.repeat & B_LEFT) step = -10;
    if (in.repeat & B_RIGHT) step = 10;
    if (in.repeat & B_DOWN) step = -60;
    if (in.repeat & B_UP) step = 60;
    if (step != 0 && dur > 0) { seek_to_ = std::min(std::max(0., pos + step), dur - 3); seek_at_ = t_; seek_dir_ = step > 0 ? 1 : -1; hud_at_ = t_; }
    if (seek_to_ >= 0 && t_ - seek_at_ > .4 && !(in.held & (B_LEFT | B_RIGHT | B_UP | B_DOWN))) { player_.seek(seek_to_); seek_to_ = -1; }

    if (in.pressed & B_TRI) {
        if (e.op_stop > 0 && pos >= e.op_start && pos < e.op_stop - 1) player_.seek(e.op_stop);
        else if (e.ed_start > 0 && pos >= e.ed_start) { if (ep_ + 1 < int(rel_.episodes.size())) { save_progress(true); play(ep_ + 1, false); } }
    }
    if (in.pressed & B_SQ) {
        double p = player_.pos();
        store_.hd = !store_.hd; store_.touch(); store_.save();
        player_.open(e.url(store_.hd), p);
        toast(store_.hd ? "Качество: 720p" : "Качество: 480p");
    }
    if (in.pressed & B_L && ep_ > 0) { save_progress(true); play(ep_ - 1, true); }
    else if (in.pressed & B_R && ep_ + 1 < int(rel_.episodes.size())) { save_progress(true); play(ep_ + 1, true); }
}
void App::update_modal(const Input& in) {
    if (in.pressed & (B_BACK | B_TRI)) { modal_ = NONE; return; }
    if (modal_ == ABOUT) {
        float m = std::max(0.f, float(about_.size()) - 13);
        if (in.repeat & B_UP) about_scroll_--;
        if (in.repeat & B_DOWN) about_scroll_++;
        if (in.touching) about_scroll_ -= in.dy / 26;
        about_scroll_ = std::min(std::max(about_scroll_, 0.f), m);
        if (in.pressed & B_OK) modal_ = NONE;
        return;
    }
    if (modal_ == MENU) {
        int n = int(menu_.size());
        if (in.repeat & B_UP) menu_sel_ = (menu_sel_ + n - 1) % n;
        if (in.repeat & B_DOWN) menu_sel_ = (menu_sel_ + 1) % n;
        if (in.pressed & B_OK) { auto fn = menu_[size_t(menu_sel_)].fn; modal_ = NONE; fn(); } // fn may open the next dialog
        return;
    }
    if (in.pressed & B_LEFT) f_col_ = 0;
    if (in.pressed & B_RIGHT) f_col_ = 1;
    int& v = f_col_ ? f_genre_ : f_sort_;
    int n = f_col_ ? int(genres_.size()) + 1 : 6;
    if (in.repeat & B_UP) v = (v + n - 1) % n;
    if (in.repeat & B_DOWN) v = (v + 1) % n;
    if (in.touching && in.dy != 0 && in.tx > 480) f_scroll_ -= in.dy / 40;
    else if (in.repeat) { if (f_genre_ < f_scroll_) f_scroll_ = float(f_genre_); if (f_genre_ > f_scroll_ + 7) f_scroll_ = float(f_genre_ - 7); }
    f_scroll_ = std::min(std::max(f_scroll_, 0.f), std::max(0.f, float(genres_.size()) + 1 - 8));
    if (in.pressed & B_OK) {
        cat_.sort = f_sort_;
        cat_.genre = f_genre_ > 0 && f_genre_ <= int(genres_.size()) ? genres_[size_t(f_genre_) - 1].id : 0;
        modal_ = NONE;
        load_tab(true);
    }
}

// ---------------------------------------------------------------- drawing: home
static const char* const kTabs[] = {"Новинки", "Расписание", "Каталог", "Поиск", "Моё", ""}; // the last one is an icon

float App::hints_row(const std::vector<std::pair<int, std::string>>& h) {
    if (modal_ != NONE && !in_modal_) return 0; // the dialog brings its own hints
    float w = -20;
    for (auto& i : h) w += hint_w(Pad(i.first), i.second);
    float x = (W - w) / 2;
    rrect(x - 18, 511, w + 36, 29, 14.5f, rgba(SURF, .94f));
    for (auto& i : h) x += hint(x, 525.5f, Pad(i.first), i.second, rgba(INK));
    return w;
}
void App::draw_header() {
    shadow(12, 8, W - 24, 50, 25, .8f);
    rrect(12, 8, W - 24, 50, 25, rgba(SURF));
    if (dark()) {
        hgrad(26, 18, 30, 30, 10, rgba(PINK), rgba(GRAD));
        tri(37, 26, 37, 40, 48, 33, rgba(WHITE));
        text(68, 19, 23, rgba(INK), "Ani", BLACK);
    } else {
        cat(42, 36, 15, HAPPY, t_);
        float lx = 68 + text(68, 19, 23, rgba(PINK_D), "Ani", BLACK);
        text(lx, 19, 23, rgba(LILAC), "Kawaii", BLACK);
    }
    float x = dark() ? 124 : 190;
    pad(x - 4, 33, P_L, 10);
    x += 30;
    float tx = 0, tw = 0, xs[TABS], ws[TABS];
    for (int i = 0; i < TABS; i++) { ws[i] = i == PROFILE ? 46 : text_w(17, kTabs[i], BLACK) + 26; xs[i] = x; if (i == tab_) { tx = x; tw = ws[i]; } x += ws[i] + 4; }
    if (tab_x_ < 0) { tab_x_ = tx; tab_w_ = tw; }
    approach(tab_x_, tx, dt_, 16); approach(tab_w_, tw, dt_, 16);
    hgrad(tab_x_, 16, tab_w_, 34, 17, rgba(PINK), rgba(PINK2));
    for (int i = 0; i < TABS; i++) {
        uint32_t c = rgba(i == tab_ ? WHITE : INK2);
        if (i == PROFILE) {
            float cx = xs[i] + ws[i] / 2;
            circle(cx, 27.5f, 5.2f, c);
            rrect(cx - 9, 34.5f, 18, 9, 4.5f, c);
            if (store_.signed_in()) circle(cx + 9, 24, 4, rgba(MINT));
        } else text(xs[i] + 13, 23, 17, c, kTabs[i], BLACK);
        hit(xs[i], 8, ws[i], 50, [this, i] { go_tab(Tab(i)); });
    }
    pad(x + 4, 33, P_R, 10);
    std::string clk = plat::clock_text();
    float cw = text_w(17, clk, BLACK);
    text(W - 78 - cw, 23, 17, rgba(INK), clk, BLACK);
    float ix = W - 78 - cw - 24;
    if (dark()) moon(ix, 33, 9, rgba(LEMON), rgba(SURF)); else sun(ix, 33, 9, rgba(LEMON));
    hit(ix - 20, 8, W - ix, 50, [this] { toggle_theme(); });
    int b = plat::battery();
    if (b >= 0) {
        rrect(W - 68, 25, 32, 17, 6, rgba(INK2, .35f));
        rrect(W - 66, 27, std::max(6.f, 28 * b / 100.f), 13, 4.5f, rgba(b < 20 ? 0xFF6B6B : MINT));
        rrect(W - 35, 30, 4, 7, 2, rgba(INK2, .5f));
    }
}
void App::draw_grid(Grid& g) {
    int n = int(g.items.size());
    auto draw_card = [&](int i, bool sel) {
        const Card& c = g.items[size_t(i)];
        float x = 24 + float(i % COLS) * CELL_X, y = GRID_Y + float(i / COLS) * CELL_Y - g.scroll;
        if (y > H || y + CELL_Y < 60) return;
        float k = sel ? std::min(1.f, float(t_ - focus_at_) * 7) : 0, z = 1 + .07f * k * (2 - k);
        float w = CW * z, h = CH * z, px = x - (w - CW) / 2, py = y - (h - CH) / 2;
        if (sel) {
            if (!dark()) ears(px, py, w, rgba(PINK), t_);
            shadow(px - 4, py - 4, w + 8, h + 8, 17, 2);
            rrect(px - 5, py - 5, w + 10, h + 10, 17, rgba(PINK), rgba(GRAD));
        } else shadow(px, py, w, h, 12);
        if (auto* t = images::get(c.poster)) {
            float ia = float(t->w) / float(t->h), ta = CW / CH, u = ia > ta ? (1 - ta / ia) / 2 : 0, v = ia < ta ? (1 - ia / ta) / 2 : 0;
            image(t, px, py, w, h, 1, u, v, 1 - u, 1 - v);
        } else {
            rrect(px, py, w, h, 12, rgba(SURF2), rgba(LILAC_L));
            mark(px + w / 2, py + h / 2, 14 + (images::failed(c.poster) ? 0 : 2 * float(std::sin(t_ * 5 + i))), rgba(PINK_L));
        }
        bool episode = c.progress >= 0 || (screen_ == HOME && (tab_ == SCHEDULE || (tab_ == NEW && section_[NEW] == S_LATEST)));
        if (!c.badge.empty()) {
            float bw = text_w(14, c.badge, BLACK) + 16;
            float up = c.progress >= 0 ? 10 : 0;
            rrect(px + 7, py + h - 29 - up, bw, 22, 11, rgba(episode ? PINK : LILAC, .94f));
            text(px + 15, py + h - 27 - up, 14, rgba(WHITE), c.badge, BLACK);
        }
        if (c.progress >= 0) {
            rrect(px + 8, py + h - 12, w - 16, 5, 2.5f, rgba(dark() ? 0x0B0C12 : 0x2A1330, .6f));
            rrect(px + 8, py + h - 12, std::max(5.f, (w - 16) * c.progress), 5, 2.5f, rgba(PINK));
        }
        bool favs = screen_ == HOME && tab_ == MINE && section_[MINE] == S_FAVS;
        if (!favs && store_.is_fav(c.id)) { circle(px + w - 17, py + 17, 13, rgba(SURF, .95f)); heart(px + w - 17, py + 17, 8, rgba(PINK_D)); }
        float ty = y + CH + 12;
        text_c(x + CW / 2, ty, 15, rgba(sel ? PINK_D : INK), fit(c.name, 15, CW + 12, sel ? BLACK : BOLD), sel ? BLACK : BOLD);
        hit(x, y, CW, CH + 30, [this, i] {
            Grid& q = grid();
            if (i < int(q.items.size())) { q.sel = i; focus_at_ = t_; section_focus_ = false; Card c = q.items[size_t(i)]; open_release(c); }
        });
    };
    for (int i = 0; i < n; i++) if (i != g.sel) draw_card(i, false);
    if (n) draw_card(g.sel, !section_focus_);
    if (n && g.loading) {
        float y = GRID_Y + float((n + COLS - 1) / COLS) * CELL_Y - g.scroll;
        if (y < GRID_B) for (int i = 0; i < 3; i++) mark(W / 2.f - 26 + i * 26, y + 8, 8 + 3 * float(std::sin(t_ * 6 - i)), rgba(PINK));
    }
}
static void big_cat(Mood m, const std::string& a, const std::string& b, double t) {
    if (!dark()) cat(W / 2.f, 232, 62, m, t);
    else if (m == SLEEPY) for (int i = 0; i < 3; i++) mark(W / 2.f - 30 + i * 30, 280, 10 + 4 * float(std::sin(t * 6 - i)), rgba(PINK));
    text_c(W / 2.f, 318, 24, rgba(INK), a, BLACK);
    float y = 356;
    for (auto& l : wrap(b, 18, 640, 3)) { text_c(W / 2.f, y, 18, rgba(INK2), l); y += 26; }
}
void App::draw_sections() {
    int n = sections(tab_);
    float x = 24;
    for (int i = 0; i < n; i++) {
        std::string l = section_name(tab_, i);
        bool on = i == section_[tab_];
        float w = text_w(16, l, BLACK) + 26;
        if (on && section_focus_) rrect(x - 3, 63, w + 6, 35, 17.5f, rgba(INK, .85f));
        if (on) hgrad(x, 66, w, 29, 14.5f, rgba(PINK), rgba(PINK2)); else rrect(x, 66, w, 29, 14.5f, rgba(SURF, .94f));
        text(x + 13, 71, 16, rgba(on ? WHITE : INK2), l, BLACK);
        hit(x, 62, w + 4, 38, [this, i] { go_section(i); section_focus_ = false; });
        x += w + 7;
    }
}
void App::draw_home() {
    bool list = screen_ == LIST;
    if (!list && tab_ == PROFILE) { draw_profile(); draw_header(); return; }
    Grid& g = grid();
    bool empty = g.items.empty();
    int sec = section_[tab_];
    bool need_account = !list && tab_ == MINE && sec >= S_COLLECTIONS && !store_.signed_in();
    if (!empty) draw_grid(g);
    else if (!g.error.empty()) { big_cat(SAD, "Не удалось загрузить", g.error, t_); }
    else if (g.loading) {
        double wait = Api::pause_until() - plat::now();
        big_cat(SLEEPY, "Загрузка…", wait > 0 ? "Сервер просит подождать " + std::to_string(int(wait) + 1) + " с" : "", t_);
    }
    else if (list) big_cat(SAD, "Тут пусто", "Для этого релиза ничего не нашлось", t_);
    else if (tab_ == SEARCH && !g.loaded) big_cat(HAPPY, "Поиск аниме", "Название на русском или английском", t_);
    else if (tab_ == SEARCH || tab_ == CATALOG) big_cat(SAD, "Ничего не нашлось", "Попробуй другое название или фильтр", t_);
    else if (tab_ == SCHEDULE) big_cat(SLEEPY, "В этот день ничего не выходит", "", t_);
    else if (need_account) big_cat(HAPPY, "Коллекции хранятся в аккаунте", "Войди, и они появятся здесь", t_);
    else if (tab_ == MINE && sec == S_FAVS) big_cat(HAPPY, "В любимом пока пусто", "Нажми квадрат на любом аниме, чтобы добавить его сюда", t_);
    else if (tab_ == MINE && sec == S_CONTINUE) big_cat(HAPPY, "История пуста", "Здесь появится то, что ты начнёшь смотреть", t_);
    else big_cat(HAPPY, "В этой коллекции пусто", "Добавить можно на странице релиза, кнопкой «Ещё»", t_);

    // Sub-header sits on a fading strip so that posters slide underneath
    rect(0, 0, W, 72, rgba(BG0), rgba(bg_at(72)));
    rect(0, 72, W, 26, rgba(bg_at(72)), rgba(bg_at(98), 0));
    std::string title;
    if (list) {
        shadow(12, 8, W - 24, 50, 25, .8f);
        rrect(12, 8, W - 24, 50, 25, rgba(SURF));
        float w = text(32, 19, 23, rgba(PINK_D), list_title_, BLACK);
        text(32 + w + 14, 24, 17, rgba(INK2), fit(nav_.empty() ? "" : nav_.back().card.name, 17, W - 100 - w));
    } else {
        draw_header();
        if (sections(tab_)) draw_sections();
        else if (tab_ == CATALOG) {
            title = kSortNames[cat_.sort];
            for (auto& x : genres_) if (x.id == cat_.genre) title += " · " + x.name;
        } else if (!search_.search.empty()) title = "Ищем: " + search_.search;
    }
    if (!title.empty() && !(empty && !g.loading)) {
        title = fit(title, 18, 700, BLACK);
        float w = text_w(18, title, BLACK);
        rrect(24, 66, w + 48, 29, 14.5f, rgba(SURF, .94f));
        mark(42, 80, 7 + .8f * float(std::sin(t_ * 4)), rgba(PINK));
        text(56, 70, 18, rgba(INK), title, BLACK);
    }
    std::vector<std::pair<int, std::string>> h;
    if (section_focus_ && !empty) h = {{P_DPAD, "Выбрать раздел"}, {P_OK, "Готово"}};
    else {
        if (!empty) h = {{P_OK, "Открыть"}, {P_SQ, store_.is_fav(g.items[size_t(g.sel)].id) ? "Из любимого" : "В любимое"}};
        else if (!list && !g.error.empty()) h = {{P_OK, "Повторить"}};
        else if (tab_ == SEARCH && !list && !g.loading && !g.loaded) h = {{P_OK, "Искать"}};
        else if (need_account) h = {{P_OK, "Войти"}};
        if (list) h.push_back({P_BACK, "Назад"});
        else {
            if (tab_ == CATALOG) h.push_back({P_TRI, "Фильтры"});
            if (tab_ == SEARCH && g.loaded) h.push_back({P_TRI, "Новый поиск"});
            if (tab_ == NEW && !empty) h.push_back({P_TRI, sec == S_RANDOM ? "Ещё раз" : "Обновить"});
            if (tab_ == MINE && store_.signed_in()) h.push_back({P_TRI, "Обновить"});
            if (sections(tab_)) h.push_back({P_DPAD, empty ? "Разделы" : "Вверх: разделы"});
            h.push_back({P_START, "Тема"});
        }
    }
    hints_row(h);
    if (list) return;
    if (tab_ == SEARCH) hit(W / 2.f - 200, empty ? 150 : 506, 400, empty ? 390 : 38, [this] { if (!grids_[SEARCH][0].loading) ask_search(); });
    else if (!g.error.empty()) hit(W / 2.f - 200, 150, 400, 390, [this] { load_tab(true); });
    else if (need_account) hit(W / 2.f - 200, 150, 400, 390, [this] { go_tab(PROFILE); });
}

// ---------------------------------------------------------------- drawing: account
static std::string ago(int64_t at) {
    int64_t m = (plat::wall_time() - at) / 60;
    return m < 1 ? "только что" : m < 60 ? std::to_string(m) + " мин назад" : m < 1440 ? std::to_string(m / 60) + " ч назад" : std::to_string(m / 1440) + " дн назад";
}
void App::draw_profile() {
    const float px = 60, py = 84, pw = W - 120, ph = 404;
    shadow(px, py, pw, ph, 28);
    rrect(px, py, pw, ph, 28, rgba(SURF), rgba(SURF2));
    auto button = [&](float x, float y, float w, Pad p, const std::string& l, bool main, uint32_t key) {
        if (main) hgrad(x, y, w, 48, 24, rgba(PINK), rgba(GRAD)); else rrect(x, y, w, 48, 24, rgba(ROW));
        float lw = 22 + 10 + text_w(18, l, BLACK), lx = x + (w - lw) / 2;
        pad(lx, y + 24, p);
        text(lx + 32, y + 13, 18, rgba(main ? WHITE : INK), l, BLACK);
        hit(x, y, w, 48, [this, key] { Input i; i.pressed = key; update_profile(i); });
    };
    if (store_.signed_in()) {
        if (dark()) { circle(px + 92, py + 96, 46, rgba(ROW)); circle(px + 92, py + 82, 15, rgba(INK2)); rrect(px + 66, py + 102, 52, 24, 12, rgba(INK2)); }
        else cat(px + 92, py + 104, 44, HAPPY, t_);
        text(px + 166, py + 56, 30, rgba(INK), fit(store_.account.name, 30, pw - 200, BLACK), BLACK);
        std::string st = syncing_ ? "Синхронизирую…" : !sync_error_.empty() ? sync_error_ : store_.synced_at ? "Синхронизировано " + ago(store_.synced_at) : "Ещё не синхронизировано";
        text(px + 166, py + 98, 17, rgba(INK2), fit(st, 17, pw - 200));
        const std::pair<size_t, const char*> stats[] = {{store_.favs.size(), "в любимом"}, {store_.history.size(), "в истории"}, {store_.collections.size(), "в коллекциях"}};
        for (int i = 0; i < 3; i++) {
            float w = (pw - 96) / 3, x = px + 32 + i * (w + 16);
            rrect(x, py + 172, w, 92, 20, rgba(ROW));
            text_c(x + w / 2, py + 184, 32, rgba(PINK_D), std::to_string(stats[i].first), BLACK);
            text_c(x + w / 2, py + 228, 16, rgba(INK2), stats[i].second);
        }
        button(px + 32, py + 320, 420, P_OK, "Синхронизировать", true, B_OK);
        button(px + 468, py + 320, pw - 500, P_SQ, "Выйти из аккаунта", false, B_SQ);
        hints_row({{P_OK, "Синхронизировать"}, {P_SQ, "Выйти"}, {P_START, "Тема"}});
        return;
    }
    if (login_ == LOGIN_OFF) {
        text_c(W / 2.f, py + 46, 30, rgba(INK), "Аккаунт AniLiberty", BLACK);
        float y = py + 104;
        for (auto& l : wrap("Любимое, прогресс серий и коллекции станут общими с сайтом и другими устройствами. То, что уже есть на консоли, добавится в аккаунт.", 18, 640)) { text_c(W / 2.f, y, 18, rgba(INK2), l); y += 26; }
        if (!login_error_.empty()) text_c(W / 2.f, py + 206, 18, rgba(dark() ? 0xFF8A8A : 0xD6336C), fit(login_error_, 18, 700, BLACK), BLACK);
        button(W / 2.f - 190, py + 250, 380, P_OK, "Войти по коду", true, B_OK);
        button(W / 2.f - 190, py + 312, 380, P_TRI, "Логин и пароль", false, B_TRI);
        hints_row({{P_OK, "По коду"}, {P_TRI, "Логин и пароль"}, {P_START, "Тема"}});
        return;
    }
    if (login_ == LOGIN_ASKING) {
        for (int i = 0; i < 3; i++) mark(W / 2.f - 34 + i * 34, py + ph / 2, 10 + 4 * float(std::sin(t_ * 6 - i)), rgba(PINK));
        hints_row({{P_BACK, "Отмена"}});
        return;
    }
    const float m = 7, q = kQrSize * m, box = q + 8 * m, qx = px + pw - box - 34, qy = py + (ph - box) / 2 - 12;
    rrect(qx, qy, box, box, 16, rgba(WHITE));
    for (int y = 0; y < kQrSize; y++) for (int x = 0; x < kQrSize;) { // runs of dark modules
        int e = x;
        while (e < kQrSize && kQr[y] >> (kQrSize - 1 - e) & 1) e++;
        if (e > x) rect(qx + (4 + x) * m, qy + (4 + y) * m, (e - x) * m, m, rgba(0x000000));
        x = e + 1;
    }
    text_c(qx + box / 2, qy + box + 8, 15, rgba(INK2), "Наведи камеру телефона");
    float x = px + 34;
    text(x, py + 34, 18, rgba(INK), "1. Открой страницу, где ты уже вошёл:", BLACK);
    text(x, py + 62, 17, rgba(PINK_D), kLinkPage, BLACK);
    text(x, py + 104, 18, rgba(INK), "2. Введи там этот код:", BLACK);
    std::string c = code_.size() == 6 ? code_.substr(0, 3) + " " + code_.substr(3) : code_;
    rrect(x, py + 140, 400, 112, 24, rgba(ROW));
    text_c(x + 200, py + 156, 60, rgba(INK), c, BLACK);
    text(x, py + 272, 17, rgba(INK2), "Код действует ещё " + mmss(std::max(0., code_until_ - t_)));
    for (int i = 0; i < 3; i++) mark(x + 8 + i * 18, py + 326, 5 + 2 * float(std::sin(t_ * 5 - i)), rgba(PINK));
    text(x + 62, py + 315, 17, rgba(INK2), fit(login_error_.empty() ? "Жду подтверждения" : login_error_, 17, 340));
    hints_row({{P_OK, "Проверить сейчас"}, {P_BACK, "Отмена"}});
}

// ---------------------------------------------------------------- drawing: release
static float chip(float x, float y, const std::string& s, uint32_t accent) {
    float w = text_w(15, s, BLACK) + 22;
    rrect(x, y, w, 25, 12.5f, rgba(accent, .26f));
    text(x + 11, y + 3, 15, rgba(tint(accent)), s, BLACK);
    return w + 7;
}
void App::draw_release() {
    shadow(14, 14, W - 28, 488, 26);
    rrect(14, 14, W - 28, 488, 26, rgba(SURF2, .96f), rgba(SURF, .96f));
    // Left column
    float px = 32, py = 34, pw = 214, ph = 306;
    shadow(px, py, pw, ph, 18, 1.6f);
    if (auto* t = images::get(card_.poster)) image(t, px, py, pw, ph);
    else { rrect(px, py, pw, ph, 18, rgba(SURF2), rgba(LILAC_L)); mark(px + pw / 2, py + ph / 2, 22 + 3 * float(std::sin(t_ * 5)), rgba(PINK_L)); }
    bool fav = store_.is_fav(card_.id);
    hgrad(px, 356, pw, 42, 21, rgba(fav ? PINK : PINK_L), rgba(fav ? PINK2 : PINK_L));
    std::string fl = fav ? "В любимом" : "В любимое";
    float fw = text_w(18, fl, BLACK) + 28, fx = px + (pw - fw) / 2;
    heart(fx + 9, 377, 9 + (fav ? .8f * float(std::sin(t_ * 5)) : 0), rgba(fav ? WHITE : PINK_D));
    text(fx + 28, 365, 18, rgba(fav ? WHITE : PINK_D), fl, BLACK);
    hit(px, 350, pw, 52, [this] { toggle_fav(card_); });
    if (rel_.rating > 0) {
        char b[16]; snprintf(b, sizeof b, "%.1f", rel_.rating);
        float rx = px + (pw - 40 - text_w(30, b, BLACK)) / 2;
        star(rx + 15, 432, 17, rgba(LEMON));
        text(rx + 40, 413, 30, rgba(INK), b, BLACK);
    }
    if (store_.collections.count(card_.id)) {
        std::string l = kCollectionNames[store_.collections[card_.id]];
        float w = text_w(16, l, BLACK) + 28;
        rrect(px + (pw - w) / 2, 460, w, 28, 14, rgba(MINT, .26f));
        text(px + (pw - w) / 2 + 14, 464, 16, rgba(tint(MINT)), l, BLACK);
        hit(px, 456, pw, 36, [this] { collection_menu(); });
    }
    // Right column
    float y = 32, rw = W - RX - 28;
    for (auto& l : title_lines_) { text(RX, y, 26, rgba(INK), l, BLACK); y += 32; }
    if (!rel_.name_en.empty()) { text(RX, y, 15, rgba(INK2), fit(rel_.name_en, 15, rw)); y += 24; }
    y += 2;
    if (!rel_error_.empty()) {
        if (!dark()) cat(RX + rw / 2, 260, 48, SAD, t_);
        text_c(RX + rw / 2, 330, 20, rgba(INK), fit(rel_error_, 20, rw, BLACK), BLACK);
        hit(RX, 160, rw, 300, [this] { load_release(); });
        hints_row({{P_OK, "Повторить"}, {P_BACK, "Назад"}});
        return;
    }
    if (rel_loading_) {
        for (int i = 0; i < 3; i++) mark(RX + rw / 2 - 34 + i * 34, 280, 10 + 4 * float(std::sin(t_ * 6 - i)), rgba(PINK));
        hints_row({{P_BACK, "Назад"}});
        return;
    }
    float x = RX;
    if (rel_.year) x += chip(x, y, std::to_string(rel_.year), LILAC);
    if (!rel_.type.empty()) x += chip(x, y, rel_.type, PINK);
    if (!rel_.age.empty()) x += chip(x, y, rel_.age, LEMON);
    x += chip(x, y, rel_.ongoing ? "Выходит" : "Вышел", MINT);
    if (x < W - 100) text(x + 4, y + 3, 15, rgba(INK2), fit(rel_.genres, 15, W - 36 - x));
    y += 33;
    for (auto& l : desc_) { text(RX, y, 16, rgba(INK), l); y += 22; }
    hit(RX, 90, rw, 120, [this] { if (!about_.empty()) { modal_ = ABOUT; about_scroll_ = 0; } });

    int n = int(rel_.episodes.size());
    std::string cnt = n ? "Серии: " + std::to_string(n) + (rel_.total > n ? " из " + std::to_string(rel_.total) : "") : "";
    text(RX, EP_Y - 32, 19, rgba(PINK_D), cnt, BLACK);
    if (rel_.blocked || !n) {
        if (!dark()) cat(RX + rw / 2, 352, 42, SAD, t_);
        text_c(RX + rw / 2, 412, 18, rgba(INK), rel_.blocked ? "Релиз закрыт правообладателем или для твоего региона" : "Серий для просмотра пока нет", BLACK);
        hints_row({{P_SQ, "Любимое"}, {P_TRI, "Ещё"}, {P_BACK, "Назад"}});
        return;
    }
    if (n > EP_ROWS) {
        float th = EP_ROWS * EP_H - 8, bh = std::max(24.f, th * EP_ROWS / n);
        rrect(W - 27, EP_Y, 5, th, 2.5f, rgba(PINK_L, .6f));
        rrect(W - 27, EP_Y + (th - bh) * ep_scroll_ / float(n - EP_ROWS), 5, bh, 2.5f, rgba(PINK));
    }
    int first = int(std::floor(ep_scroll_ + .5f));
    for (int r = 0; r < EP_ROWS && first + r < n; r++) {
        int i = first + r;
        auto& e = rel_.episodes[size_t(i)];
        float ry = EP_Y + float(r) * EP_H, w = rw - 12;
        bool sel = i == ep_sel_;
        double at = 0;
        float seen = store_.watched(rel_.id, e.ordinal, &at);
        if (sel) { shadow(RX, ry, w, 40, 20, 1.2f); hgrad(RX, ry, w, 40, 20, rgba(PINK), rgba(GRAD)); }
        else rrect(RX, ry, w, 40, 20, rgba(ROW));
        circle(RX + 22, ry + 20, 15, rgba(sel ? WHITE : PINK_L));
        bool done = store_.seen(rel_.id, e.ordinal);
        if (done) seen = seen > .92f || at < 10 ? 1 : seen; // a second viewing still shows its position
        if (done) { line(RX + 16, ry + 20, RX + 20.5f, ry + 25, 3, rgba(PINK_D)); line(RX + 20.5f, ry + 25, RX + 29, ry + 15, 3, rgba(PINK_D)); }
        else tri(RX + 18, ry + 13, RX + 18, ry + 27, RX + 30, ry + 20, rgba(sel ? PINK : PINK_D));
        uint32_t fg = rgba(sel ? WHITE : INK);
        std::string num = e.number() + " серия";
        float tx = RX + 48 + text(RX + 48, ry + 9, 18, fg, num, BLACK);
        std::string d = e.duration > 0 ? mmss(e.duration) : "";
        if (seen > 0 && seen <= .92f) d = mmss(at) + " / " + d;
        float dw = text_w(15, d);
        if (!e.name.empty()) text(tx + 12, ry + 10, 16, rgba(sel ? WHITE : INK2, sel ? .92f : 1), fit(e.name, 16, RX + w - dw - 34 - tx));
        text(RX + w - dw - 16, ry + 11, 15, rgba(sel ? WHITE : INK2), d);
        if (seen > 0 && seen <= .92f) { rrect(RX + 48, ry + 34, w - 80, 3, 1.5f, rgba(sel ? WHITE : PINK_L, sel ? .45f : 1)); rrect(RX + 48, ry + 34, (w - 80) * seen, 3, 1.5f, rgba(sel ? WHITE : PINK)); }
        hit(RX, ry, w, EP_H, [this, i] { play(i, true); });
    }
    hints_row({{P_OK, "Смотреть"}, {P_SQ, "Любимое"}, {P_TRI, "Ещё"}, {P_BACK, "Назад"}});
}

// ---------------------------------------------------------------- drawing: player
void App::draw_player() {
    rect(0, 0, W, H, rgba(0x000000));
    auto st = player_.state();
    if (ep_ >= int(rel_.episodes.size())) return;
    auto& e = rel_.episodes[size_t(ep_)];
    if (st == Player::FAILED) {
        background(t_);
        big_cat(SAD, "Не удалось запустить серию", player_.error(), t_);
        hints_row({{P_OK, "Повторить"}, {P_SQ, store_.hd ? "Включить 480p" : "Включить 720p"}, {P_BACK, "Назад"}});
        hit(W / 2.f - 200, 150, 400, 340, [this] { play(ep_, true); });
        return;
    }
    SpsInfo s;
    if (auto* t = player_.frame(s)) {
        float a = float(s.w * s.sar_w) / float(s.h * s.sar_h), w = W, h = W / a;
        if (h > H) { h = H; w = H * a; }
        // half a texel inside the crop, otherwise bilinear filtering pulls in padding
        float u0 = (s.crop_l + .5f) / t->w, v0 = (s.crop_t + .5f) / t->h, u1 = (s.crop_l + s.w - .5f) / t->w, v1 = (s.crop_t + s.h - .5f) / t->h;
        image(t, std::round((W - w) / 2), std::round((H - h) / 2), w, h, 1, u0, v0, u1, v1);
    }
    hit(0, 0, W, H, [this] { if (t_ - hud_at_ < 4) { player_.toggle_pause(); } hud_at_ = t_; });

    double dur = player_.duration(), pos = seek_to_ >= 0 ? seek_to_ : player_.pos();
    bool loading = st == Player::LOADING, next = ep_ + 1 < int(rel_.episodes.size());
    float a = st == Player::PAUSED || seek_to_ >= 0 ? 1 : float(std::min(1., std::max(0., (4.4 - (t_ - hud_at_)) / .4)));
    if (loading && seek_to_ < 0) {
        for (int i = 0; i < 3; i++) mark(W / 2.f - 34 + i * 34, H / 2.f, 11 + 3 * float(std::sin(t_ * 6 - i)), rgba(PINK));
    }
    std::string skip = e.op_stop > 0 && pos >= e.op_start && pos < e.op_stop - 1 ? "Пропустить опенинг" : e.ed_start > 0 && pos >= e.ed_start && next ? "Следующая серия" : "";
    if (!skip.empty() && !loading) {
        float w = hint_w(P_TRI, skip) + 8, y = a > .01f ? 400 : 480;
        rrect(W - w - 24, y, w, 38, 19, rgba(SURF, .95f));
        hint(W - w - 10, y + 19, P_TRI, skip, rgba(INK));
        hit(W - w - 24, y, w, 38, [this] { Input i; i.pressed = B_TRI; update_player(i); });
    }
    if (a <= .01f) return;

    rect(0, 0, W, 100, rgba(dark() ? 0x0B0C12 : 0x2A1330, .75f * a), rgba(dark() ? 0x0B0C12 : 0x2A1330, 0));
    rect(0, H - 150, W, 150, rgba(dark() ? 0x0B0C12 : 0x2A1330, 0), rgba(dark() ? 0x0B0C12 : 0x2A1330, .88f * a));
    text(28, 14, 22, rgba(WHITE, a), fit(rel_.name, 22, 720, BLACK), BLACK);
    text(28, 42, 17, rgba(WHITE, .75f * a), fit(e.number() + " серия" + (e.name.empty() ? "" : " · " + e.name), 17, 720));
    std::string q = store_.hd && !e.hls720.empty() ? "720p" : "480p";
    float qw = text_w(16, q, BLACK) + 22;
    rrect(W - 24 - qw, 20, qw, 27, 13.5f, rgba(PINK, a));
    text(W - 13 - qw, 24, 16, rgba(WHITE, a), q, BLACK);

    float bx = 84, bw = W - 168, by = 468;
    if (dur > 0) {
        auto X = [&](double v) { return bx + bw * float(std::min(1., std::max(0., v / dur))); };
        rrect(bx, by, bw, 8, 4, rgba(WHITE, .28f * a));
        rrect(bx, by, std::max(8.f, X(player_.buffered()) - bx), 8, 4, rgba(WHITE, .35f * a));
        if (e.op_stop > e.op_start && e.op_start >= 0) rect(X(e.op_start), by, X(e.op_stop) - X(e.op_start), 8, rgba(LEMON, .8f * a));
        if (e.ed_stop > e.ed_start && e.ed_start >= 0) rect(X(e.ed_start), by, X(e.ed_stop) - X(e.ed_start), 8, rgba(MINT, .8f * a));
        hgrad(bx, by, std::max(8.f, X(pos) - bx), 8, 4, rgba(PINK, a), rgba(PINK2, a));
        circle(X(pos), by + 4, 10, rgba(WHITE, a)); circle(X(pos), by + 4, 6, rgba(PINK, a));
        std::string p = mmss(pos), d = mmss(dur);
        text(bx - 14 - text_w(16, p, BLACK), by - 7, 16, rgba(WHITE, a), p, BLACK);
        text(bx + bw + 14, by - 7, 16, rgba(WHITE, a), d, BLACK);
        hit(bx - 10, by - 24, bw + 20, 50, nullptr);
        hits_.back().fn = [this, bx, bw, dur] { player_.seek(std::min(1.f, std::max(0.f, (touch_x_ - bx) / bw)) * dur); hud_at_ = t_; };
    }
    if (seek_to_ >= 0) {
        float w = text_w(34, mmss(seek_to_), BLACK) + 96;
        rrect(W / 2.f - w / 2, H / 2.f - 34, w, 68, 34, rgba(SURF, .94f));
        for (int i = 0; i < 2; i++) { float cx = W / 2.f + seek_dir_ * (w / 2 - 36 + i * 11) - (seek_dir_ > 0 ? 6 : -6); tri(cx, H / 2.f - 9, cx, H / 2.f + 9, cx + seek_dir_ * 11, H / 2.f, rgba(PINK)); }
        text_c(W / 2.f - seek_dir_ * 12, H / 2.f - 23, 34, rgba(INK), mmss(seek_to_), BLACK);
    } else if (st == Player::PAUSED) {
        circle(W / 2.f, H / 2.f, 44, rgba(SURF, .92f));
        rrect(W / 2.f - 17, H / 2.f - 19, 12, 38, 5, rgba(PINK)); rrect(W / 2.f + 5, H / 2.f - 19, 12, 38, 5, rgba(PINK));
    }
    if (a > .6f) {
        float x = 84;
        uint32_t c = rgba(WHITE, a);
        x += hint(x, 512, P_OK, player_.paused() ? "Играть" : "Пауза", c);
        x += hint(x, 512, P_DPAD, "Перемотка", c);
        x += hint(x, 512, P_SQ, "Качество", c);
        if (ep_ > 0) x += hint(x, 512, P_L, "Назад", c);
        if (next) x += hint(x, 512, P_R, "Дальше", c);
        hint(x, 512, P_BACK, "Выйти", c);
    }
}

// ---------------------------------------------------------------- modals, toast
void App::draw_modal() {
    rect(0, 0, W, H, rgba(dark() ? 0x000000 : 0x54365C, dark() ? .6f : .45f));
    hit(0, 0, W, H, [this] { modal_ = NONE; });
    if (modal_ == ABOUT) {
        rrect(90, 40, 780, 448, 28, rgba(SURF), rgba(SURF2));
        text(124, 56, 24, rgba(PINK_D), fit(rel_.name, 24, 700, BLACK), BLACK);
        int f = int(about_scroll_ + .5f);
        for (int i = 0; i < 14 && f + i < int(about_.size()); i++) text(124, 98 + i * 27, 18, rgba(INK), about_[size_t(f + i)]);
        if (about_.size() > 14) {
            float th = 370, bh = th * 14 / float(about_.size());
            rrect(846, 98, 5, th, 2.5f, rgba(PINK_L));
            rrect(846, 98 + (th - bh) * about_scroll_ / std::max(1.f, float(about_.size()) - 13), 5, bh, 2.5f, rgba(PINK));
        }
        hit(90, 40, 780, 448, [] {});
        hints_row({{P_DPAD, "Листать"}, {P_BACK, "Закрыть"}});
        return;
    }
    if (modal_ == MENU) {
        int n = int(menu_.size());
        float h = 76 + n * 50.f, y = (H - h) / 2 - 10;
        rrect(250, y, 460, h, 28, rgba(SURF), rgba(SURF2));
        hit(250, y, 460, h, [] {});
        text_c(W / 2.f, y + 18, 20, rgba(PINK_D), fit(menu_title_, 20, 410, BLACK), BLACK);
        for (int i = 0; i < n; i++) {
            float ry = y + 60 + i * 50.f;
            bool on = i == menu_sel_;
            if (on) hgrad(270, ry, 420, 42, 21, rgba(PINK), rgba(GRAD)); else rrect(270, ry, 420, 42, 21, rgba(ROW));
            text_c(W / 2.f, ry + 10, 18, rgba(on ? WHITE : INK), fit(menu_[size_t(i)].label, 18, 390, BLACK), BLACK);
            hit(270, ry, 420, 50, [this, i] { auto fn = menu_[size_t(i)].fn; modal_ = NONE; fn(); });
        }
        hints_row({{P_OK, "Выбрать"}, {P_BACK, "Закрыть"}});
        return;
    }
    rrect(120, 44, 720, 440, 28, rgba(SURF), rgba(SURF2));
    hit(120, 44, 720, 440, [] {});
    text(152, 62, 22, rgba(PINK_D), "Порядок", BLACK);
    text(500, 62, 22, rgba(PINK_D), "Жанр", BLACK);
    auto row = [&](float x, float y, float w, const std::string& s, bool on, bool focus) {
        if (on) hgrad(x, y, w, 37, 18.5f, rgba(focus ? PINK : PINK_L), rgba(focus ? GRAD : PINK_L));
        text(x + 18, y + 8, 18, rgba(on ? (focus ? WHITE : PINK_D) : INK), fit(s, 18, w - 30, on ? BLACK : BOLD), on ? BLACK : BOLD);
    };
    for (int i = 0; i < 6; i++) { row(144, 102 + i * 44.f, 300, kSortNames[i], i == f_sort_, f_col_ == 0); hit(144, 102 + i * 44.f, 300, 44, [this, i] { f_col_ = 0; f_sort_ = i; }); }
    int f = int(f_scroll_ + .5f), n = int(genres_.size()) + 1;
    if (genres_loading_) for (int i = 0; i < 3; i++) mark(620 + i * 26.f, 270, 8 + 3 * float(std::sin(t_ * 6 - i)), rgba(PINK));
    else for (int r = 0; r < 8 && f + r < n; r++) {
        int i = f + r;
        row(492, 102 + r * 44.f, 316, i ? genres_[size_t(i) - 1].name : "Все жанры", i == f_genre_, f_col_ == 1);
        hit(492, 102 + r * 44.f, 316, 44, [this, i] { f_col_ = 1; f_genre_ = i; });
    }
    hints_row({{P_DPAD, "Выбор"}, {P_OK, "Применить"}, {P_BACK, "Отмена"}});
    hit(W / 2.f - 80, 506, 160, 38, [this] { Input i; i.pressed = B_OK; update_modal(i); });
}
void App::draw_toast() {
    double d = t_ - toast_at_;
    if (d > 2.6) return;
    float k = float(std::min(1., std::min(d * 6, (2.6 - d) * 5))), w = text_w(18, toast_, BLACK) + 78;
    float x = (W - w) / 2, y = 84 - 20 * (1 - k);
    rrect(x, y, w, 42, 21, rgba(SURF, .97f * k));
    mark(x + 30, y + 21, 9, rgba(PINK, k));
    text(x + 54, y + 10, 18, rgba(INK, k), toast_, BLACK);
}
