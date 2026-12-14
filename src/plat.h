// Platform layer: everything that differs between PS Vita and the desktop test build.
#pragma once
#include <cstdint>
#include <functional>
#include <string>

enum Btn : uint32_t {
    B_UP = 1, B_DOWN = 2, B_LEFT = 4, B_RIGHT = 8, B_OK = 16, B_BACK = 32,
    B_SQ = 64, B_TRI = 128, B_L = 256, B_R = 512, B_START = 1024, B_SELECT = 2048
};

struct Input {
    uint32_t held = 0, pressed = 0, repeat = 0; // repeat = pressed + auto-repeat
    bool touching = false, tap = false;
    float tx = 0, ty = 0, dx = 0, dy = 0; // screen pixels (960x544)
};

namespace plat {
bool init(std::string& err);
void shutdown();
void poll(Input& in);

double now(); // monotonic seconds
void sleep_ms(int ms);
int64_t wall_time();
std::string clock_text();
int weekday(); // local, 0 = Monday
std::string random_id(); // 128 unpredictable bits as a UUID
int battery(); // percent, -1 = unknown
bool ok_is_cross();
void keep_awake();

std::string data_path(const std::string& name);
std::string asset_path(const std::string& name);
void make_dirs();
void log(const char* fmt, ...) __attribute__((format(printf, 1, 2))); // data/AniKawaii/log.txt, rewritten on every start
void prune_cache(const std::string& dir, size_t max_files);

using Thread = void*;
// prio: 0 = background, 1 = normal, 2 = realtime (audio). core: 0..2
Thread thread_start(const char* name, int prio, int core, std::function<void()> fn);
void thread_join(Thread t);

enum ImeKind { IME_TEXT, IME_LOGIN, IME_PASSWORD };
void ime_open(const std::string& title, const std::string& initial, ImeKind kind = IME_TEXT);
int ime_poll(std::string& out); // 0 = open, 1 = confirmed, -1 = cancelled / closed
}
