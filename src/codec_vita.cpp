#include "codec.h"
#include "plat.h"
#include <psp2/audiodec.h>
#include <psp2/audioout.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/sysmodule.h>
#include <psp2/videodec.h>
#include <algorithm>
#include <cstdio>
#include <cstring>

static std::string hex(const char* what, int r) { char b[96]; snprintf(b, sizeof b, "%s (0x%08X)", what, (unsigned)r); return b; }

// ---------------------------------------------------------------- H.264
struct VideoDecoder::Impl {
    SceAvcdecCtrl ctrl{};
    SceUID mem = -1;
    bool lib = false, dec = false, pending = false;
    SpsInfo s;

    void setup(SceAvcdecPicture& p, SceAvcdecPicture** arr, SceAvcdecArrayPicture& ap, uint8_t* dst, int pitch) {
        memset(&p, 0, sizeof p);
        p.size = sizeof p;
        p.frame.pixelType = SCE_AVCDEC_PIXELFORMAT_YUV420_PACKED_RASTER;
        p.frame.framePitch = (uint32_t)pitch;
        p.frame.frameWidth = (uint32_t)s.coded_w;
        p.frame.frameHeight = (uint32_t)s.coded_h;
        p.frame.pPicture[0] = dst;
        p.frame.pPicture[1] = dst + pitch * s.coded_h;
        arr[0] = &p;
        memset(&ap, 0, sizeof ap);
        ap.numOfElm = 1;
        ap.pPicture = arr;
    }
    static int64_t pts(const SceAvcdecPicture& p) { return int64_t(p.info.pts.upper) << 32 | p.info.pts.lower; }
};

VideoDecoder::VideoDecoder() : p_(new Impl) {}
VideoDecoder::~VideoDecoder() { close(); delete p_; }

bool VideoDecoder::open(const SpsInfo& s, std::string& err) {
    close();
    Impl& d = *p_;
    d.s = s;
    // Usually resident already, so a refusal here is not an error: the decoder itself will tell.
    int r = sceSysmoduleLoadModule(SCE_SYSMODULE_AVCDEC);
    if (r < 0) plat::log("video: sysmodule AVCDEC 0x%08X", unsigned(r));

    SceVideodecQueryInitInfoHwAvcdec init{};
    init.size = sizeof init;
    init.horizontal = (uint32_t)std::max(s.coded_w, 64);
    init.vertical = (uint32_t)std::max(s.coded_h, 64);
    init.numOfRefFrames = (uint32_t)std::max(s.refs, 1);
    init.numOfStreams = 1;
    r = sceVideodecInitLibrary(SCE_VIDEODEC_TYPE_HW_AVCDEC, &init);
    if (r < 0) { err = hex("Видеодекодер не запустился", r); return false; }
    d.lib = true;

    SceAvcdecQueryDecoderInfo q{init.horizontal, init.vertical, init.numOfRefFrames};
    SceAvcdecDecoderInfo di{};
    r = sceAvcdecQueryDecoderMemSize(SCE_VIDEODEC_TYPE_HW_AVCDEC, &q, &di);
    if (r < 0) { err = hex("Формат видео не поддержан", r); close(); return false; }

    // Physically contiguous main memory first; CDRAM (1 MB aligned) if that pool is too small.
    SceSize sz = (di.frameMemSize + 0xFFFFF) & ~0xFFFFFu;
    d.mem = sceKernelAllocMemBlock("kawaii_avc", SCE_KERNEL_MEMBLOCK_TYPE_USER_MAIN_PHYCONT_NC_RW, sz, nullptr);
    if (d.mem < 0) {
        SceKernelAllocMemBlockOpt opt{};
        opt.size = sizeof opt;
        opt.attr = SCE_KERNEL_ALLOC_MEMBLOCK_ATTR_HAS_ALIGNMENT;
        opt.alignment = 0x100000;
        d.mem = sceKernelAllocMemBlock("kawaii_avc", SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, sz, &opt);
    }
    if (d.mem < 0) { err = hex("Не хватило памяти для видео", d.mem); close(); return false; }
    memset(&d.ctrl, 0, sizeof d.ctrl);
    sceKernelGetMemBlockBase(d.mem, &d.ctrl.frameBuf.pBuf);
    d.ctrl.frameBuf.size = di.frameMemSize;
    r = sceAvcdecCreateDecoder(SCE_VIDEODEC_TYPE_HW_AVCDEC, &d.ctrl, &q);
    if (r < 0) { err = hex("Видеодекодер не создан", r); close(); return false; }
    d.dec = true;
    plat::log("video: %dx%d (coded %dx%d) refs %d, decoder memory %u KB", s.w, s.h, s.coded_w, s.coded_h, s.refs, unsigned(di.frameMemSize / 1024));
    return true;
}

