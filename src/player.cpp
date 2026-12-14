#include "player.h"
#include "net.h"
#include <algorithm>
#include <cmath>
#include <cstring>

// net thread  --AU-->  video thread --Frame--> render thread
//             --AU-->  audio thread --PCM--> speakers (master clock)
// A far seek bumps epoch_: every thread drops its state. A seek inside the buffer only moves target_.

static constexpr double kBufferSec = 45;
static constexpr size_t kBufferBytes = 20u << 20;
static constexpr double kStartSec = 1.5;
using Lock = std::lock_guard<std::mutex>;

void Player::open(const std::string& url, double start) {
    close();
    url_ = url;
    quit_ = paused_ = failed_ = eof_ = video_done_ = audio_done_ = has_video_ = has_audio_ = known_ = false;
    buffering_ = true;
    decoded_ = dropped_ = seg_done_ = 0;
    duration_ = 0; buffered_ = start;
    target_ = int64_t(std::max(0., start) * 90000);
    clk_pos_ = std::max(0., start); clk_run_ = false;
    want_preview_ = true;
    plat::log("player: open %.1f %s", start, url.substr(0, url.find('?')).c_str());
    th_[0] = plat::thread_start("kawaii_net", 1, 0, [this] { net_main(); });
    th_[1] = plat::thread_start("kawaii_video", 1, 1, [this] { video_main(); });
    th_[2] = plat::thread_start("kawaii_audio", 2, 2, [this] { audio_main(); });
}

void Player::close() {
    quit_ = true;
    for (auto& t : th_) if (t) { plat::thread_join(t); t = nullptr; }
    for (auto* t : all_) gfx::destroy(t);
    all_.clear(); free_.clear(); ready_.clear(); vq_.clear(); aq_.clear();
    bytes_ = 0; shown_ = nullptr; want_tex_ = false; fmt_ = SpsInfo();
    err_.clear();
}

void Player::fail(const std::string& e) { Lock l(m_); if (!failed_) { plat::log("player: failed: %s", e.c_str()); err_ = e; failed_ = true; clk_run_ = false; } }
std::string Player::error() { Lock l(m_); return err_; }

double Player::pos() const {
    Lock l(m_);
    if (!clk_run_) return clk_pos_;
    return clk_pos_ + std::min(std::max(plat::now() - clk_at_, 0.), .15);
}

Player::State Player::state() const {
    if (failed_) return FAILED;
    if (known_ && audio_done_ && video_done_) {
        Lock l(m_);
        if (ready_.empty()) return ENDED;
    }
    if (buffering_) return LOADING;
    return paused_ ? PAUSED : PLAYING;
}

void Player::seek(double t) {
    if (failed_ || duration_ <= 0) return;
    t = std::min(std::max(t, 0.), std::max(0., duration_ - 3));
    double cur = pos();
    Lock l(m_);
    buffering_ = true;
    clk_run_ = false;
    clk_pos_ = t;
    target_ = int64_t(t * 90000);
    want_preview_ = true;
    if (t >= cur && t < buffered_ - .5) { // already downloaded: decode forward to the target
        while (ready_.size() > 1 && ready_.front().pts < target_) { free_.push_back(ready_.front().tex); ready_.pop_front(); }
        audio_done_ = false;
        skip_gen_++;
        return;
    }
    epoch_++;
    vq_.clear(); aq_.clear(); bytes_ = 0;
    for (auto& f : ready_) free_.push_back(f.tex);
    ready_.clear();
    eof_ = video_done_ = audio_done_ = false;
    buffered_ = t;
}

