#pragma once
#include <cstdint>
#include <functional>
#include <string>

// One Http object = one keep-alive connection pool. Not thread safe: use one per thread.
class Http {
public:
    using Sink = std::function<void(const uint8_t*, size_t)>;
    using Abort = std::function<bool()>;
    Http();
    ~Http();
    Http(const Http&) = delete;
    Http& operator=(const Http&) = delete;
    // Streams the body into sink, starting from byte `offset`. True on a complete 2xx response.
    bool get(const std::string& url, const Sink& sink, const Abort& abort = nullptr, uint64_t offset = 0);
    bool get(const std::string& url, std::string& body, const Abort& abort = nullptr);
    // API call: optional JSON payload and account token. Never follows redirects, so the token stays with the host we chose.
    bool call(const char* method, const std::string& url, const std::string& json, const std::string& token, std::string& body);
    long status = 0;
    long retry_after = 0; // seconds, as asked by the server together with 429 / 503
    bool aborted = false;
    std::string error; // human readable, Russian
private:
    struct Call { const char* method; const std::string* json; const std::string* token; };
    bool run(const std::string& url, const Sink& sink, const Abort& abort, uint64_t offset, const Call* call);
    void* c_;
};
void net_global_init();
std::string url_escape(const std::string& s);
