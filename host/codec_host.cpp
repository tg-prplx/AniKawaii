// Desktop stand-in for the Vita codecs (libavcodec), used by the tests only.
#include "../src/codec.h"
#include "../src/plat.h"
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/channel_layout.h>
}
#include <algorithm>
#include <cmath>
static uint8_t clip(float v) { return uint8_t(std::min(255.f, std::max(0.f, v))); }
struct VideoDecoder::Impl {
    AVCodecContext* c = nullptr; AVFrame* f = av_frame_alloc(); AVPacket* k = av_packet_alloc(); bool eof = false;
    bool take(uint8_t* dst, int pitch, int64_t& pts) {
        if (avcodec_receive_frame(c, f) < 0) return false;
        pts = f->pts;
        for (int y = 0; y < f->height; y++) {
            uint8_t* o = dst + y * pitch * 4;
            for (int x = 0; x < f->width; x++) {
                float Y = 1.164f * (f->data[0][y * f->linesize[0] + x] - 16), U = f->data[1][y / 2 * f->linesize[1] + x / 2] - 128.f, V = f->data[2][y / 2 * f->linesize[2] + x / 2] - 128.f;
                o[x * 4] = clip(Y + 1.793f * V); o[x * 4 + 1] = clip(Y - .213f * U - .533f * V); o[x * 4 + 2] = clip(Y + 2.112f * U); o[x * 4 + 3] = 255;
            }
        }
        return true;
    }
};
VideoDecoder::VideoDecoder() : p_(new Impl) {}
VideoDecoder::~VideoDecoder() { close(); av_frame_free(&p_->f); av_packet_free(&p_->k); delete p_; }
bool VideoDecoder::open(const SpsInfo&, std::string&) {
    close();
    auto* cd = avcodec_find_decoder(AV_CODEC_ID_H264);
    p_->c = avcodec_alloc_context3(cd);
    return avcodec_open2(p_->c, cd, nullptr) >= 0;
}
VideoDecoder::Result VideoDecoder::decode(const AU& au, uint8_t* d, int pitch, bool& got, int64_t& pts) {
    p_->k->data = const_cast<uint8_t*>(au.data.data()); p_->k->size = int(au.data.size()); p_->k->pts = au.pts; p_->k->dts = au.dts;
    int r = avcodec_send_packet(p_->c, p_->k);
    got = p_->take(d, pitch, pts);
    return r == AVERROR(EAGAIN) ? AGAIN : r < 0 ? FAIL : OK;
}
bool VideoDecoder::drain(uint8_t* d, int pitch, int64_t& pts) {
    if (!p_->eof) { avcodec_send_packet(p_->c, nullptr); p_->eof = true; }
    return p_->take(d, pitch, pts);
}
void VideoDecoder::flush() { if (p_->c) avcodec_flush_buffers(p_->c); p_->eof = false; }
void VideoDecoder::close() { if (p_->c) avcodec_free_context(&p_->c); }

struct AudioDecoder::Impl { AVCodecContext* c = nullptr; AVFrame* f = av_frame_alloc(); AVPacket* k = av_packet_alloc(); };
AudioDecoder::AudioDecoder() : p_(new Impl) {}
AudioDecoder::~AudioDecoder() { close(); av_frame_free(&p_->f); av_packet_free(&p_->k); delete p_; }
bool AudioDecoder::open(const AdtsInfo&, std::string&) {
    close();
    auto* cd = avcodec_find_decoder(AV_CODEC_ID_AAC);
    p_->c = avcodec_alloc_context3(cd);
    return avcodec_open2(p_->c, cd, nullptr) >= 0;
}
int AudioDecoder::decode(const AU& au, int16_t* o, int max) {
    p_->k->data = const_cast<uint8_t*>(au.data.data()); p_->k->size = int(au.data.size());
    if (avcodec_send_packet(p_->c, p_->k) < 0 || avcodec_receive_frame(p_->c, p_->f) < 0) return -1;
    int n = std::min(max, p_->f->nb_samples), ch = p_->f->ch_layout.nb_channels;
    for (int i = 0; i < n; i++) for (int c = 0; c < 2; c++)
        o[i * 2 + c] = int16_t(std::max(-1.f, std::min(1.f, ((float*)p_->f->data[std::min(c, ch - 1)])[i])) * 32767);
    return n;
}
void AudioDecoder::flush() { if (p_->c) avcodec_flush_buffers(p_->c); }
void AudioDecoder::close() { if (p_->c) avcodec_free_context(&p_->c); }

#include <atomic>
std::atomic<double> g_host_peak{0}; std::atomic<long> g_host_blocks{0};
struct AudioOut::Impl { int rate = 48000; double next = 0; };
AudioOut::AudioOut() : p_(new Impl) {}
AudioOut::~AudioOut() { delete p_; }
bool AudioOut::open(int r) { p_->rate = r; p_->next = 0; return true; }
void AudioOut::write(const int16_t* s) { // silent, but paced like the real device
    for (int i = 0; i < kBlock * 2; i++) g_host_peak = std::max(g_host_peak.load(), std::fabs(s[i] / 32768.));
    g_host_blocks++;
    double n = plat::now();
    if (p_->next < n - .1) p_->next = n;
    while (plat::now() < p_->next) plat::sleep_ms(1);
    p_->next += double(kBlock) / p_->rate;
}
double AudioOut::latency() const { return double(kBlock) / p_->rate; }
void AudioOut::close() {}