// ---------------------------------------------------------------- network
void Player::net_main() {
    Http http;
    Playlist pl;
    std::string url = url_, body;
    for (int depth = 0, tries = 0; depth < 3;) {
        if (!http.get(url, body, [this] { return quit_.load(); })) {
            if (quit_) return;
            if (++tries < 4 && !(http.status >= 400 && http.status < 500)) { plat::sleep_ms(700 * tries); continue; }
            return fail(http.error);
        }
        pl = parse_m3u8(body, url);
        if (!pl.variant.empty() && pl.segs.empty()) { url = pl.variant; depth++; continue; }
        break;
    }
    if (pl.encrypted) return fail("Эта серия зашифрована, Vita её не покажет");
    if (pl.segs.empty()) return fail("Плейлист серии пуст");
    duration_ = pl.duration;
    if (target_ / 90000. > pl.duration - 5) { Lock l(m_); target_ = 0; clk_pos_ = 0; buffered_ = 0; }

    TsDemux dx;
    while (!quit_) {
        int epoch = epoch_;
        dx.reset();
        double t = target_ / 90000.;
        size_t i = 0;
        while (i + 1 < pl.segs.size() && pl.segs[i + 1].start <= t) i++;
        int64_t base = INT64_MIN, seg_start = int64_t(pl.segs[i].start * 90000);
        std::deque<AU> early; // audio that precedes the first video PTS
        auto push = [&](AU&& u, bool video) {
            u.pts -= base; u.dts -= base;
            Lock l(m_);
            if (interrupted(epoch)) return;
            bytes_ += u.data.size();
            if (!video) buffered_ = std::max(buffered_.load(), u.pts / 90000.);
            else if (!dx.has_audio) buffered_ = std::max(buffered_.load(), u.dts / 90000.);
            (video ? vq_ : aq_).push_back(std::move(u));
        };
        auto anchor = [&](int64_t pts) {
            base = pts - seg_start;
            for (auto& a : early) push(std::move(a), false);
            early.clear();
        };
        dx.on_video = [&](AU&& u) {
            if (u.pts < 0) return;
            if (base == INT64_MIN) anchor(u.pts);
            push(std::move(u), true);
        };
        dx.on_audio = [&](AU&& u) {
            if (base == INT64_MIN && dx.has_video) { early.push_back(std::move(u)); return; }
            if (base == INT64_MIN) anchor(u.pts);
            push(std::move(u), false);
        };
        auto stop = [this, epoch] { return interrupted(epoch); };
        for (; i < pl.segs.size() && !interrupted(epoch); i++) {
            uint64_t got = 0;
            for (int tries = 0; !interrupted(epoch);) {
                uint64_t before = got;
                bool ok = http.get(pl.segs[i].url, [&](const uint8_t* p, size_t n) {
                    got += n;
                    dx.feed(p, n);
                    if (dx.got_pmt && !known_) {
                        { Lock l(m_); ainfo_ = dx.audio; }
                        has_video_ = dx.has_video; has_audio_ = dx.has_audio; known_ = true;
                    }
                    if (dx.audio.rate) { Lock l(m_); ainfo_ = dx.audio; }
                }, stop, got);
                if (ok || interrupted(epoch)) break;
                if (got > before) tries = 0; // progress: keep trying
                if (++tries > 8 || (http.status >= 400 && http.status < 500 && http.status != 416 && tries > 2)) return fail(http.error);
                if (http.status == 416) break; // everything was already received
                for (int k = 0; k < 10 * std::min(tries, 5) && !interrupted(epoch); k++) plat::sleep_ms(100);
            }
            if (interrupted(epoch)) break;
            dx.flush();
            seg_done_++;
            if (!known_) return fail("В этой серии непонятный формат видео");
            while (!interrupted(epoch)) {
                { Lock l(m_); if (bytes_ < kBufferBytes && buffered_ - clk_pos_ < kBufferSec) break; }
                plat::sleep_ms(50);
            }
        }
        { Lock l(m_); if (!interrupted(epoch)) eof_ = true; }
        while (!interrupted(epoch)) plat::sleep_ms(20);
    }
}

// ---------------------------------------------------------------- video
bool Player::wait_tex(gfx::Tex*& t, int epoch) {
    while (!t) {
        if (interrupted(epoch)) return false;
        { Lock l(m_); if (!free_.empty()) { t = free_.front(); free_.pop_front(); } }
        if (!t) plat::sleep_ms(3);
    }
    return true;
}

