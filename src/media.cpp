#include "media.h"
#include <algorithm>
#include <cstdlib>
#include <cstring>

// ---------------------------------------------------------------- m3u8
std::string resolve_url(const std::string& base, const std::string& ref) {
    if (ref.compare(0, 8, "https://") == 0 || ref.compare(0, 7, "http://") == 0) return ref;
    size_t host = base.find("://");
    if (host == std::string::npos) return ref;
    if (ref.compare(0, 2, "//") == 0) return base.substr(0, host + 1) + ref;
    size_t path = base.find('/', host + 3);
    if (path == std::string::npos) path = base.size();
    if (!ref.empty() && ref[0] == '/') return base.substr(0, path) + ref;
    std::string b = base.substr(0, base.find_first_of("?#"));
    size_t last = b.rfind('/');
    return (last >= path && last != std::string::npos ? b.substr(0, last + 1) : b + "/") + ref;
}

Playlist parse_m3u8(const std::string& t, const std::string& base) {
    Playlist pl;
    double dur = 0;
    bool variant = false;
    for (size_t i = 0; i < t.size();) {
        size_t e = t.find('\n', i);
        if (e == std::string::npos) e = t.size();
        std::string l = t.substr(i, e - i);
        i = e + 1;
        while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
        if (l.empty()) continue;
        if (l.compare(0, 8, "#EXTINF:") == 0) dur = atof(l.c_str() + 8);
        else if (l.compare(0, 17, "#EXT-X-STREAM-INF") == 0) variant = true;
        else if (l.compare(0, 11, "#EXT-X-KEY:") == 0) { if (l.find("METHOD=NONE") == std::string::npos) pl.encrypted = true; }
        else if (l[0] != '#') {
            if (variant) { if (pl.variant.empty()) pl.variant = resolve_url(base, l); variant = false; }
            else { pl.segs.push_back({resolve_url(base, l), pl.duration, dur}); pl.duration += dur; dur = 0; }
        }
    }
    return pl;
}

// ---------------------------------------------------------------- SPS
namespace {
struct Bits {
    const std::vector<uint8_t>& d; size_t pos = 0;
    uint32_t u(int n) { uint32_t v = 0; while (n--) { v = v << 1 | (pos / 8 < d.size() ? d[pos / 8] >> (7 - pos % 8) & 1 : 0); pos++; } return v; }
    uint32_t ue() { int z = 0; while (z < 31 && pos / 8 < d.size() && !u(1)) z++; return (1u << z) - 1 + u(z); }
    int se() { uint32_t k = ue(); return k & 1 ? int(k / 2 + 1) : -int(k / 2); }
};

bool parse_sps(const uint8_t* p, size_t n, SpsInfo& s) {
    std::vector<uint8_t> r;
    for (size_t i = 0; i < n; i++) { if (i >= 2 && p[i] == 3 && !p[i - 1] && !p[i - 2]) continue; r.push_back(p[i]); }
    Bits b{r};
    uint32_t profile = b.u(8);
    b.u(16); b.ue();
    uint32_t chroma = 1;
    if (profile == 100 || profile == 110 || profile == 122 || profile == 244 || profile == 44 || profile == 83 || profile == 86 || profile == 118 || profile == 128) {
        chroma = b.ue();
        if (chroma == 3) b.u(1);
        b.ue(); b.ue(); b.u(1);
        if (b.u(1)) for (int i = 0; i < (chroma == 3 ? 12 : 8); i++) if (b.u(1)) {
            int last = 8, next = 8;
            for (int j = 0; j < (i < 6 ? 16 : 64); j++) { if (next) next = (last + b.se() + 256) % 256; if (next) last = next; }
        }
    }
    b.ue();
    uint32_t poc = b.ue();
    if (poc == 0) b.ue();
    else if (poc == 1) { b.u(1); b.se(); b.se(); uint32_t k = std::min(b.ue(), 255u); while (k--) b.se(); }
    s = SpsInfo();
    s.refs = int(b.ue());
    b.u(1);
    uint32_t mw = b.ue() + 1, mh = b.ue() + 1, frame_only = b.u(1);
    if (mw > 256 || mh > 256) return false;
    if (!frame_only) b.u(1);
    b.u(1);
    s.coded_w = int(mw * 16);
    s.coded_h = int(mh * 16 * (2 - frame_only));
    uint32_t cl = 0, cr = 0, ct = 0, cb = 0;
    if (b.u(1)) { cl = b.ue(); cr = b.ue(); ct = b.ue(); cb = b.ue(); }
    int cx = chroma == 1 || chroma == 2 ? 2 : 1, cy = (chroma == 1 ? 2 : 1) * int(2 - frame_only);
    s.crop_l = int(cl) * cx; s.crop_t = int(ct) * cy;
    s.w = s.coded_w - int(cl + cr) * cx;
    s.h = s.coded_h - int(ct + cb) * cy;
    if (b.u(1) && b.u(1)) { // VUI, aspect ratio present
        static const uint8_t t[17][2] = {{1,1},{1,1},{12,11},{10,11},{16,11},{40,33},{24,11},{20,11},{32,11},{80,33},{18,11},{15,11},{64,33},{160,99},{4,3},{3,2},{2,1}};
        uint32_t idc = b.u(8);
        if (idc == 255) { s.sar_w = int(b.u(16)); s.sar_h = int(b.u(16)); }
        else if (idc < 17) { s.sar_w = t[idc][0]; s.sar_h = t[idc][1]; }
        if (!s.sar_w || !s.sar_h) s.sar_w = s.sar_h = 1;
    }
    return s.w > 0 && s.h > 0 && s.refs <= 16;
}
}

