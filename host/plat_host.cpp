#include <cstdarg>
#include <cstdlib>
#include "../src/plat.h"
#include <chrono>
#include <ctime>
#include <filesystem>
#include <thread>
namespace fs = std::filesystem;
std::string g_host_ime = "евангелион"; // what the fake keyboard "types"
std::string g_host_data = "host_data/", g_host_assets = "assets/";
static int ime = 0;
namespace plat {
bool init(std::string&) { return true; }
void shutdown() {}
void poll(Input&) {}
double now() { static auto t0 = std::chrono::steady_clock::now(); return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); }
void sleep_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
int64_t wall_time() { return time(nullptr); }
std::string clock_text() { return "21:45"; }
int battery() { return 80; }
bool ok_is_cross() { return true; }
void keep_awake() {}
std::string data_path(const std::string& n) { return g_host_data + n; }
std::string asset_path(const std::string& n) { return g_host_assets + n; }
void log(const char* f, ...) { static const bool on = getenv("ANI_LOG"); if (!on) return; va_list a; va_start(a, f); fprintf(stderr, "[%.2f] ", now()); vfprintf(stderr, f, a); fputc(10, stderr); va_end(a); }
void make_dirs() { fs::create_directories(g_host_data + "cache"); }
void prune_cache(const std::string&, size_t) {}
Thread thread_start(const char*, int, int, std::function<void()> fn) { return new std::thread(std::move(fn)); }
void thread_join(Thread t) { auto* p = (std::thread*)t; p->join(); delete p; }
void ime_open(const std::string&, const std::string&, ImeKind) { ime = 3; }
int weekday() { time_t t = time(nullptr); return (localtime(&t)->tm_wday + 6) % 7; }
std::string random_id() { uint32_t v[4]; arc4random_buf(v, sizeof v); char b[40]; snprintf(b, sizeof b, "%08x-%04x-%04x-%04x-%04x%08x", v[0], v[1] >> 16, v[1] & 0xffff, v[2] >> 16, v[2] & 0xffff, v[3]); return b; }
int ime_poll(std::string& out) { if (--ime > 0) return 0; out = g_host_ime; return 1; }
}
