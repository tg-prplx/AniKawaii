#pragma once
#include "codec.h"
#include "gfx.h"
#include "media.h"
#include "plat.h"
#include <atomic>
#include <deque>
#include <mutex>
#include <string>

class Player {
public:
    enum State { LOADING, PLAYING, PAUSED, ENDED, FAILED };
    ~Player() { close(); }
    void open(const std::string& url, double start);
    void close(); // render thread
    void toggle_pause() { paused_ = !paused_; }
    void set_paused(bool p) { paused_ = p; }
    void seek(double t);
    State state() const;
    bool paused() const { return paused_; }
    double pos() const;
    double duration() const { return duration_; }
    double buffered() const { return buffered_; }
    std::string error();
    // Render thread, once per displayed frame. Returns the picture to show (may be null).
    gfx::Tex* frame(SpsInfo& info);

    struct Stats { int decoded, dropped, segments; };
    Stats stats() const { return {decoded_, dropped_, seg_done_}; }
private:
    struct Frame { gfx::Tex* tex; int64_t pts; };
    void net_main();
    void video_main();
    void audio_main();
    void fail(const std::string& e);
    bool interrupted(int epoch) const { return quit_ || epoch != epoch_; }
    bool wait_tex(gfx::Tex*& t, int epoch);

    std::string url_;
    plat::Thread th_[3] = {};
    std::atomic<bool> quit_{false}, paused_{false}, failed_{false}, eof_{false}, video_done_{false}, audio_done_{false}, buffering_{true}, has_video_{false}, has_audio_{false}, known_{false};
    std::atomic<int> epoch_{0}, skip_gen_{0}, decoded_{0}, dropped_{0}, seg_done_{0};
    std::atomic<double> duration_{0}, buffered_{0};
    std::atomic<int64_t> target_{0}; // 90 kHz: nothing before this is shown or heard

    mutable std::mutex m_; // guards everything below
    std::string err_;
    std::deque<AU> vq_, aq_;
    size_t bytes_ = 0;
    std::deque<Frame> ready_;
    std::deque<gfx::Tex*> free_;
    gfx::Tex* shown_ = nullptr;
    std::deque<gfx::Tex*> all_;
    SpsInfo fmt_; bool want_tex_ = false;
    AdtsInfo ainfo_;
    double clk_pos_ = 0, clk_at_ = 0; // media position at wall time; runs while !hold
    bool clk_run_ = false, want_preview_ = false;
};
