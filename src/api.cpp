#include "api.h"
#include "json.h"
#include "plat.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>

// Official mirrors of the same API; we stick to the first one that answers.
#ifndef ANI_HOSTS // tests point this at a local fake server
#define ANI_HOSTS "https://anilibria.top", "https://aniliberty.top", "https://api.anilibria.app"
#endif
static const char* const kHosts[] = {ANI_HOSTS};
static std::atomic<int> g_host{0};
static std::atomic<double> g_pause{0};
double Api::pause_until() { return g_pause; }
static std::atomic<int> g_requests{0};
int Api::requests() { return g_requests; }

static const char* const kSort[6] = {"FRESH_AT_DESC", "RATING_DESC", "YEAR_DESC", "YEAR_ASC", "FRESH_AT_ASC", "RATING_ASC"};
const char* const kSortNames[6] = {"Свежие серии", "Высокий рейтинг", "Самые новые", "Самые старые", "Давно обновлённые", "Низкий рейтинг"};

const char* const kCollectionNames[C_COUNT] = {"Нет в коллекциях", "Смотрю", "В планах", "Просмотрено", "Отложено", "Брошено"};
static const char* const kCollectionIds[C_COUNT] = {"", "WATCHING", "PLANNED", "WATCHED", "POSTPONED", "ABANDONED"};
const char* const kLinkPage = "aniliberty.top/auth/otp/link-device";

std::string media_url(const std::string& path) {
    if (path.empty() || path.compare(0, 4, "http") == 0) return path;
    return kHosts[g_host] + path;
}

const std::string& Episode::url(bool hd) const {
    if (hd && !hls720.empty()) return hls720;
    if (!hls480.empty()) return hls480;
    return hls720.empty() ? hls1080 : hls720;
}
std::string Episode::number() const {
    char b[32];
    if (std::fabs(ordinal - std::round(ordinal)) < .01) snprintf(b, sizeof b, "%d", int(std::round(ordinal)));
    else snprintf(b, sizeof b, "%.1f", ordinal);
    return b;
}

bool Api::fetch(const std::string& path, Json& out) { return call("GET", path, "", &out, false); }

bool Api::call(const char* method, const std::string& path, const std::string& json, Json* out, bool with_token) {
    static const std::string none;
    std::string body;
    constexpr int n = sizeof kHosts / sizeof *kHosts;
    int start = g_host;
    int polite = 0;
    for (int k = 0; k < n * 2; k++) { // two rounds: Wi-Fi often wakes up a little late
        if (k == n) plat::sleep_ms(600);
        while (plat::now() < g_pause && !(stop && stop())) plat::sleep_ms(50);
        if (stop && stop()) { error = "Отменено"; return false; }
        int h = (start + k) % n;
        g_requests++;
        if (http_.call(method, kHosts[h] + ("/api/v1/" + path), json, with_token ? token : none, body)) {
            if (!out || Json::parse(body, *out)) { g_host = h; return true; }
            error = "Сервер прислал непонятный ответ";
        } else error = http_.error;
        if (http_.status == 429 && polite < 3) { // too many requests: wait as long as asked, then the same once more
            double wait = http_.retry_after > 0 ? double(http_.retry_after) : double(3 << polite);
            plat::log("api: 429, server asks for %ld s", http_.retry_after);
            if (wait <= 65) { g_pause = std::max(g_pause.load(), plat::now() + wait); polite++; k--; continue; }
        }
        if (http_.status >= 400 && http_.status < 500) break; // the mirror would say the same
    }
    return false;
}

int64_t parse_time(const std::string& s) {
    int y, mo, d, h, mi, se, oh = 0, om = 0;
    char sign = '+';
    if (sscanf(s.c_str(), "%4d-%2d-%2dT%2d:%2d:%2d", &y, &mo, &d, &h, &mi, &se) != 6) return 0;
    size_t z = s.find_first_of("+-", 19);
    if (z != std::string::npos) { sign = s[z]; sscanf(s.c_str() + z + 1, "%2d:%2d", &oh, &om); }
    y -= mo <= 2; // days from civil, Howard Hinnant's formula
    int era = y / 400, yoe = y - era * 400, doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int64_t days = int64_t(era) * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
    return days * 86400 + h * 3600 + mi * 60 + se - (sign == '-' ? -1 : 1) * (oh * 3600 + om * 60);
}

