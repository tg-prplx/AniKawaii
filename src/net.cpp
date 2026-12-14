#include "net.h"
#include "plat.h"
#include <curl/curl.h>

void net_global_init() { curl_global_init(CURL_GLOBAL_DEFAULT); }

Http::Http() : c_(curl_easy_init()) {}
Http::~Http() { if (c_) curl_easy_cleanup((CURL*)c_); }

namespace {
struct Ctx { CURL* c; const Http::Sink* sink; const Http::Abort* abort; uint64_t offset, skip; bool checked; };
size_t on_write(char* p, size_t sz, size_t n, void* u) {
    Ctx& x = *(Ctx*)u;
    size_t len = sz * n;
    if (!x.checked) {
        long code = 0;
        curl_easy_getinfo(x.c, CURLINFO_RESPONSE_CODE, &code);
        x.checked = true;
        x.skip = x.offset && code == 200 ? x.offset : 0; // server ignored Range: drop what we already have
    }
    size_t drop = x.skip < len ? size_t(x.skip) : len;
    x.skip -= drop;
    if (len > drop) (*x.sink)((const uint8_t*)p + drop, len - drop);
    return len;
}
int on_progress(void* u, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    Ctx& x = *(Ctx*)u;
    return x.abort && *x.abort && (*x.abort)() ? 1 : 0;
}
}

bool Http::get(const std::string& url, const Sink& sink, const Abort& abort, uint64_t offset) { return run(url, sink, abort, offset, nullptr); }

bool Http::run(const std::string& url, const Sink& sink, const Abort& abort, uint64_t offset, const Call* call) {
    CURL* c = (CURL*)c_;
    status = retry_after = 0; aborted = false; error.clear();
    if (!c) { error = "Не удалось запустить сеть"; return false; }
    Ctx x{c, &sink, &abort, offset, 0, false};
    static const std::string ca = plat::asset_path("cacert.pem");
    curl_easy_reset(c); // keeps live connections and the TLS session cache
    curl_easy_setopt(c, CURLOPT_URL, url.c_str());
    curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "https");
    curl_easy_setopt(c, CURLOPT_REDIR_PROTOCOLS_STR, "https");
    curl_easy_setopt(c, CURLOPT_USERAGENT, "AniKawaii/1.1 (PS Vita homebrew)");
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(c, CURLOPT_CAINFO, ca.c_str());
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 12L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 512L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, 15L);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, offset ? nullptr : "gzip");
    curl_easy_setopt(c, CURLOPT_BUFFERSIZE, 65536L);
    curl_easy_setopt(c, CURLOPT_TCP_KEEPALIVE, 0L);
    curl_easy_setopt(c, CURLOPT_IPRESOLVE, (long)CURL_IPRESOLVE_V4);
    if (offset) curl_easy_setopt(c, CURLOPT_RESUME_FROM_LARGE, (curl_off_t)offset);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, on_write);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &x);
    curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, on_progress);
    curl_easy_setopt(c, CURLOPT_XFERINFODATA, &x);
    curl_slist* headers = nullptr;
    if (call) {
        headers = curl_slist_append(headers, "Accept: application/json");
        if (!call->token->empty()) headers = curl_slist_append(headers, ("Authorization: Bearer " + *call->token).c_str());
        if (!call->json->empty()) {
            headers = curl_slist_append(headers, "Content-Type: application/json");
            curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE, long(call->json->size()));
            curl_easy_setopt(c, CURLOPT_POSTFIELDS, call->json->c_str());
        } else if (*call->method == 'P') {
            curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE, 0L);
            curl_easy_setopt(c, CURLOPT_POSTFIELDS, "");
        }
        curl_easy_setopt(c, CURLOPT_CUSTOMREQUEST, call->method);
        curl_easy_setopt(c, CURLOPT_HTTPHEADER, headers);
        curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 0L);
    }
    char detail[CURL_ERROR_SIZE] = "";
    curl_easy_setopt(c, CURLOPT_ERRORBUFFER, detail);
    CURLcode r = curl_easy_perform(c);
    curl_easy_setopt(c, CURLOPT_ERRORBUFFER, nullptr);
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
    curl_off_t after = 0;
    if (curl_easy_getinfo(c, CURLINFO_RETRY_AFTER, &after) == CURLE_OK) retry_after = long(after);
    if (headers) { curl_easy_setopt(c, CURLOPT_HTTPHEADER, nullptr); curl_slist_free_all(headers); }
    if (r == CURLE_OK && call && status >= 300) { error = "Сервер переехал на другой адрес"; return false; }
    if (r == CURLE_OK) return true;
    if (r != CURLE_ABORTED_BY_CALLBACK) plat::log("net: curl %d (%s) http %ld %.80s", int(r), *detail ? detail : curl_easy_strerror(r), status, url.c_str());
    switch (r) {
    case CURLE_ABORTED_BY_CALLBACK: aborted = true; break;
    case CURLE_COULDNT_RESOLVE_HOST: error = "Не нахожу сервер. Проверь Wi-Fi"; break;
    case CURLE_COULDNT_CONNECT: error = "Сервер не отвечает"; break;
    case CURLE_OPERATION_TIMEDOUT: error = "Слишком медленная сеть"; break;
    case CURLE_HTTP_RETURNED_ERROR: error = status == 429 ? "Сервер просит подождать. Попробуй чуть позже" : "Сервер ответил ошибкой " + std::to_string(status); break;
    case CURLE_PEER_FAILED_VERIFICATION: error = "Ошибка сертификата. Проверь дату и время на консоли"; break;
    default: error = std::string("Сеть: ") + curl_easy_strerror(r);
    }
    return false;
}

bool Http::get(const std::string& url, std::string& body, const Abort& abort) {
    body.clear();
    return get(url, [&](const uint8_t* p, size_t n) { body.append((const char*)p, n); }, abort);
}

bool Http::call(const char* method, const std::string& url, const std::string& json, const std::string& token, std::string& body) {
    body.clear();
    Call k{method, &json, &token};
    return run(url, [&](const uint8_t* p, size_t n) { body.append((const char*)p, n); }, nullptr, 0, &k);
}

std::string url_escape(const std::string& s) {
    static const char* h = "0123456789ABCDEF";
    std::string r;
    for (unsigned char c : s) {
        if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-' || c == '_' || c == '.' || c == '~') r += char(c);
        else { r += '%'; r += h[c >> 4]; r += h[c & 15]; }
    }
    return r;
}
