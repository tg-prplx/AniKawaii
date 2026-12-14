// Hardware decoder / audio output interface. Vita: codec_vita.cpp, desktop tests: host/codec_host.cpp.
#pragma once
#include "media.h"
#include <cstdint>
#include <string>

class VideoDecoder {
public:
    enum Result { OK, AGAIN, FAIL }; // AGAIN = input buffer full, send the same AU once more
    VideoDecoder(); ~VideoDecoder();
    bool open(const SpsInfo& s, std::string& err);
    // dst: a gfx::VIDEO texture, pitch in pixels, coded_w x coded_h. Frames come out in display order.
    Result decode(const AU& au, uint8_t* dst, int pitch, bool& got, int64_t& pts);
    bool drain(uint8_t* dst, int pitch, int64_t& pts); // false = nothing left
    void flush();
    void close();
private:
    struct Impl; Impl* p_;
};
class AudioDecoder {
public:
    AudioDecoder(); ~AudioDecoder();
    bool open(const AdtsInfo& a, std::string& err);
    int decode(const AU& au, int16_t* stereo, int max_frames); // returns frames, always stereo
    void flush();
    void close();
private:
    struct Impl; Impl* p_;
};
class AudioOut {
public:
    static constexpr int kBlock = 1024;
    AudioOut(); ~AudioOut();
    bool open(int rate);
    void write(const int16_t* stereo); // kBlock frames, blocks until queued
    double latency() const;            // seconds between write() returning and the block's end being heard
    void close();
private:
    struct Impl; Impl* p_;
};
