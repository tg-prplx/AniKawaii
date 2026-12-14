#include "plat.h"
#include <psp2/apputil.h>
#include <psp2/common_dialog.h>
#include <psp2/ctrl.h>
#include <psp2/ime_dialog.h>
#include <psp2/io/dirent.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/clib.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/rng.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/libime.h>
#include <psp2/net/net.h>
#include <psp2/net/netctl.h>
#include <psp2/power.h>
#include <psp2/rtc.h>
#include <psp2/sysmodule.h>
#include <psp2/system_param.h>
#include <psp2/touch.h>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <pthread.h>

// Big enough for 20 MB of buffered video plus decoded posters; textures live in CDRAM.
extern "C" {
int _newlib_heap_size_user = 144 * 1024 * 1024;
unsigned int sceUserMainThreadStackSize = 1024 * 1024;
}

namespace plat {
static const char* const kData = "ux0:data/AniKawaii/";
static bool ok_cross = true;
static SceWChar16 ime_title[64], ime_text[SCE_IME_DIALOG_MAX_TEXT_LENGTH + 1], ime_init[65];
static bool ime_active = false;

bool init(std::string& err) {
    scePowerSetArmClockFrequency(444);
    scePowerSetBusClockFrequency(222);
    scePowerSetGpuClockFrequency(222);
    scePowerSetGpuXbarClockFrequency(166);
    sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG);
    sceTouchSetSamplingState(SCE_TOUCH_PORT_FRONT, SCE_TOUCH_SAMPLING_STATE_START);

    SceAppUtilInitParam ip{};
    SceAppUtilBootParam bp{};
    sceAppUtilInit(&ip, &bp);
    SceCommonDialogConfigParam cp;
    sceCommonDialogConfigParamInit(&cp);
    sceAppUtilSystemParamGetInt(SCE_SYSTEM_PARAM_ID_LANG, (int*)&cp.language);
    int enter = SCE_SYSTEM_PARAM_ENTER_BUTTON_CROSS;
    sceAppUtilSystemParamGetInt(SCE_SYSTEM_PARAM_ID_ENTER_BUTTON, &enter);
    cp.enterButtonAssign = (SceSystemParamEnterButtonAssign)enter;
    sceCommonDialogSetConfigParam(&cp);
    ok_cross = enter != SCE_SYSTEM_PARAM_ENTER_BUTTON_CIRCLE;

    sceSysmoduleLoadModule(SCE_SYSMODULE_NET);
    static char net_mem[1024 * 1024];
    SceNetInitParam np{};
    np.memory = net_mem;
    np.size = sizeof net_mem;
    int r = sceNetInit(&np);
    if (r < 0 && r != (int)SCE_NET_ERROR_EBUSY) { err = "sceNetInit"; return false; } // EBUSY = already running
    sceNetCtlInit();
    return true;
}
void shutdown() { sceNetCtlTerm(); sceNetTerm(); }

double now() { return double(sceKernelGetProcessTimeWide()) * 1e-6; }
void sleep_ms(int ms) { sceKernelDelayThread(SceUInt(ms) * 1000); }
int64_t wall_time() { // ticks are microseconds since year 1, always UTC
    SceRtcTick t{};
    if (sceRtcGetCurrentTick(&t) < 0) return time(nullptr);
    return int64_t(t.tick / 1000000) - 62135596800ll;
}
int weekday() {
    SceDateTime t;
    if (sceRtcGetCurrentClockLocalTime(&t) < 0) return 0;
    return (sceRtcGetDayOfWeek(t.year, t.month, t.day) + 6) % 7;
}
std::string random_id() {
    uint32_t v[4] = {};
    if (sceKernelGetRandomNumber(v, sizeof v) < 0) return "";
    char b[40];
    snprintf(b, sizeof b, "%08x-%04x-%04x-%04x-%04x%08x", unsigned(v[0]), unsigned(v[1] >> 16), unsigned(v[1] & 0xffff), unsigned(v[2] >> 16), unsigned(v[2] & 0xffff), unsigned(v[3]));
    return b;
}
std::string clock_text() {
    SceDateTime t;
    if (sceRtcGetCurrentClockLocalTime(&t) < 0) return "";
    char b[8];
    snprintf(b, sizeof b, "%02d:%02d", t.hour % 24, t.minute % 60);
    return b;
}
int battery() {
    static int v = -1; static double at = -100;
    if (now() - at > 20) { v = scePowerGetBatteryLifePercent(); at = now(); }
    return v;
}
bool ok_is_cross() { return ok_cross; }
void keep_awake() { sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT); }

