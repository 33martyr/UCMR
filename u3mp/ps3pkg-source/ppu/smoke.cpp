// smoke.cpp - the smoke-test layer (build_ppu.sh --smoke builds it with rt only, without the network layer):
// proves on RPCS3 / a PS3 that the injected segments load, a hooked import reaches our code and goes on to the
// original, the per-frame hook runs, and the log reaches TTY and USRDIR/ucmr/ps3net.log.
// Expected log: "ps3net smoke: start ...", "ps3net smoke: first frame", "ps3net smoke: GetStatus #1..3 -> ...".
#include "rt.h"

namespace {
volatile uint32_t g_frames = 0, g_calls = 0;

void smoke_frame() {
    if (__atomic_fetch_add(&g_frames, 1u, __ATOMIC_ACQ_REL) == 0) rt::log("ps3net smoke: first frame");
}
}  // namespace

extern "C" void ps3net_start() {
    const rt::Config &c = rt::config();
    char title[sizeof c.title_id + 1] = {};
    rt::mem_copy(title, c.title_id, sizeof c.title_id);
    rt::log("ps3net smoke: start game=U%u title=%s build=%.16s layer=%.16s usrdir=%s", c.game, title, c.build,
            c.layer_version, rt::usrdir());
    rt::on_frame(smoke_frame);
}

// sceNpManagerGetStatus(s32 *status)
extern "C" int32_t smoke_np_get_status(uint32_t status_ptr) {
    const int32_t r = rt::orig(0xa7bff757, status_ptr);
    const uint32_t n = __atomic_add_fetch(&g_calls, 1u, __ATOMIC_ACQ_REL);
    if (n <= 3) {
        const int32_t st = status_ptr ? *(volatile int32_t *)rt::ptr(status_ptr) : -1;
        rt::log("ps3net smoke: GetStatus #%u -> 0x%08x status %d", n, (uint32_t)r, st);
    }
    return r;
}
UCMR_HOOK(0xa7bff757, smoke_np_get_status)
