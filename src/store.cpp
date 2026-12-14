#include "store.h"
#include "json.h"
#include "plat.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

static const char* const kFile = "kawaii.json";
static const char* const kAccountFile = "account.json"; // separate, so that the main file can be shared safely
static constexpr double kSeen = .92;

std::string Store::key(int r, double o) { char b[48]; snprintf(b, sizeof b, "%d:%g", r, o); return b; }

static Card card_from(const Json& j) { Card c; c.id = j["id"].i(); c.year = j["year"].i(); c.name = j["name"].str(); c.poster = j["poster"].str(); return c; }
static std::string card_to(const Card& c) {
    return "\"id\":" + std::to_string(c.id) + ",\"year\":" + std::to_string(c.year) + ",\"name\":" + Json::quote(c.name) + ",\"poster\":" + Json::quote(c.poster);
}
static bool read_file(const std::string& p, std::string& s) {
    FILE* f = fopen(p.c_str(), "rb");
    if (!f) return false;
    char b[4096];
    for (size_t n; (n = fread(b, 1, sizeof b, f)) > 0;) s.append(b, n);
    fclose(f);
    return true;
}

static bool read_json(const char* name, Json& j) {
    for (const char* ext : {"", ".new"}) { // ".new" survives if we were killed between remove and rename
        std::string s;
        if (read_file(plat::data_path(std::string(name) + ext), s) && Json::parse(s, j)) return true;
        j = Json();
    }
    return false;
}
static bool write_file(const char* name, const std::string& s) {
    std::string path = plat::data_path(name), tmp = path + ".new";
    FILE* f = fopen(tmp.c_str(), "wb");
    if (!f) return false;
    bool ok = fwrite(s.data(), 1, s.size(), f) == s.size();
    ok = fclose(f) == 0 && ok;
    if (!ok) { remove(tmp.c_str()); return false; }
    remove(path.c_str()); // the Vita filesystem does not rename over an existing file
    return rename(tmp.c_str(), path.c_str()) == 0;
}

void Store::load() {
    Json j;
    if (read_json(kAccountFile, j)) {
        token = j["token"].str();
        account.id = j["id"].i();
        account.name = j["name"].str();
    }
    j = Json();
    if (!read_json(kFile, j)) return;
    if (j["hd"].type == Json::BOOL) hd = j["hd"].yes();
    if (j["dark"].type == Json::BOOL) dark = j["dark"].yes();
    owner_ = j["owner"].i();
    for (auto& f : j["favs"].a) { Card c = card_from(f); if (c.id) favs.push_back(c); }
    for (auto& f : j["fav_ops"].a) fav_ops_[f.at(0).i()] = f.at(1).yes();
    for (auto& h : j["history"].a) {
        HistoryItem i;
        i.card = card_from(h);
        i.ep = h["ep"].str(); i.ordinal = h["ord"].num(); i.pos = h["pos"].num(); i.dur = h["dur"].num();
        i.at = int64_t(h["at"].num());
        if (i.card.id) history.push_back(i);
    }
    for (auto& e : j["eps"].o) {
        EpRec r;
        r.pos = e.second.at(0).num(); r.dur = e.second.at(1).num();
        r.at = int64_t(e.second.at(2).num());
        r.seen = e.second.size() > 3 ? e.second.at(3).yes() : r.dur > 0 && r.pos / r.dur > kSeen; // version 1.00 kept two numbers
        r.dirty = e.second.at(4).yes();
        r.id = e.second.at(5).str();
        eps_[e.first] = r;
    }
    if (token.empty()) return;
    for (auto& c : j["collections"].a) collections[c.at(0).i()] = c.at(1).i();
}