void Player::video_main() {
    VideoDecoder dec;
    bool opened = false;
    SpsInfo cur;
    gfx::Tex* tex = nullptr;
    std::string e;
    while (!quit_) {
        int epoch = epoch_, errors = 0;
        bool synced = false; // wait for the first access unit with an SPS
        if (opened) dec.flush();
        auto emit = [&](int64_t pts) {
            decoded_++;
            Lock l(m_);
            if (interrupted(epoch)) return;
            if (pts < target_) return; // pre-roll, the texture is reused
            ready_.push_back({tex, pts});
            tex = nullptr;
        };
        auto drain = [&] {
            int64_t pts = 0;
            while (opened && wait_tex(tex, epoch) && dec.drain(tex->px, tex->w, pts)) emit(pts);
        };
        while (!interrupted(epoch)) {
            AU au;
            bool have = false;
            {
                Lock l(m_);
                if (!interrupted(epoch) && !vq_.empty()) { au = std::move(vq_.front()); vq_.pop_front(); bytes_ -= au.data.size(); have = true; }
            }
            if (!have) {
                if (eof_ && !video_done_) {
                    { Lock l(m_); if (!vq_.empty()) continue; }
                    drain();
                    Lock l(m_);
                    if (!interrupted(epoch)) video_done_ = true;
                }
                plat::sleep_ms(4);
                continue;
            }
            SpsInfo s;
            if (find_sps(au.data.data(), au.data.size(), s)) {
                if (!opened || !s.same_format(cur)) {
                    if (opened) { drain(); dec.close(); opened = false; }
                    if (interrupted(epoch)) break;
                    // Old textures go away on the render thread; wait until it made new ones.
                    if (tex) { Lock l(m_); free_.push_back(tex); tex = nullptr; }
                    while (!interrupted(epoch)) { { Lock l(m_); if (ready_.empty()) break; } plat::sleep_ms(5); }
                    if (interrupted(epoch)) break;
                    { Lock l(m_); fmt_ = s; want_tex_ = true; }
                    if (!dec.open(s, e)) return fail(e);
                    opened = true; cur = s;
                    while (!interrupted(epoch)) { { Lock l(m_); if (!want_tex_) break; } plat::sleep_ms(3); }
                }
                synced = true;
            }
            if (!synced) continue;
            if (au.pts < target_) { // catching up with a seek: skip everything that cannot matter
                if (au.disposable) continue;
                Lock l(m_);
                size_t jump = 0;
                for (size_t i = 0; i < vq_.size(); i++) if (vq_[i].key && vq_[i].pts <= target_) jump = i + 1;
                if (jump && !interrupted(epoch)) {
                    for (size_t i = 0; i + 1 < jump; i++) { bytes_ -= vq_.front().data.size(); vq_.pop_front(); }
                    continue; // next up: the key frame closest to the target
                }
            }
            for (int spin = 0; wait_tex(tex, epoch);) {
                bool got = false;
                int64_t pts = 0;
                auto r = dec.decode(au, tex->px, tex->w, got, pts);
                if (got) emit(pts);
                if (r == VideoDecoder::AGAIN && ++spin < 2000) { if (!got) plat::sleep_ms(1); continue; }
                if (r == VideoDecoder::OK) errors = 0;
                else if (++errors > 120) return fail("Видеодекодер не справился с этой серией. Попробуй другое качество");
                break;
            }
        }
    }
}

