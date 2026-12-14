#include "json.h"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

static const Json kNull;

const Json& Json::operator[](const char* key) const {
    for (auto& kv : o) if (kv.first == key) return kv.second;
    return kNull;
}
const Json& Json::at(size_t i) const { return i < a.size() ? a[i] : kNull; }

namespace {
struct Parser {
    const char *p, *e;
    void ws() { while (p < e && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) p++; }
    static void utf8(std::string& s, uint32_t c) {
        if (c < 0x80) s += char(c);
        else if (c < 0x800) { s += char(0xC0 | c >> 6); s += char(0x80 | (c & 63)); }
        else if (c < 0x10000) { s += char(0xE0 | c >> 12); s += char(0x80 | (c >> 6 & 63)); s += char(0x80 | (c & 63)); }
        else { s += char(0xF0 | c >> 18); s += char(0x80 | (c >> 12 & 63)); s += char(0x80 | (c >> 6 & 63)); s += char(0x80 | (c & 63)); }
    }
    bool hex4(uint32_t& v) {
        if (e - p < 4) return false;
        v = 0;
        for (int i = 0; i < 4; i++) {
            char c = *p++;
            int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
            if (d < 0) return false;
            v = v << 4 | uint32_t(d);
        }
        return true;
    }
    bool string(std::string& s) {
        if (p >= e || *p != '"') return false;
        p++;
        while (p < e) {
            const char* q = p;
            while (p < e && *p != '"' && *p != '\\') p++;
            s.append(q, p - q);
            if (p >= e) return false;
            if (*p++ == '"') return true;
            if (p >= e) return false;
            char c = *p++;
            switch (c) {
            case 'n': s += '\n'; break;
            case 't': s += '\t'; break;
            case 'r': break;
            case 'b': case 'f': break;
            case 'u': {
                uint32_t u, l;
                if (!hex4(u)) return false;
                if (u >= 0xD800 && u < 0xDC00) {
                    if (e - p >= 6 && p[0] == '\\' && p[1] == 'u') {
                        p += 2;
                        if (!hex4(l)) return false;
                        u = l >= 0xDC00 && l < 0xE000 ? 0x10000 + ((u - 0xD800) << 10) + (l - 0xDC00) : 0xFFFD;
                    } else u = 0xFFFD;
                } else if (u >= 0xDC00 && u < 0xE000) u = 0xFFFD;
                if (u) utf8(s, u);
                break;
            }
            default: s += c;
            }
        }
        return false;
    }
    bool lit(const char* w) {
        size_t n = strlen(w);
        if (size_t(e - p) < n || memcmp(p, w, n)) return false;
        p += n;
        return true;
    }
    bool value(Json& j, int depth) {
        if (depth > 48) return false;
        ws();
        if (p >= e) return false;
        switch (*p) {
        case '{':
            j.type = Json::OBJ; p++; ws();
            if (p < e && *p == '}') { p++; return true; }
            for (;;) {
                ws();
                j.o.emplace_back();
                auto& kv = j.o.back();
                if (!string(kv.first)) return false;
                ws();
                if (p >= e || *p++ != ':') return false;
                if (!value(kv.second, depth + 1)) return false;
                ws();
                if (p >= e) return false;
                char c = *p++;
                if (c == '}') return true;
                if (c != ',') return false;
            }
        case '[':
            j.type = Json::ARR; p++; ws();
            if (p < e && *p == ']') { p++; return true; }
            for (;;) {
                j.a.emplace_back();
                if (!value(j.a.back(), depth + 1)) return false;
                ws();
                if (p >= e) return false;
                char c = *p++;
                if (c == ']') return true;
                if (c != ',') return false;
            }
        case '"': j.type = Json::STR; return string(j.s);
        case 't': j.type = Json::BOOL; j.b = true; return lit("true");
        case 'f': j.type = Json::BOOL; return lit("false");
        case 'n': return lit("null");
        default: {
            char buf[40]; size_t n = 0;
            while (p < e && n < sizeof buf - 1 && (strchr("+-.eE", *p) || (*p >= '0' && *p <= '9')) && *p) buf[n++] = *p++;
            buf[n] = 0;
            char* end;
            j.n = strtod(buf, &end);
            j.type = Json::NUM;
            return n && end == buf + n;
        }
        }
    }
};
}

bool Json::parse(const std::string& t, Json& out) {
    Parser ps{t.data(), t.data() + t.size()};
    out = Json();
    if (!ps.value(out, 0)) { out = Json(); return false; }
    ps.ws();
    return ps.p == ps.e;
}

std::string Json::quote(const std::string& s) {
    std::string r = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { r += '\\'; r += char(c); }
        else if (c < 0x20) { char b[8]; snprintf(b, sizeof b, "\\u%04x", c); r += b; }
        else r += char(c);
    }
    return r + '"';
}