static void read_card(const Json& j, Card& c) {
    c.id = j["id"].i();
    c.year = j["year"].i();
    c.name = j["name"]["main"].str("Без названия");
    c.poster = j["poster"]["src"].str();
}
static std::string episode_badge(const Json& ordinal) { return ordinal.num() > 0 ? std::to_string(int(ordinal.num())) + " серия" : ""; }
static void read_cards(const Json& list, std::vector<Card>& out) {
    for (auto& r : list.a) { Card c; read_card(r, c); if (c.year) c.badge = std::to_string(c.year); if (c.id) out.push_back(c); }
}
static bool more_pages(const Json& j) { const Json& p = j["meta"]["pagination"]; return p["current_page"].i() < p["total_pages"].i(); }
static const char* const kCardFields = "&include=id,name.main,poster.src,year";

bool Api::latest(std::vector<Card>& out) {
    Json j;
    if (!fetch("anime/releases/latest?limit=48&include=id,name.main,poster.src,year,latest_episode.ordinal", j)) return false;
    for (auto& r : j.a) { Card c; read_card(r, c); c.badge = episode_badge(r["latest_episode"]["ordinal"]); if (c.id) out.push_back(c); }
    return true;
}
bool Api::recommended(std::vector<Card>& out, int id) {
    Json j;
    if (!fetch("anime/releases/recommended?limit=12" + (id ? "&release_id=" + std::to_string(id) : "") + kCardFields, j)) return false; // the server allows 14
    read_cards(j, out);
    return true;
}
bool Api::random(std::vector<Card>& out) {
    Json j;
    if (!fetch(std::string("anime/releases/random?limit=12") + kCardFields, j)) return false;
    read_cards(j, out);
    return true;
}
bool Api::schedule(std::vector<Card> (&days)[7]) {
    Json j;
    if (!fetch("anime/schedule/week?include=release.id,release.name.main,release.poster.src,release.year,release.publish_day.value,next_release_episode_number", j)) return false;
    for (auto& x : j.a) {
        Card c;
        read_card(x["release"], c);
        c.badge = episode_badge(x["next_release_episode_number"]);
        int d = x["release"]["publish_day"]["value"].i();
        if (c.id && d >= 1 && d <= 7) days[d - 1].push_back(c);
    }
    return true;
}
bool Api::franchise(int id, std::vector<Card>& out, std::string& name) {
    Json j;
    const std::string f = "franchise_releases.";
    if (!fetch("anime/franchises/release/" + std::to_string(id) + "?include=name," + f + "sort_order," + f + "release.id," + f + "release.name.main," + f + "release.poster.src," + f + "release.year", j)) return false;
    if (!j.size()) return true;
    name = j.at(0)["name"].str();
    std::vector<std::pair<int, Card>> v;
    for (auto& x : j.at(0)["franchise_releases"].a) { Card c; read_card(x["release"], c); if (c.year) c.badge = std::to_string(c.year); if (c.id) v.push_back({x["sort_order"].i(), c}); }
    std::stable_sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.first < b.first; });
    for (auto& x : v) out.push_back(x.second);
    return true;
}

bool Api::catalog(const CatalogQuery& q, std::vector<Card>& out, bool& more) {
    std::string u = "anime/catalog/releases?limit=24&page=" + std::to_string(q.page) + "&f%5Bsorting%5D=" + kSort[q.sort];
    if (q.genre) u += "&f%5Bgenres%5D=" + std::to_string(q.genre);
    if (!q.search.empty()) u += "&f%5Bsearch%5D=" + url_escape(q.search);
    Json j;
    if (!fetch(u + kCardFields, j)) return false;
    read_cards(j["data"], out);
    more = more_pages(j);
    return true;
}

bool Api::genres(std::vector<Genre>& out) {
    Json j;
    if (!fetch("anime/catalog/references/genres", j)) return false;
    for (auto& g : j.a) out.push_back({g["id"].i(), g["name"].str()});
    return true;
}

