#pragma once
#include <string>
#include <utility>
#include <vector>

struct Json {
    enum Type { NUL, BOOL, NUM, STR, ARR, OBJ } type = NUL;
    bool b = false;
    double n = 0;
    std::string s;
    std::vector<Json> a;
    std::vector<std::pair<std::string, Json>> o;

    const Json& operator[](const char* key) const;
    const Json& at(size_t i) const;
    size_t size() const { return a.size(); }
    std::string str(const std::string& def = "") const { return type == STR ? s : def; }
    double num(double def = 0) const { return type == NUM ? n : def; }
    int i(int def = 0) const { return type == NUM && n > -2e9 && n < 2e9 ? int(n) : def; }
    bool yes() const { return type == BOOL && b; }

    static bool parse(const std::string& text, Json& out);
    static std::string quote(const std::string& s);
};