VideoDecoder::Result VideoDecoder::decode(const AU& au, uint8_t* dst, int pitch, bool& got, int64_t& pts) {
    Impl& d = *p_;
    got = false;
    if (!d.dec) return FAIL;
    SceAvcdecAu in{};
    in.pts.upper = uint32_t(uint64_t(au.pts) >> 32); in.pts.lower = uint32_t(au.pts);
    in.dts.upper = uint32_t(uint64_t(au.dts) >> 32); in.dts.lower = uint32_t(au.dts);
    in.es.pBuf = const_cast<uint8_t*>(au.data.data());
    in.es.size = (uint32_t)au.data.size();
    SceAvcdecPicture pic; SceAvcdecPicture* arr[1]; SceAvcdecArrayPicture ap;
    d.setup(pic, arr, ap, dst, pitch);
    int r = sceAvcdecDecode(&d.ctrl, &in, &ap);
    d.pending = true;
    if (ap.numOfOutput > 0) { got = true; pts = Impl::pts(pic); }
    if (r == (int)SCE_AVCDEC_ERROR_ES_BUFFER_FULL || r == (int)SCE_VIDEODEC_ERROR_ES_BUFFER_FULL) return AGAIN;
    if (r < 0) { static int shown = 0; if (shown++ < 20) plat::log("video: sceAvcdecDecode 0x%08X, %u bytes, key %d", unsigned(r), unsigned(au.data.size()), au.key); }
    return r < 0 ? FAIL : OK;
}

bool VideoDecoder::drain(uint8_t* dst, int pitch, int64_t& pts) {
    Impl& d = *p_;
    if (!d.dec || !d.pending) return false;
    SceAvcdecPicture pic; SceAvcdecPicture* arr[1]; SceAvcdecArrayPicture ap;
    d.setup(pic, arr, ap, dst, pitch);
    int r = sceAvcdecDecodeStop(&d.ctrl, &ap);
    if (r < 0 || ap.numOfOutput == 0) { d.pending = false; return false; }
    pts = Impl::pts(pic);
    return true;
}

extern "C" int sceAvcdecDecodeFlush(const SceAvcdecCtrl* decoder); // exported by SceVideodec, missing from the headers

void VideoDecoder::flush() {
    if (p_->dec) sceAvcdecDecodeFlush(&p_->ctrl);
    p_->pending = false;
}

void VideoDecoder::close() {
    Impl& d = *p_;
    if (d.dec) sceAvcdecDeleteDecoder(&d.ctrl);
    if (d.mem >= 0) sceKernelFreeMemBlock(d.mem);
    if (d.lib) sceVideodecTermLibrary(SCE_VIDEODEC_TYPE_HW_AVCDEC);
    d.dec = d.lib = d.pending = false;
    d.mem = -1;
}

// ---------------------------------------------------------------- AAC
struct AudioDecoder::Impl {
    SceAudiodecCtrl ctrl{};
    SceAudiodecInfo info{};
    SceUID mem = -1;
    bool lib = false, dec = false;
    int ch = 2;
};
AudioDecoder::AudioDecoder() : p_(new Impl) {}
AudioDecoder::~AudioDecoder() { close(); delete p_; }

bool AudioDecoder::open(const AdtsInfo& a, std::string& err) {
    close();
    Impl& d = *p_;
    if (a.channels < 1 || a.channels > 2) { err = "Vita умеет только стерео, а тут каналов больше"; return false; }
    d.ch = a.channels;
    SceAudiodecInitParam ip{};
    ip.aac.size = sizeof ip.aac;
    ip.aac.totalStreams = 1;
    int r = sceAudiodecInitLibrary(SCE_AUDIODEC_TYPE_AAC, &ip);
    if (r < 0) { err = hex("Аудиодекодер не запустился", r); return false; }
    d.lib = true;
    d.info = SceAudiodecInfo{};
    d.info.aac.size = sizeof d.info.aac;
    d.info.aac.isAdts = 1;
    d.info.aac.ch = (SceUInt32)a.channels;
    d.info.aac.samplingRate = (SceUInt32)a.rate;
    d.info.aac.isSbr = a.rate <= 24000; // implicit HE-AAC only makes sense on low core rates
    memset(&d.ctrl, 0, sizeof d.ctrl);
    d.ctrl.size = sizeof d.ctrl;
    d.ctrl.wordLength = SCE_AUDIODEC_WORD_LENGTH_16BITS;
    d.ctrl.pInfo = &d.info;
    r = sceAudiodecCreateDecoder(&d.ctrl, SCE_AUDIODEC_TYPE_AAC);
    if (r < 0) { err = hex("Аудиодекодер не создан", r); close(); return false; }
    d.dec = true;
    SceSize es = SCE_AUDIODEC_ROUND_UP(d.ctrl.maxEsSize), pcm = SCE_AUDIODEC_ROUND_UP(d.ctrl.maxPcmSize);
    d.mem = sceKernelAllocMemBlock("kawaii_aac", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE, (es + pcm + 0xFFF) & ~0xFFFu, nullptr);
    if (d.mem < 0) { err = hex("Не хватило памяти для звука", d.mem); close(); return false; }
    void* base = nullptr;
    sceKernelGetMemBlockBase(d.mem, &base);
    d.ctrl.pEs = (SceUInt8*)base;
    d.ctrl.pPcm = (uint8_t*)base + es;
    plat::log("audio: %d Hz, %d ch", a.rate, a.channels);
    return true;
}