std::string data_path(const std::string& n) { return kData + n; }
std::string asset_path(const std::string& n) { return "app0:assets/" + n; }
void make_dirs() { sceIoMkdir("ux0:data", 0777); sceIoMkdir("ux0:data/AniKawaii", 0777); sceIoMkdir("ux0:data/AniKawaii/cache", 0777); }
void prune_cache(const std::string& dir, size_t max_files) {
    for (int pass = 0; pass < 2; pass++) {
        static size_t total;
        if (!pass) total = 0; else if (total <= max_files) return;
        size_t drop = pass ? total - max_files / 2 : 0;
        SceUID d = sceIoDopen(dir.c_str());
        if (d < 0) return;
        SceIoDirent e;
        memset(&e, 0, sizeof e);
        while (sceIoDread(d, &e) > 0) {
            if (SCE_S_ISDIR(e.d_stat.st_mode)) continue;
            if (!pass) total++;
            else if (drop) { sceIoRemove((dir + "/" + e.d_name).c_str()); drop--; }
        }
        sceIoDclose(d);
    }
}

void log(const char* fmt, ...) {
    char b[512];
    int n = snprintf(b, sizeof b, "[%8.2f] ", now());
    va_list ap;
    va_start(ap, fmt);
    n += vsnprintf(b + n, sizeof b - size_t(n) - 2, fmt, ap);
    va_end(ap);
    n = n > int(sizeof b) - 3 ? int(sizeof b) - 3 : n;
    b[n++] = '\n'; b[n] = 0;
    sceClibPrintf("%s", b);
    static bool first = true;
    SceUID f = sceIoOpen("ux0:data/AniKawaii/log.txt", SCE_O_WRONLY | SCE_O_CREAT | (first ? SCE_O_TRUNC : SCE_O_APPEND), 0666);
    first = false;
    if (f >= 0) { sceIoWrite(f, b, SceSize(n)); sceIoClose(f); }
}

struct Th { pthread_t t; int prio, core; std::function<void()> fn; };
Thread thread_start(const char*, int prio, int core, std::function<void()> fn) {
    auto* h = new Th{{}, prio, core, std::move(fn)};
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, 512 * 1024);
    int r = pthread_create(&h->t, &a, [](void* p) -> void* {
        auto* h = (Th*)p;
        static const int pr[3] = {176, 160, 70};
        sceKernelChangeThreadPriority(sceKernelGetThreadId(), pr[h->prio]);
        sceKernelChangeThreadCpuAffinityMask(sceKernelGetThreadId(), SCE_KERNEL_CPU_MASK_USER_0 << h->core);
        h->fn();
        return nullptr;
    }, h);
    pthread_attr_destroy(&a);
    if (r) { delete h; return nullptr; }
    return h;
}
void thread_join(Thread t) { if (auto* h = (Th*)t) { pthread_join(h->t, nullptr); delete h; } }

void poll(Input& in) {
    static uint32_t prev = 0;
    static double rep_at[12];
    static bool was = false;
    static float sx, sy, lx, ly;
    static double down_at;
    static bool moved;
    in = Input();
    SceCtrlData c;
    memset(&c, 0, sizeof c);
    sceCtrlPeekBufferPositive(0, &c, 1);
    static const struct { uint32_t pad, btn; } map[] = {
        {SCE_CTRL_UP, B_UP}, {SCE_CTRL_DOWN, B_DOWN}, {SCE_CTRL_LEFT, B_LEFT}, {SCE_CTRL_RIGHT, B_RIGHT},
        {SCE_CTRL_SQUARE, B_SQ}, {SCE_CTRL_TRIANGLE, B_TRI}, {SCE_CTRL_LTRIGGER, B_L}, {SCE_CTRL_RTRIGGER, B_R},
        {SCE_CTRL_START, B_START}, {SCE_CTRL_SELECT, B_SELECT}};
    for (auto& m : map) if (c.buttons & m.pad) in.held |= m.btn;
    if (c.buttons & SCE_CTRL_CROSS) in.held |= ok_cross ? B_OK : B_BACK;
    if (c.buttons & SCE_CTRL_CIRCLE) in.held |= ok_cross ? B_BACK : B_OK;
    int ax = c.lx - 128, ay = c.ly - 128;
    if (c.timeStamp) { // left stick doubles as the d-pad
        if (std::abs(ax) > 70 && std::abs(ax) > std::abs(ay)) in.held |= ax < 0 ? B_LEFT : B_RIGHT;
        else if (std::abs(ay) > 70) in.held |= ay < 0 ? B_UP : B_DOWN;
    }
    in.pressed = in.held & ~prev;
    in.repeat = in.pressed;
    double t = now();
    for (int i = 0; i < 12; i++) {
        uint32_t b = 1u << i;
        if (in.pressed & b) rep_at[i] = t + .36;
        else if (in.held & b && t >= rep_at[i]) { in.repeat |= b; rep_at[i] = t + .085; }
    }
    prev = in.held;

    SceTouchData td;
    memset(&td, 0, sizeof td);
    sceTouchPeek(SCE_TOUCH_PORT_FRONT, &td, 1);
    if (td.reportNum > 0) {
        float x = td.report[0].x / 2.f, y = td.report[0].y / 2.f;
        if (!was) { sx = lx = x; sy = ly = y; down_at = t; moved = false; }
        if (std::fabs(x - sx) + std::fabs(y - sy) > 14) moved = true;
        in.touching = true;
        if (moved) { in.dx = x - lx; in.dy = y - ly; }
        lx = x; ly = y;
    } else if (was && !moved && t - down_at < .5) in.tap = true;
    was = td.reportNum > 0;
    in.tx = lx; in.ty = ly;
}