bool Api::episode_ids(int id, Release& r) {
    Json j;
    if (!fetch("anime/releases/" + std::to_string(id) + "?include=id,episodes.id,episodes.ordinal", j)) return false;
    for (auto& e : j["episodes"].a) { Episode x; x.id = e["id"].str(); x.ordinal = e["ordinal"].num(); r.episodes.push_back(x); }
    return true;
}

static Mark read_mark(const Json& j) {
    Mark m;
    m.episode = j["release_episode_id"].str();
    m.pos = j["time"].num();
    m.seen = j["is_watched"].yes();
    m.at = parse_time(j["updated_at"].str());
    return m;
}
bool Api::release(int id, Release& r) {
    Json j;
    if (!fetch("anime/releases/" + std::to_string(id) +
               "?include=id,name,poster.src,year,type.description,age_rating.label,genres.name,description,rating.average,"
               "is_ongoing,episodes_total,is_blocked_by_geo,is_blocked_by_copyrights,episodes.id,episodes.ordinal,episodes.name,"
               "episodes.duration,episodes.hls_480,episodes.hls_720,episodes.hls_1080,episodes.opening,episodes.ending", j)) return false;
    read_card(j, r);
    r.name_en = j["name"]["english"].str();
    r.type = j["type"]["description"].str();
    r.age = j["age_rating"]["label"].str();
    r.description = j["description"].str();
    r.rating = j["rating"]["average"].num();
    r.ongoing = j["is_ongoing"].yes();
    r.total = j["episodes_total"].i();
    r.blocked = j["is_blocked_by_geo"].yes() || j["is_blocked_by_copyrights"].yes();
    for (auto& g : j["genres"].a) r.genres += (r.genres.empty() ? "" : ", ") + g["name"].str();
    for (auto& e : j["episodes"].a) {
        Episode x;
        x.ordinal = e["ordinal"].num();
        x.id = e["id"].str();
        x.name = e["name"].str();
        x.duration = e["duration"].i();
        x.hls480 = e["hls_480"].str();
        x.hls720 = e["hls_720"].str();
        x.hls1080 = e["hls_1080"].str();
        x.op_start = e["opening"]["start"].i(-1);
        x.op_stop = e["opening"]["stop"].i(-1);
        x.ed_start = e["ending"]["start"].i(-1);
        x.ed_stop = e["ending"]["stop"].i(-1);
        if (!x.url(true).empty()) r.episodes.push_back(std::move(x));
    }
    std::stable_sort(r.episodes.begin(), r.episodes.end(), [](const Episode& a, const Episode& b) { return a.ordinal < b.ordinal; });
    if (!token.empty()) { // progress from other devices is a bonus: no error if it is missing
        Json m;
        if (call("GET", "anime/releases/" + std::to_string(id) + "/episodes/timecodes", "", &m)) for (auto& x : m.a) r.marks.push_back(read_mark(x));
    }
    return true;
}

// ---------------------------------------------------------------- signing in
bool Api::login_code(const std::string& device, std::string& code, double& seconds) {
    Json j;
    if (!call("POST", "accounts/otp/get", "{\"device_id\":" + Json::quote(device) + "}", &j, false)) return false;
    code = j["otp"]["code"].str();
    seconds = j["remaining_time"].num(120);
    if (code.empty()) { error = "Сервер не выдал код"; return false; }
    return true;
}
Api::Poll Api::login_poll(const std::string& device, const std::string& code) {
    Json j;
    if (call("POST", "accounts/otp/login", "{\"device_id\":" + Json::quote(device) + ",\"code\":" + Json::quote(code) + "}", &j, false)) {
        token = j["token"].str();
        return token.empty() ? FAILED : ACCEPTED;
    }
    return http_.status == 401 ? WAITING : http_.status == 404 ? EXPIRED : FAILED;
}
bool Api::login_password(const std::string& login, const std::string& password) {
    Json j;
    if (!call("POST", "accounts/users/auth/login", "{\"login\":" + Json::quote(login) + ",\"password\":" + Json::quote(password) + "}", &j, false)) {
        if (http_.status == 401 || http_.status == 422) error = "Логин или пароль не подошли";
        return false;
    }
    token = j["token"].str();
    if (token.empty()) error = "Сервер не выдал ключ входа";
    return !token.empty();
}
bool Api::logout() { return call("POST", "accounts/users/auth/logout", "", nullptr); }

