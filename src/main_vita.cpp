#include <mutex>
#include "app.h"
#include "gfx.h"
#include <psp2/kernel/processmgr.h>

int main() {
    if (!__gthread_active_p()) { plat::log("broken build: std::mutex is a no-op"); sceKernelExitProcess(1); }
    std::string err;
    static App app;
    if (!plat::init(err) || !gfx::init() || !app.init(err)) {
        plat::log("init failed: %s", err.c_str());
        plat::sleep_ms(3000);
        sceKernelExitProcess(1);
    }
    plat::log("AniKawaii 1.10 running");
    for (;;) { // the system closes the app from LiveArea; progress is saved while watching
        Input in;
        plat::poll(in);
        app.frame(in);
    }
}
