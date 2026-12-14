#pragma once
#include "api.h"
#include "plat.h"
#include "player.h"
#include "store.h"
#include <atomic>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

class App {
public:
    bool init(std::string& err);
    void shutdown();
    void frame(const Input& in);
    bool idle();            // tests: nothing is loading
    double now_playing() const { return player_.pos(); }
    Player::State player_state() const { return player_.state(); }
private:
    enum Screen { HOME, LIST, RELEASE, PLAYER }; // LIST = one titled grid opened from a release (franchise, similar)
    enum Tab { NEW, SCHEDULE, CATALOG, SEARCH, MINE, PROFILE, TABS };
    enum Modal { NONE, FILTER, ABOUT, MENU };
    enum { S_LATEST, S_RECOMMENDED, S_RANDOM };                 // sections of NEW
    enum { S_CONTINUE, S_FAVS, S_COLLECTIONS, SECTIONS = 7 };   // sections of MINE, then one per Collection
    enum Lane { L_MAIN, L_ACCOUNT, LANES };                     // a slow sync must not hold up the screens
    struct Grid {
        std::vector<Card> items;
        int sel = 0, page = 0, gen = 0;
        float scroll = 0, target = 0;
        bool more = false, loading = false, loaded = false;
        std::string error;
    };
    struct Nav { Screen screen; Card card; Grid list; std::string title; };
    struct MenuItem { std::string label; std::function<void()> fn; };
    struct Hit { float x, y, w, h; std::function<void()> fn; };

    // background API work
    using Done = std::function<void()>;
    void job(std::function<Done(Api&)> work, Lane lane = L_MAIN);
    void worker(Lane lane);
    void pump();

    Grid& grid() { return screen_ == LIST ? list_ : grids_[tab_][section_[tab_]]; }
    int sections(Tab t) const { return t == NEW ? 3 : t == SCHEDULE || t == MINE ? int(SECTIONS) : 0; }
    std::string section_name(Tab t, int i) const;
    void go_tab(Tab t) { tab_ = t; focus_at_ = t_; section_focus_ = false; }
    void go_section(int i) { section_[tab_] = i; focus_at_ = t_; }
    void load_tab(bool reset);
    void sync_local_tabs();
    void open_release(const Card& c);
    void open_list(const std::string& title, std::function<bool(Api&, std::vector<Card>&)> load);
    void remember();
    void go_back();
    void toggle_fav(const Card& c);
    void load_release();
    void play(int episode, bool resume);
    void leave_player();
    void save_progress(bool force);
    void ask_search();
    void ime_done(const std::string& s);
    void open_menu(const std::string& title, std::vector<MenuItem> items, int sel = 0);
    void release_menu();
    void collection_menu();
    void set_collection(int id, int c);

    // account
    void start_sync(bool full, bool loud = false);
    void login_by_code(bool again = false);
    void login_by_password(const std::string& password);
    void poll_login();
    void tick_account();
    void signed_in(const std::string& token, const Account& a);
    void sign_out();
    void toggle_theme();
    void toast(const std::string& s) { toast_ = s; toast_at_ = t_; }

    void update(const Input& in);
    void update_home(const Input& in);
    void update_profile(const Input& in);
    void update_release(const Input& in);
    void update_player(const Input& in);
    void update_modal(const Input& in);
    void draw_home();
    void draw_header();
    void draw_grid(Grid& g);
    void draw_sections();
    void draw_profile();
    void draw_release();
    void draw_player();
    void draw_modal();
    void draw_toast();
    void hit(float x, float y, float w, float h, std::function<void()> fn) { hits_.push_back({x, y, w, h, std::move(fn)}); }
    float hints_row(const std::vector<std::pair<int, std::string>>& h);
    int episode_to_continue() const;

    std::mutex jm_;
    std::deque<std::function<Done(Api&)>> jobs_[LANES];
    std::deque<Done> done_;
    std::atomic<int> busy_{0};
    std::atomic<bool> quit_{false};
    plat::Thread th_[LANES] = {};

    Store store_;
    double t_ = 0, dt_ = 0, toast_at_ = -10, focus_at_ = 0;
    std::string toast_;
    Screen screen_ = HOME;
    Modal modal_ = NONE;
    Tab tab_ = NEW;
    float tab_x_ = -1, tab_w_ = 0;
    Grid grids_[TABS][SECTIONS], list_;
    int section_[TABS] = {}, list_gen_ = 0;
    bool section_focus_ = false; // the d-pad is on the row of sections
    std::string list_title_;
    std::vector<Nav> nav_;
    CatalogQuery cat_, search_;
    std::vector<Genre> genres_;
    bool genres_loading_ = false;
    enum { IME_OFF, IME_SEARCH, IME_USER, IME_PASS } ime_ = IME_OFF;
    std::string menu_title_;
    std::vector<MenuItem> menu_;
    int menu_sel_ = 0;

    enum { LOGIN_OFF, LOGIN_ASKING, LOGIN_CODE } login_ = LOGIN_OFF;
    std::string device_, code_, user_, login_error_, sync_error_;
    double code_until_ = 0, poll_at_ = 0, pass_at_ = -1, sync_at_ = 0, pushed_at_ = 0, sign_out_at_ = -10;
    int codes_ = 0; // asked for in a row without an answer
    int login_gen_ = 0, collections_gen_ = 0;
    bool polling_ = false, syncing_ = false, sync_again_ = false;
    int f_col_ = 0, f_sort_ = 0, f_genre_ = 0;
    float f_scroll_ = 0;

    Card card_;
    Release rel_;
    bool rel_loading_ = false;
    int rel_gen_ = 0, ep_sel_ = 0;
    float ep_scroll_ = 0, about_scroll_ = 0;
    std::string rel_error_;
    std::vector<std::string> title_lines_, desc_, about_;

    Player player_;
    int ep_ = 0;
    double hud_at_ = 0, seek_to_ = -1, seek_at_ = 0, saved_at_ = 0;
    int seek_dir_ = 0;
    float touch_x_ = 0;
    bool in_modal_ = false;
    std::vector<Hit> hits_;
};