int AudioDecoder::decode(const AU& au, int16_t* out, int max_frames) {
    Impl& d = *p_;
    if (!d.dec || au.data.size() > d.ctrl.maxEsSize) return -1;
    memcpy(d.ctrl.pEs, au.data.data(), au.data.size());
    d.ctrl.inputEsSize = (SceUInt32)au.data.size();
    d.ctrl.outputPcmSize = 0;
    int r = sceAudiodecDecode(&d.ctrl);
    if (r < 0) { static int shown = 0; if (shown++ < 20) plat::log("audio: sceAudiodecDecode 0x%08X", unsigned(r)); return -1; }
    int n = std::min(int(d.ctrl.outputPcmSize) / (2 * d.ch), max_frames);
    const int16_t* s = (const int16_t*)d.ctrl.pPcm;
    if (d.ch == 2) memcpy(out, s, size_t(n) * 4);
    else for (int i = 0; i < n; i++) out[i * 2] = out[i * 2 + 1] = s[i];
    return n;
}
void AudioDecoder::flush() { if (p_->dec) sceAudiodecClearContext(&p_->ctrl); }
void AudioDecoder::close() {
    Impl& d = *p_;
    if (d.dec) sceAudiodecDeleteDecoder(&d.ctrl);
    if (d.lib) sceAudiodecTermLibrary(SCE_AUDIODEC_TYPE_AAC);
    if (d.mem >= 0) sceKernelFreeMemBlock(d.mem);
    d.dec = d.lib = false;
    d.mem = -1;
}

// ---------------------------------------------------------------- output
struct AudioOut::Impl { int port = -1, rate = 48000, idx = 0; alignas(64) int16_t buf[2][kBlock * 2]; };
AudioOut::AudioOut() : p_(new Impl) {}
AudioOut::~AudioOut() { close(); delete p_; }
bool AudioOut::open(int rate) {
    close();
    p_->rate = rate;
    // The BGM port accepts 44.1 kHz and friends, the MAIN port is 48 kHz only.
    p_->port = sceAudioOutOpenPort(SCE_AUDIO_OUT_PORT_TYPE_BGM, kBlock, rate, SCE_AUDIO_OUT_MODE_STEREO);
    if (p_->port < 0 && rate == 48000) p_->port = sceAudioOutOpenPort(SCE_AUDIO_OUT_PORT_TYPE_MAIN, kBlock, rate, SCE_AUDIO_OUT_MODE_STEREO);
    if (p_->port < 0) return false;
    int vol[2] = {SCE_AUDIO_OUT_MAX_VOL, SCE_AUDIO_OUT_MAX_VOL};
    sceAudioOutSetVolume(p_->port, SceAudioOutChannelFlag(SCE_AUDIO_VOLUME_FLAG_L_CH | SCE_AUDIO_VOLUME_FLAG_R_CH), vol);
    return true;
}
void AudioOut::write(const int16_t* pcm) {
    if (p_->port < 0) { sceKernelDelayThread(SceUInt(1000000ull * kBlock / p_->rate)); return; }
    p_->idx ^= 1; // the previous block may still be playing from the other half
    memcpy(p_->buf[p_->idx], pcm, sizeof p_->buf[0]);
    sceAudioOutOutput(p_->port, p_->buf[p_->idx]);
}
double AudioOut::latency() const { return double(kBlock) / p_->rate; } // returns once the previous block is done, so this one just started
void AudioOut::close() {
    if (p_->port >= 0) { sceAudioOutOutput(p_->port, nullptr); sceAudioOutReleasePort(p_->port); }
    p_->port = -1;
}