bool find_sps(const uint8_t* d, size_t n, SpsInfo& out) {
    for (size_t i = 0; i + 4 < n; i++) {
        if (d[i] || d[i + 1] || d[i + 2] != 1) continue;
        int type = d[i + 3] & 31;
        if (type == 7) {
            size_t b = i + 4, e = b;
            while (e + 2 < n && !(d[e] == 0 && d[e + 1] == 0 && d[e + 2] <= 1)) e++;
            if (e + 2 >= n) e = n;
            return parse_sps(d + b, e - b, out);
        }
        if (type == 1 || type == 5) return false; // slices: no SPS in this access unit
        i += 3;
    }
    return false;
}

// ---------------------------------------------------------------- MPEG-TS
void TsDemux::reset() {
    v_ = Pes(); a_ = Pes();
    part_.clear(); arest_.clear();
    apts_ = -1;
    pmt_pid_ = vpid_ = apid_ = -1;
}

void TsDemux::feed(const uint8_t* p, size_t n) {
    if (!part_.empty()) {
        size_t k = std::min(n, 188 - part_.size());
        part_.insert(part_.end(), p, p + k);
        p += k; n -= k;
        if (part_.size() < 188) return;
        packet(part_.data());
        part_.clear();
    }
    while (n >= 188) {
        if (*p != 0x47) { p++; n--; continue; } // resync
        packet(p);
        p += 188; n -= 188;
    }
    while (n && *p != 0x47) { p++; n--; }
    if (n) part_.assign(p, p + n);
}

void TsDemux::packet(const uint8_t* p) {
    if (p[0] != 0x47 || p[1] & 0x80) return;
    bool start = p[1] & 0x40;
    int pid = (p[1] & 0x1f) << 8 | p[2], afc = p[3] >> 4 & 3, off = 4;
    if (afc & 2) off += 1 + p[4];
    if (!(afc & 1) || off >= 188) return;
    const uint8_t* d = p + off;
    int n = 188 - off;
    if (pid == 0 || pid == pmt_pid_) { psi(pid, d, n, start); return; }
    if (pid != vpid_ && pid != apid_) return;
    bool video = pid == vpid_;
    Pes& s = video ? v_ : a_;
    if (start) { finish(s, video); s.active = true; if (video) s.buf.reserve(65536); }
    if (s.active) s.buf.insert(s.buf.end(), d, d + n);
}