// ---------------------------------------------------------------- account
bool Api::profile(Account& a) {
    Json j;
    if (!call("GET", "accounts/users/me/profile?include=id,nickname,login", "", &j)) return false;
    a.id = j["id"].i();
    a.name = j["nickname"].str(j["login"].str());
    if (a.name.empty()) a.name = "Аккаунт " + std::to_string(a.id);
    if (!a.id) error = "Сервер прислал непонятный ответ";
    return a.id != 0;
}
bool Api::favourites(std::vector<Card>& out) {
    bool more = true;
    for (int page = 1; more && page <= 40; page++) {
        Json j;
        if (!call("GET", "accounts/users/me/favorites/releases?limit=50&f%5Bsorting%5D=CREATED_AT_DESC&page=" + std::to_string(page) + kCardFields, "", &j)) return false;
        read_cards(j["data"], out);
        more = more_pages(j);
    }
    return true;
}
bool Api::set_favourites(const std::vector<int>& ids, bool on) {
    if (ids.empty()) return true;
    std::string s;
    for (int id : ids) s += (s.empty() ? "[{" : ",{") + ("\"release_id\":" + std::to_string(id)) + "}";
    return call(on ? "POST" : "DELETE", "accounts/users/me/favorites", s + "]", nullptr);
}
bool Api::history(std::vector<Watched>& out) {
    bool more = true;
    for (int page = 1; more && page <= 3; page++) {
        Json j;
        const std::string e = ",release_episode.", r = ",release_episode.release.";
        if (!call("GET", "accounts/users/me/views/history?limit=50&page=" + std::to_string(page) + "&include=time,is_watched,updated_at,release_episode_id" + e + "id" + e + "ordinal" + e + "duration" +
                  r + "id" + r + "name.main" + r + "poster.src" + r + "year", "", &j)) return false;
        for (auto& x : j["data"].a) {
            Watched w;
            w.mark = read_mark(x);
            const Json& ep = x["release_episode"];
            if (w.mark.episode.empty()) w.mark.episode = ep["id"].str();
            read_card(ep["release"], w.card);
            w.ordinal = ep["ordinal"].num();
            w.duration = ep["duration"].i();
            if (w.card.id) out.push_back(w);
        }
        more = more_pages(j);
    }
    return true;
}
bool Api::send_marks(const std::vector<Mark>& marks) {
    for (size_t i = 0; i < marks.size(); i += 500) {
        std::string s;
        for (size_t k = i; k < std::min(marks.size(), i + 500); k++) {
            char b[64];
            snprintf(b, sizeof b, "\"time\":%.1f,\"is_watched\":%s,", marks[k].pos, marks[k].seen ? "true" : "false");
            s += (s.empty() ? "[{" : ",{") + std::string(b) + "\"release_episode_id\":" + Json::quote(marks[k].episode) + "}";
        }
        if (!call("POST", "accounts/users/me/views/timecodes", s + "]", nullptr)) return false;
    }
    return true;
}
static int collection_from(const std::string& s) { for (int i = 1; i < C_COUNT; i++) if (s == kCollectionIds[i]) return i; return C_NONE; }
bool Api::collections(std::map<int, int>& out) {
    Json j;
    if (!call("GET", "accounts/users/me/collections/ids", "", &j)) return false;
    for (auto& x : j.a) if (int c = collection_from(x.at(1).str())) out[x.at(0).i()] = c;
    return true;
}
bool Api::set_collection(int id, int c) {
    std::string s = "[{\"release_id\":" + std::to_string(id);
    if (c) s += std::string(",\"type_of_collection\":\"") + kCollectionIds[c] + "\"";
    return call(c ? "POST" : "DELETE", "accounts/users/me/collections", s + "}]", nullptr);
}
bool Api::collection_page(int c, int page, std::vector<Card>& out, bool& more) {
    Json j;
    if (!call("GET", std::string("accounts/users/me/collections/releases?limit=24&type_of_collection=") + kCollectionIds[c] + "&page=" + std::to_string(page) + kCardFields, "", &j)) return false;
    read_cards(j["data"], out);
    more = more_pages(j);
    return true;
}
