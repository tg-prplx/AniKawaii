// HLS playlist parsing, MPEG-TS demuxing and H.264 SPS parsing. Pure portable code.
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

struct Segment { std::string url; double start, dur; };
struct Playlist { std::vector<Segment> segs; std::string variant; double duration = 0; bool encrypted = false; };
Playlist parse_m3u8(const std::string& text, const std::string& base_url);
std::string resolve_url(const std::string& base, const std::string& ref);

struct AU {
    std::vector<uint8_t> data;
    int64_t pts = -1, dts = -1;          // 90 kHz
    bool key = false, disposable = false; // video: IDR / never used as a reference
};

struct SpsInfo {
    int coded_w = 0, coded_h = 0, crop_l = 0, crop_t = 0, w = 0, h = 0, refs = 0, sar_w = 1, sar_h = 1;
    bool same_format(const SpsInfo& o) const { return coded_w == o.coded_w && coded_h == o.coded_h && refs == o.refs; }
};
bool find_sps(const uint8_t* annexb, size_t n, SpsInfo& out);

struct AdtsInfo { int rate = 0, channels = 0; };

class TsDemux {
public:
    std::function<void(AU&&)> on_video, on_audio; // video: one access unit; audio: one ADTS frame
    AdtsInfo audio;
    bool got_pmt = false, has_video = false, has_audio = false;
    void feed(const uint8_t* p, size_t n);
    void flush(); // end of segment: emit pending data
    void reset();
private:
    struct Pes { std::vector<uint8_t> buf; bool active = false; };
    void packet(const uint8_t* p);
    void psi(int pid, const uint8_t* p, int n, bool start);
    void finish(Pes& s, bool video);
    void adts(const uint8_t* p, size_t n, int64_t pts);
    int pmt_pid_ = -1, vpid_ = -1, apid_ = -1;
    Pes v_, a_;
    std::vector<uint8_t> part_, arest_;
    int64_t apts_ = -1;
};