// ---------------------------------------------------------------- audio + clock
void Player::audio_main() {
    AudioDecoder dec;
    AudioOut out;
    AdtsInfo cur;
    bool out_ok = false;
    std::vector<int16_t> pcm(4096 * 2), fifo;
    int16_t block[AudioOut::kBlock * 2];
    std::string e;
    while (!quit_) {
        int epoch = epoch_, gen = skip_gen_;
        int64_t fifo_pts = -1; // pts of fifo[0]
        fifo.clear();
        dec.flush();
        bool primed = false;
        int rate = cur.rate ? cur.rate : 48000;
        while (!interrupted(epoch) && gen == skip_gen_) {
            if (!known_) { plat::sleep_ms(5); continue; }
            if (!primed) { // gather enough data before the clock starts
                bool video_ok, audio_ok;
                {
                    Lock l(m_);
                    while (!aq_.empty() && aq_.front().pts + 1920 <= target_) { bytes_ -= aq_.front().data.size(); aq_.pop_front(); }
                    video_ok = !has_video_ || video_done_ || (!ready_.empty() && ready_.front().pts >= target_);
                    audio_ok = eof_ || buffered_ - target_ / 90000. >= kStartSec;
                }
                if (!video_ok || !audio_ok) { plat::sleep_ms(5); continue; }
                primed = true;
                buffering_ = false;
                plat::log("player: playing from %.1f, buffered %.1f, decoded %d", target_ / 90000., buffered_.load(), decoded_.load());
                if (fifo_pts < 0) fifo_pts = target_;
            }
            if (paused_) {
                { Lock l(m_); if (clk_run_) { clk_pos_ += std::min(std::max(plat::now() - clk_at_, 0.), .15); clk_run_ = false; } }
                plat::sleep_ms(10);
                continue;
            }
            // Fill one block
            while (fifo.size() < AudioOut::kBlock * 2 && !interrupted(epoch) && gen == skip_gen_) {
                AU au;
                bool have = false, wait = false;
                AdtsInfo ai;
                {
                    Lock l(m_);
                    if (!aq_.empty()) { au = std::move(aq_.front()); aq_.pop_front(); bytes_ -= au.data.size(); have = true; }
                    else if (!eof_ && has_audio_) wait = true;
                    ai = ainfo_;
                }
                if (have) {
                    if (ai.rate && (ai.rate != cur.rate || ai.channels != cur.channels)) {
                        if (!dec.open(ai, e)) return fail(e);
                        if (ai.rate != cur.rate) { out.close(); out_ok = out.open(ai.rate); fifo.clear(); }
                        cur = ai; rate = ai.rate;
                    }
                    if (fifo.empty()) fifo_pts = au.pts;
                    int n = dec.decode(au, pcm.data(), int(pcm.size() / 2));
                    if (n <= 0) { n = 1024; memset(pcm.data(), 0, size_t(n) * 4); } // broken frame = silence
                    fifo.insert(fifo.end(), pcm.begin(), pcm.begin() + n * 2);
                } else if (wait) { // ran dry: rebuffer
                    Lock l(m_);
                    if (clk_run_) { clk_run_ = false; clk_pos_ = fifo_pts / 90000.; }
                    target_ = std::max<int64_t>(target_, int64_t(clk_pos_ * 90000));
                    buffering_ = true;
                    primed = false;
                    break;
                } else {
                    // No more audio (or a silent video): keep the clock going until the pictures are over.
                    if (has_audio_ || !has_video_ || video_done_) {
                        Lock l(m_);
                        if (interrupted(epoch) || gen != skip_gen_) break;
                        if (video_done_ && ready_.empty()) { audio_done_ = true; clk_run_ = false; }
                        if (!has_video_ && eof_) { audio_done_ = video_done_ = true; clk_run_ = false; }
                    }
                    if (audio_done_) break;
                    fifo.resize(AudioOut::kBlock * 2, 0);
                }
            }
            if (audio_done_) { while (!interrupted(epoch) && gen == skip_gen_) plat::sleep_ms(10); break; }
            if (!primed || fifo.size() < AudioOut::kBlock * 2) continue;
            if (!out_ok) { out_ok = out.open(rate); if (!out_ok) return fail("Не удалось включить звук"); }
            memcpy(block, fifo.data(), sizeof block);
            fifo.erase(fifo.begin(), fifo.begin() + AudioOut::kBlock * 2);
            fifo_pts += 90000LL * AudioOut::kBlock / rate;
            out.write(block);
            Lock l(m_);
            if (interrupted(epoch) || gen != skip_gen_) break;
            clk_pos_ = std::max(0., fifo_pts / 90000. - out.latency());
            clk_at_ = plat::now();
            clk_run_ = true;
        }
    }
}

// ---------------------------------------------------------------- render thread
gfx::Tex* Player::frame(SpsInfo& info) {
    double p = pos();
    Lock l(m_);
    if (want_tex_) {
        for (auto* t : all_) gfx::destroy(t);
        all_.clear(); free_.clear(); ready_.clear(); shown_ = nullptr;
        int n = fmt_.coded_w > 1280 ? 4 : 7;
        for (int i = 0; i < n; i++) if (auto* t = gfx::create(fmt_.coded_w, fmt_.coded_h, gfx::VIDEO)) { all_.push_back(t); free_.push_back(t); }
        want_tex_ = false;
        if (free_.size() < 3 && !failed_) { failed_ = true; err_ = "Не хватило видеопамяти"; return nullptr; }
    }
    int64_t now = int64_t(p * 90000) + 750; // half a vblank early
    int popped = 0;
    while (!ready_.empty()) {
        bool fresh = want_preview_ && ready_.front().pts >= target_; // first picture after a seek, even when paused
        if (ready_.front().pts > now && !fresh) break;
        if (shown_) free_.push_back(shown_);
        shown_ = ready_.front().tex;
        ready_.pop_front();
        if (fresh) { want_preview_ = false; break; }
        popped++;
    }
    if (popped > 1) dropped_ += popped - 1;
    info = fmt_;
    return shown_;
}