void TsDemux::psi(int pid, const uint8_t* p, int n, bool start) {
    if (!start || n < 1) return; // both tables fit one packet in practice
    int skip = 1 + p[0];
    p += skip; n -= skip;
    if (n < 12) return;
    int len = std::min(n, 3 + ((p[1] & 15) << 8 | p[2])) - 4; // without CRC
    if (pid == 0 && p[0] == 0) {
        for (int i = 8; i + 4 <= len; i += 4)
            if (p[i] << 8 | p[i + 1]) { pmt_pid_ = (p[i + 2] & 31) << 8 | p[i + 3]; break; }
    } else if (pid != 0 && p[0] == 2) {
        int v = -1, a = -1;
        for (int i = 12 + ((p[10] & 15) << 8 | p[11]); i + 5 <= len; i += 5 + ((p[i + 3] & 15) << 8 | p[i + 4])) {
            int epid = (p[i + 1] & 31) << 8 | p[i + 2];
            if (p[i] == 0x1b && v < 0) v = epid;
            if (p[i] == 0x0f && a < 0) a = epid;
        }
        vpid_ = v; apid_ = a;
        has_video = v >= 0; has_audio = a >= 0;
        got_pmt = true;
    }
}

static int64_t pes_ts(const uint8_t* p) {
    return int64_t(p[0] >> 1 & 7) << 30 | int64_t(p[1]) << 22 | int64_t(p[2] >> 1) << 15 | int64_t(p[3]) << 7 | p[4] >> 1;
}

void TsDemux::finish(Pes& s, bool video) {
    if (!s.active) return;
    s.active = false;
    std::vector<uint8_t> b;
    b.swap(s.buf);
    if (b.size() < 9 || b[0] || b[1] || b[2] != 1) return;
    size_t hdr = 9 + size_t(b[8]), end = b.size();
    if (size_t plen = size_t(b[4]) << 8 | b[5]) end = std::min(end, plen + 6);
    if (hdr >= end) return;
    int64_t pts = -1, dts = -1;
    if (b[7] & 0x80 && b[8] >= 5) pts = dts = pes_ts(&b[9]);
    if ((b[7] & 0xc0) == 0xc0 && b[8] >= 10) dts = pes_ts(&b[14]);
    if (video) {
        AU u;
        u.pts = pts; u.dts = dts;
        u.data.assign(b.begin() + long(hdr), b.begin() + long(end));
        for (size_t i = 0; i + 3 < u.data.size(); i++) { // first slice decides
            if (u.data[i] || u.data[i + 1] || u.data[i + 2] != 1) continue;
            int nal = u.data[i + 3], type = nal & 31;
            if (type == 1 || type == 5) { u.key = type == 5; u.disposable = !(nal & 0x60); break; }
            i += 3;
        }
        if (on_video) on_video(std::move(u));
    } else adts(b.data() + hdr, end - hdr, pts);
}

void TsDemux::adts(const uint8_t* p, size_t n, int64_t pts) {
    static const int rates[16] = {96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350};
    size_t carry = arest_.size();
    arest_.insert(arest_.end(), p, p + n);
    size_t i = 0;
    bool anchored = pts < 0;
    while (i + 7 <= arest_.size()) {
        const uint8_t* h = &arest_[i];
        if (h[0] != 0xff || (h[1] & 0xf6) != 0xf0) { i++; continue; }
        size_t len = size_t(h[3] & 3) << 11 | size_t(h[4]) << 3 | h[5] >> 5;
        int rate = rates[h[2] >> 2 & 15], ch = (h[2] & 1) << 2 | h[3] >> 6;
        if (len < 7 || !rate) { i++; continue; }
        if (i + len > arest_.size()) break;
        audio.rate = rate; audio.channels = ch;
        // The PES timestamp belongs to the first frame that *starts* in this PES.
        if (!anchored && i >= carry) { apts_ = pts; anchored = true; }
        AU u;
        u.pts = u.dts = apts_;
        u.data.assign(h, h + len);
        if (apts_ >= 0) { apts_ += 90000LL * 1024 / rate; if (on_audio) on_audio(std::move(u)); }
        i += len;
    }
    arest_.erase(arest_.begin(), arest_.begin() + long(i));
    if (!anchored && apts_ < 0) apts_ = pts;
}

void TsDemux::flush() {
    finish(v_, true);
    finish(a_, false);
    part_.clear(); arest_.clear();
}
