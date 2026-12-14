// Favourites, history, settings. One small JSON file on the memory card; the account key lives in its own file.
// Everything works without an account. With one, local changes are queued (dirty marks, fav_ops_) and exchanged by Sync.
#pragma once
#include "api.h"
#include <map>
#include <string>
#include <vector>

struct HistoryItem { Card card; std::string ep; double ordinal = 0, pos = 0, dur = 0; int64_t at = 0; };
struct EpRec { double pos = 0, dur = 0; int64_t at = 0; bool seen = false, dirty = false; std::string id; };

// One exchange with the account. Filled by Store::begin_sync, run() on the API thread, then Store::apply.
struct Sync {
    struct Ep { int release; double ordinal; EpRec rec; bool sent = false; };
    bool full = false;            // false = only send what changed
    std::vector<int> add, del;    // favourites
    std::vector<Ep> eps;
    // results
    bool favs_sent = false, favs_ok = false, history_ok = false, collections_ok = false, expired = false;
    std::string error;
    Account account;
    std::vector<Card> favs;
    std::vector<Watched> history;
    std::map<int, int> collections;
    void run(Api& api);
};

class Store {
public:
    void load();
    void save(); // atomic, only when something changed
    bool is_fav(int id) const;
    void toggle_fav(const Card& c);
    void progress(const Card& c, const Episode& e, double pos, double dur);
    // 0..1 position inside the episode, seconds in *pos
    float watched(int release, double ordinal, double* pos = nullptr) const;
    bool seen(int release, double ordinal) const; // finished at least once
    const HistoryItem* last(int release) const;
    std::vector<Card> favs;            // newest first
    std::vector<HistoryItem> history;  // newest first
    bool hd = true, dark = true;
    void touch() { dirty_ = true; }

    // account
    bool signed_in() const { return !token.empty(); }
    void sign_in(const std::string& key, const Account& a);
    void sign_out(); // the lists stay on the console
    Sync begin_sync(bool full) const;
    void apply(const Sync& s);
    void apply_marks(const Release& r); // progress of one release from other devices
    std::string token;
    Account account;
    std::map<int, int> collections; // release -> Collection, only while signed in
    int64_t synced_at = 0;
private:
    bool take(int release, double ordinal, double dur, const Mark& m); // true = the account knows better
    static std::string key(int release, double ordinal);
    void save_account() const;
    std::map<std::string, EpRec> eps_; // "release:ordinal"
    std::map<int, bool> fav_ops_;      // not sent yet: release -> added / removed
    int owner_ = 0;                    // whose data this is, also after signing out
    bool dirty_ = false;
};
