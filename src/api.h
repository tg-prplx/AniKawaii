// AniLiberty (AniLibria) public API v1. Only HLS links are requested, torrents never are.
#pragma once
#include "net.h"
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

struct Card {
    int id = 0, year = 0;
    std::string name, poster; // poster = path on the API host
    std::string badge;        // what to show on the poster; not stored
    float progress = -1;      // 0..1 draws a progress bar; not stored
};
struct Episode {
    double ordinal = 0;
    std::string id, name, hls480, hls720, hls1080;
    int duration = 0, op_start = -1, op_stop = -1, ed_start = -1, ed_stop = -1;
    const std::string& url(bool hd) const;
    std::string number() const;
};
// Where the viewer stopped, as the account knows it.
struct Mark { std::string episode; double pos = 0; bool seen = false; int64_t at = 0; };
struct Release : Card {
    std::string name_en, type, age, genres, description;
    double rating = 0;
    int total = 0;
    bool ongoing = false, blocked = false;
    std::vector<Episode> episodes;
    std::vector<Mark> marks; // signed in only
};
struct Genre { int id; std::string name; };
struct CatalogQuery { std::string search; int sort = 0, genre = 0, page = 1; };
struct Watched { Card card; double ordinal = 0; int duration = 0; Mark mark; }; // one line of the account's history
struct Account { int id = 0; std::string name; };
enum Collection { C_NONE, C_WATCHING, C_PLANNED, C_WATCHED, C_POSTPONED, C_ABANDONED, C_COUNT };

extern const char* const kSortNames[6];
extern const char* const kCollectionNames[C_COUNT];

class Api {
public:
    bool latest(std::vector<Card>& out);
    bool recommended(std::vector<Card>& out, int for_release = 0);
    bool random(std::vector<Card>& out);
    bool schedule(std::vector<Card> (&days)[7]); // Monday first
    bool franchise(int release, std::vector<Card>& out, std::string& name);
    bool catalog(const CatalogQuery& q, std::vector<Card>& out, bool& more);
    bool release(int id, Release& out);
    bool genres(std::vector<Genre>& out);
    bool episode_ids(int release, Release& out); // only ids and numbers of the episodes

    // Signing in. The code is confirmed by the user on the site.
    bool login_code(const std::string& device, std::string& code, double& seconds);
    enum Poll { ACCEPTED, WAITING, EXPIRED, FAILED };
    Poll login_poll(const std::string& device, const std::string& code);
    bool login_password(const std::string& login, const std::string& password);
    bool logout();

    // Account, needs `token`.
    bool profile(Account& out);
    bool favourites(std::vector<Card>& out);
    bool set_favourites(const std::vector<int>& ids, bool on);
    bool history(std::vector<Watched>& out);
    bool send_marks(const std::vector<Mark>& marks);
    bool collections(std::map<int, int>& out); // release -> Collection
    bool set_collection(int release, int collection);
    bool collection_page(int collection, int page, std::vector<Card>& out, bool& more);

    std::string token, error;
    static int requests();       // sent so far, for tests
    static double pause_until(); // plat::now() until which the server asked everybody to wait, see "429" in api.cpp
    std::function<bool()> stop;  // checked during such a wait
    long http_status() const { return http_.status; }
    bool denied() const { return http_.status == 401 || http_.status == 403; }
private:
    bool fetch(const std::string& path, struct Json& out);
    bool call(const char* method, const std::string& path, const std::string& json, struct Json* out, bool with_token = true);
    Http http_;
};
std::string media_url(const std::string& path);
int64_t parse_time(const std::string& iso); // "2025-06-23T14:00:00+00:00" -> unix seconds, 0 = unreadable
extern const char* const kLinkPage; // where the code is confirmed, human readable