void Store::save() {
    if (!dirty_) return;
    auto yes = [](bool b) { return b ? "true" : "false"; };
    std::string s = std::string("{\"hd\":") + yes(hd) + ",\"dark\":" + yes(dark) + ",\"owner\":" + std::to_string(owner_) + ",\"favs\":[";
    for (size_t i = 0; i < favs.size(); i++) s += (i ? ",{" : "{") + card_to(favs[i]) + "}";
    s += "],\"fav_ops\":[";
    bool first = true;
    for (auto& f : fav_ops_) { s += (first ? "[" : ",[") + std::to_string(f.first) + "," + yes(f.second) + "]"; first = false; }
    s += "],\"collections\":[";
    first = true;
    for (auto& c : collections) { s += (first ? "[" : ",[") + std::to_string(c.first) + "," + std::to_string(c.second) + "]"; first = false; }
    s += "],\"history\":[";
    for (size_t i = 0; i < history.size(); i++) {
        auto& h = history[i];
        char b[128];
        snprintf(b, sizeof b, ",\"ord\":%g,\"pos\":%.0f,\"dur\":%.0f,\"at\":%lld}", h.ordinal, h.pos, h.dur, (long long)h.at);
        s += (i ? ",{" : "{") + card_to(h.card) + ",\"ep\":" + Json::quote(h.ep) + b;
    }
    s += "],\"eps\":{";
    first = true;
    for (auto& e : eps_) {
        char b[128];
        snprintf(b, sizeof b, "\":[%.0f,%.0f,%lld,%s,%s,", e.second.pos, e.second.dur, (long long)e.second.at, yes(e.second.seen), yes(e.second.dirty));
        s += (first ? "\"" : ",\"") + e.first + b + Json::quote(e.second.id) + "]";
        first = false;
    }
    s += "}}";
    if (write_file(kFile, s)) dirty_ = false;
}
void Store::save_account() const {
    if (token.empty()) {
        for (const char* ext : {"", ".new"}) remove(plat::data_path(std::string(kAccountFile) + ext).c_str());
        return;
    }
    write_file(kAccountFile, "{\"token\":" + Json::quote(token) + ",\"id\":" + std::to_string(account.id) + ",\"name\":" + Json::quote(account.name) + "}");
}

bool Store::is_fav(int id) const { return std::any_of(favs.begin(), favs.end(), [&](const Card& c) { return c.id == id; }); }
void Store::toggle_fav(const Card& c) {
    auto i = std::find_if(favs.begin(), favs.end(), [&](const Card& x) { return x.id == c.id; });
    bool add = i == favs.end();
    if (add) favs.insert(favs.begin(), c); else favs.erase(i);
    if (owner_) fav_ops_[c.id] = add; // before the first sign-in the whole list is "to be sent"
    dirty_ = true;
}
void Store::progress(const Card& c, const Episode& e, double pos, double dur) {
    if (dur <= 0) return;
    EpRec& r = eps_[key(c.id, e.ordinal)];
    r.pos = pos; r.dur = dur; r.at = plat::wall_time(); r.dirty = true;
    r.seen = r.seen || pos / dur > kSeen;
    if (!e.id.empty()) r.id = e.id;
    auto i = std::find_if(history.begin(), history.end(), [&](const HistoryItem& h) { return h.card.id == c.id; });
    if (i != history.end()) history.erase(i);
    HistoryItem h;
    h.card = c; h.ep = e.number(); h.ordinal = e.ordinal; h.pos = pos; h.dur = dur; h.at = r.at;
    history.insert(history.begin(), h);
    if (history.size() > 100) history.resize(100);
    dirty_ = true;
}
float Store::watched(int r, double o, double* pos) const {
    auto i = eps_.find(key(r, o));
    if (pos) *pos = i == eps_.end() ? 0 : i->second.pos;
    return i == eps_.end() || i->second.dur <= 0 ? 0 : float(std::min(1., i->second.pos / i->second.dur));
}
bool Store::seen(int r, double o) const { auto i = eps_.find(key(r, o)); return i != eps_.end() && i->second.seen; }
const HistoryItem* Store::last(int r) const { for (auto& h : history) if (h.card.id == r) return &h; return nullptr; }