static void to16(const std::string& s, SceWChar16* o, size_t max) {
    size_t n = 0;
    for (size_t i = 0; i < s.size() && n + 2 < max;) {
        unsigned char c = (unsigned char)s[i++];
        int k = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        uint32_t v = k ? c & (0x3Fu >> k) : c;
        while (k-- && i < s.size()) v = v << 6 | ((unsigned char)s[i++] & 0x3F);
        if (v < 0x10000) o[n++] = SceWChar16(v);
        else { v -= 0x10000; o[n++] = SceWChar16(0xD800 + (v >> 10)); o[n++] = SceWChar16(0xDC00 + (v & 0x3FF)); }
    }
    o[n] = 0;
}
static std::string to8(const SceWChar16* s) {
    std::string r;
    while (*s) {
        uint32_t v = *s++;
        if (v >= 0xD800 && v < 0xDC00 && *s >= 0xDC00 && *s < 0xE000) v = 0x10000 + ((v - 0xD800) << 10) + (*s++ - 0xDC00);
        if (v < 0x80) r += char(v);
        else if (v < 0x800) { r += char(0xC0 | v >> 6); r += char(0x80 | (v & 63)); }
        else if (v < 0x10000) { r += char(0xE0 | v >> 12); r += char(0x80 | (v >> 6 & 63)); r += char(0x80 | (v & 63)); }
        else { r += char(0xF0 | v >> 18); r += char(0x80 | (v >> 12 & 63)); r += char(0x80 | (v >> 6 & 63)); r += char(0x80 | (v & 63)); }
    }
    return r;
}
void ime_open(const std::string& title, const std::string& initial, ImeKind kind) {
    to16(title, ime_title, 64);
    to16(initial, ime_init, 65);
    memset(ime_text, 0, sizeof ime_text);
    SceImeDialogParam p;
    sceImeDialogParamInit(&p);
    p.supportedLanguages = kind == IME_TEXT ? SCE_IME_LANGUAGE_RUSSIAN | SCE_IME_LANGUAGE_ENGLISH : SCE_IME_LANGUAGE_ENGLISH;
    p.languagesForced = SCE_TRUE;
    p.type = kind == IME_TEXT ? SCE_IME_TYPE_DEFAULT : SCE_IME_TYPE_MAIL;
    if (kind == IME_PASSWORD) p.textBoxMode = SCE_IME_DIALOG_TEXTBOX_MODE_PASSWORD;
    p.title = ime_title;
    p.maxTextLength = 60;
    p.initialText = ime_init;
    p.inputTextBuffer = ime_text;
    p.enterLabel = kind == IME_TEXT ? SCE_IME_ENTER_LABEL_SEARCH : SCE_IME_ENTER_LABEL_DEFAULT;
    ime_active = sceImeDialogInit(&p) >= 0;
}
int ime_poll(std::string& out) {
    if (!ime_active) return -1;
    if (sceImeDialogGetStatus() != SCE_COMMON_DIALOG_STATUS_FINISHED) return 0;
    SceImeDialogResult r;
    memset(&r, 0, sizeof r);
    sceImeDialogGetResult(&r);
    sceImeDialogTerm();
    ime_active = false;
    if (r.button != SCE_IME_DIALOG_BUTTON_ENTER) return -1;
    out = to8(ime_text);
    memset(ime_text, 0, sizeof ime_text); // may have been a password
    return 1;
}
}