// ---------------------------------------------------------------- account
void Store::sign_in(const std::string& k, const Account& a) {
    if (owner_ && owner_ != a.id) { // somebody else's lists must not leak into this account
        favs.clear(); history.clear(); eps_.clear(); fav_ops_.clear();
    } else if (!owner_) { // first sign-in: everything collected so far goes to the account
        for (auto& c : favs) fav_ops_[c.id] = true;
        for (auto& e : eps_) e.second.dirty = true;
    }
    token = k; account = a; owner_ = a.id;
    collections.clear();
    synced_at = 0;
    dirty_ = true;
    save_account();
    save();
}
void Store::sign_out() {
    token.clear(); account = Account(); collections.clear();
    synced_at = 0;
    dirty_ = true;
    save_account();
    save();
}
Sync Store::begin_sync(bool full) const {
    Sync s;
    s.full = full;
    for (auto& f : fav_ops_) (f.second ? s.add : s.del).push_back(f.first);
    for (auto& e : eps_) if (e.second.dirty) {
        Sync::Ep x;
        if (sscanf(e.first.c_str(), "%d:%lf", &x.release, &x.ordinal) != 2) continue;
        x.rec = e.second;
        s.eps.push_back(x);
    }
    return s;
}
bool Store::take(int release, double ordinal, double dur, const Mark& m) {
    EpRec& r = eps_[key(release, ordinal)];
    if (r.id.empty()) r.id = m.episode;
    if (r.at >= m.at) return false;
    r.pos = m.pos; r.seen = m.seen; r.at = m.at; r.dirty = false;
    if (dur > 0) r.dur = dur;
    return dirty_ = true;
}
void Store::apply_marks(const Release& r) {
    for (auto& e : r.episodes) {
        auto i = eps_.find(key(r.id, e.ordinal));
        if (i != eps_.end() && i->second.id.empty()) { i->second.id = e.id; dirty_ = true; }
        for (auto& m : r.marks) if (m.episode == e.id) take(r.id, e.ordinal, e.duration, m);
    }
}
void Store::apply(const Sync& s) {
    if (s.favs_sent) {
        for (auto* l : {&s.add, &s.del}) for (int id : *l) {
            auto i = fav_ops_.find(id);
            if (i != fav_ops_.end() && i->second == (l == &s.add)) fav_ops_.erase(i); // unless changed back meanwhile
        }
        dirty_ = true;
    }
    if (s.favs_ok) {
        std::vector<Card> v;
        for (auto& c : favs) { auto i = fav_ops_.find(c.id); if (i != fav_ops_.end() && i->second) v.push_back(c); }
        for (auto& c : s.favs) if (!fav_ops_.count(c.id)) v.push_back(c);
        favs = std::move(v);
        dirty_ = true;
    }
    for (auto& e : s.eps) if (e.sent) {
        auto i = eps_.find(key(e.release, e.ordinal));
        if (i == eps_.end()) continue;
        if (i->second.id.empty()) i->second.id = e.rec.id;
        if (i->second.at == e.rec.at && i->second.pos == e.rec.pos) i->second.dirty = false;
        dirty_ = true;
    }
    if (s.history_ok) {
        for (auto& w : s.history) {
            take(w.card.id, w.ordinal, w.duration, w.mark);
            auto i = std::find_if(history.begin(), history.end(), [&](const HistoryItem& h) { return h.card.id == w.card.id; });
            if (i != history.end() && i->at >= w.mark.at) continue;
            Episode e;
            e.ordinal = w.ordinal;
            HistoryItem h;
            h.card = w.card; h.ep = e.number(); h.ordinal = w.ordinal; h.pos = w.mark.pos; h.dur = w.duration; h.at = w.mark.at;
            if (i != history.end()) *i = h; else history.push_back(h);
        }
        std::stable_sort(history.begin(), history.end(), [](const HistoryItem& a, const HistoryItem& b) { return a.at > b.at; });
        if (history.size() > 100) history.resize(100);
        dirty_ = true;
    }
    if (s.collections_ok) { collections = s.collections; dirty_ = true; }
    if (s.full && s.favs_ok && s.history_ok && s.collections_ok) synced_at = plat::wall_time();
    if (s.account.id && s.account.name != account.name) { account.name = s.account.name; save_account(); }
}

// ---------------------------------------------------------------- the exchange itself, API thread
void Sync::run(Api& api) {
    auto fail = [&] { if (error.empty()) error = api.error; };
    auto rejected = [&] { return api.http_status() == 404 || api.http_status() == 422; }; // will never be accepted: do not retry forever
    if (full && !api.profile(account)) { expired = api.denied(); fail(); return; }
    favs_sent = (api.set_favourites(add, true) || rejected()) && (api.set_favourites(del, false) || rejected());
    if (!favs_sent) fail();
    if (full) {
        favs_ok = api.favourites(favs);
        if (!favs_ok) fail();
        history_ok = api.history(history);
        if (!history_ok) fail();
        collections_ok = api.collections(collections);
        if (!collections_ok) fail();
    }
    // Progress saved by version 1.00 or while signed out may not know its episode id yet.
    std::map<int, Release> looked_up;
    std::vector<Mark> marks;
    std::vector<size_t> which;
    for (size_t i = 0; i < eps.size(); i++) {
        auto& e = eps[i];
        if (e.rec.id.empty()) {
            auto it = looked_up.find(e.release);
            if (it == looked_up.end()) {
                if (looked_up.size() >= 20) continue; // the rest next time
                Release r;
                if (!api.episode_ids(e.release, r) && !rejected()) { fail(); continue; }
                it = looked_up.emplace(e.release, std::move(r)).first;
            }
            for (auto& x : it->second.episodes) if (std::fabs(x.ordinal - e.ordinal) < .01) e.rec.id = x.id;
            if (e.rec.id.empty()) { e.sent = true; continue; } // the episode is gone
        }
        bool newer = false;
        for (auto& w : history) newer = newer || (w.mark.episode == e.rec.id && w.mark.at > e.rec.at);
        if (newer) continue; // apply() takes the account's version
        marks.push_back({e.rec.id, e.rec.pos, e.rec.seen, e.rec.at});
        which.push_back(i);
    }
    if (full && !history_ok) return; // cannot tell which side is newer
    if (marks.empty()) return;
    if (api.send_marks(marks) || rejected()) for (size_t i : which) eps[i].sent = true;
    else fail();
}
