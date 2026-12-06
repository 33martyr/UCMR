// Uncharted 3 1.02, 6 Dec 2026: weapon recoil follows and returns at the same speed at any frame rate.
//
// The kick part of the shared aim function keeps, per weapon, a kick state: the current kick on two axes, an
// accumulated climb, and smoothed ("followed") copies of them that the aim uses. Two things in it are counted in frames
// rather than in time:
// - the follow step moves each followed value a fixed fraction k (a weapon parameter, clamped by the game to 0..1) of
//   the way to its target every frame, so at 60 FPS it closes the gap twice as fast per second as at 30 FPS;
// - in the kick mode that tests "fired this frame", the return of the kick and of the climb toward zero (speed per
//   second times the frame time) is skipped only on the shot frame itself: 1/30 s after each shot at 30 FPS but only
//   1/144 s at 144 FPS, so automatic fire climbs less at high frame rates.
// Both now follow a reference rate R: 30 Hz in a net game (multiplayer and co-op, PS3 multiplayer's 30 FPS) and 60 Hz in
// the campaign (the PS4 version's rate); kRecoilRateCampaign in u3fix_hook.h is the one place to change the latter.
// - Follow (both follow steps): the fraction becomes 1 - (1 - c)^(R * dt), c being the game's clamped k; at R FPS that
//   is c itself. With a frame time that is not finite or not above 0, c as before.
// - Hold (the "fired this frame" mode only): a shot frame starts a hold of max(0, 1/R - dt) seconds for that kick state;
//   on the frames without a shot the two return steps use max(0, dt - hold) instead of dt while the hold runs down. At R
//   FPS or slower the hold is always 0 and nothing changes; faster, the return pauses 1/R s after each shot, as at R FPS.
// Everything else in the function is untouched. The holds are kept per kick state (its address) in a small table, the
// least recently used entry given to a new state when it is full (losing one only loses that hold); the function runs
// on several job threads, so the table is locked, and the frame's return time is kept per thread from the no-shot
// entry to the two return steps of the same call.
//
// Six places are hooked through stubs that keep every volatile register (call_stub): the load of k in each follow step
// (the result goes to the register the load wrote), the store of the new kick on a shot frame (kept), the first load at
// the no-shot entry (kept), and the two multiplications by the frame time. The frame time comes from the game's clock
// (the global the function itself loads, decoded from its lea). Found by their bytes; all six or none.
// UNCHARTED_U3_RECOIL_RATE=0 leaves the function alone.
#include "u3fix.h"
#include "u3fix_hook.h"
#include "../../gpu/shim/gow3_netgame.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>

namespace u3fix {

namespace {

struct Site {
    const char *name;
    unsigned char bytes[26];
    unsigned length;
    unsigned at;         // the hooked instruction, from the pattern's start
    unsigned replaced;   // its length
};

enum { kFollowA, kFollowB, kShot, kNoShot, kReturn1, kReturn2, kSites };

const Site kSiteList[kSites] = {
    // vaddss xmm0,xmm0,xmm1; vmovss xmm1,[r15+0x18]; vsubss xmm2,xmm0,xmm1; vmovss xmm0,[r14+0x14] (k); vucomiss xmm4,xmm0
    {"follow A",
     {0xc5, 0xfa, 0x58, 0xc1, 0xc4, 0xc1, 0x7a, 0x10, 0x4f, 0x18, 0xc5, 0xfa, 0x5c, 0xd1, 0xc4, 0xc1, 0x7a, 0x10, 0x46,
      0x14, 0xc5, 0xf8, 0x2e, 0xe0},
     24, 14, 6},
    // vmovss xmm2,[r15+0x14]; vmovss xmm1,[r15+0x18]; vsubss xmm3,xmm2,xmm1; vmovss xmm2,[r14+0x14] (k); vucomiss xmm0,xmm2
    {"follow B",
     {0xc4, 0xc1, 0x7a, 0x10, 0x57, 0x14, 0xc4, 0xc1, 0x7a, 0x10, 0x4f, 0x18, 0xc5, 0xea, 0x5c, 0xd9, 0xc4, 0xc1, 0x7a,
      0x10, 0x56, 0x14, 0xc5, 0xf8, 0x2e, 0xc2},
     26, 16, 6},
    // vmulss xmm0,xmm1,xmm0; vmovss [r15+0x14],xmm0 (the new kick); vmovss xmm1,[r15+0x20]
    {"shot", {0xc5, 0xf2, 0x59, 0xc0, 0xc4, 0xc1, 0x7a, 0x11, 0x47, 0x14, 0xc4, 0xc1, 0x7a, 0x10, 0x4f, 0x20}, 16, 4, 6},
    // vmovss xmm1,[r15+4]; vmovss xmm0,[r15+0x14]; vmulss xmm2,xmm1,xmm1; vmulss xmm3,xmm0,xmm0
    {"no-shot entry",
     {0xc4, 0xc1, 0x7a, 0x10, 0x4f, 0x04, 0xc4, 0xc1, 0x7a, 0x10, 0x47, 0x14, 0xc5, 0xf2, 0x59, 0xd1, 0xc5, 0xfa, 0x59,
      0xd8},
     20, 0, 6},
    // vmovss xmm3,[r14+0x18]; vmulss xmm3,xmm3,[rax+0x14] (dt); vsubss xmm3,xmm2,xmm3
    {"return 1", {0xc4, 0xc1, 0x7a, 0x10, 0x5e, 0x18, 0xc5, 0xe2, 0x59, 0x58, 0x14, 0xc5, 0xea, 0x5c, 0xdb}, 15, 6, 5},
    // vmovss xmm2,[r14+0x1c]; vmulss xmm2,xmm2,[rax+0x14] (dt); vsubss xmm2,xmm1,xmm2
    {"return 2", {0xc4, 0xc1, 0x7a, 0x10, 0x56, 0x1c, 0xc5, 0xea, 0x59, 0x50, 0x14, 0xc5, 0xf2, 0x5c, 0xd2}, 15, 6, 5},
};
constexpr uint64_t kClockLeaBack = 0x11;   // lea rax,[the clock global], this far before the return 1 pattern

const unsigned char *g_clock = nullptr;   // the global: -> object, +0xa0 -> the clock, +0x14 the frame time (s)

// NaN while the clock is not there: the follow then keeps the game's fraction and the return its own frame time
float frame_time() {
    const unsigned char *p;
    std::memcpy(&p, g_clock, 8);
    if (!p) return NAN;
    std::memcpy(&p, p + 0xa0, 8);
    if (!p) return NAN;
    float dt;
    std::memcpy(&dt, p + 0x14, 4);
    return dt;
}

float rate() { return Gow3NetGame::Active() ? kRecoilRateNetGame : kRecoilRateCampaign; }

// the holds, per kick state
struct Hold {
    const void *state;
    float seconds;
    uint64_t used;
};
constexpr unsigned kHolds = 16;
Hold g_holds[kHolds];
uint64_t g_use = 0;
std::mutex g_lock;
thread_local float t_return_time = NAN;   // this call's time for the return steps (NaN: none computed)

// xmm: the stub's saved xmm0..xmm15, four floats each
void set_scalar(float *xmm, unsigned x, float value) {
    xmm[4 * x] = value;   // as a scalar load: the upper lanes 0
    xmm[4 * x + 1] = xmm[4 * x + 2] = xmm[4 * x + 3] = 0.0f;
}

float load_k(const unsigned char *params) {
    float k;
    std::memcpy(&k, params + 0x14, 4);
    return k;
}

__attribute__((sysv_abi)) void follow_a(float *xmm, const unsigned char *params) {
    set_scalar(xmm, 0, recoil_follow_fraction(load_k(params), frame_time(), rate()));
}

__attribute__((sysv_abi)) void follow_b(float *xmm, const unsigned char *params) {
    set_scalar(xmm, 2, recoil_follow_fraction(load_k(params), frame_time(), rate()));
}

__attribute__((sysv_abi)) void shot(float *, const void *state) {
    const float hold = recoil_hold_after_shot(frame_time(), rate());
    std::lock_guard<std::mutex> lock(g_lock);
    Hold *slot = nullptr;
    for (Hold &h : g_holds)
        if (h.state == state) slot = &h;
    if (!slot) {
        if (hold == 0.0f) return;   // nothing to hold: no entry needed
        slot = &g_holds[0];
        for (Hold &h : g_holds)
            if (h.used < slot->used) slot = &h;   // a free entry (used 0) or the least recently used
        slot->state = state;
    }
    slot->seconds = hold;
    slot->used = ++g_use;
}

__attribute__((sysv_abi)) void no_shot(float *, const void *state) {
    const float dt = frame_time();
    std::lock_guard<std::mutex> lock(g_lock);
    for (Hold &h : g_holds)
        if (h.state == state) {
            h.used = ++g_use;
            t_return_time = recoil_return_time(h.seconds, dt);
            return;
        }
    t_return_time = dt;
}

float return_time(const unsigned char *clock) {
    if (!std::isnan(t_return_time)) return t_return_time;
    float dt;
    std::memcpy(&dt, clock + 0x14, 4);
    return dt;
}

__attribute__((sysv_abi)) void return_1(float *xmm, const unsigned char *clock) { xmm[4 * 3] *= return_time(clock); }
__attribute__((sysv_abi)) void return_2(float *xmm, const unsigned char *clock) { xmm[4 * 2] *= return_time(clock); }

}  // namespace

float recoil_follow_fraction(float k, float dt, float rate) {
    const float c = !(k <= 1.0f) ? 1.0f : k < 0.0f ? 0.0f : k;   // above 1 or NaN: 1
    if (!std::isfinite(dt) || !(dt > 0.0f)) return c;
    return static_cast<float>(1.0 - std::pow(1.0 - static_cast<double>(c), static_cast<double>(rate) * dt));
}

float recoil_hold_after_shot(float dt, float rate) {
    const float hold = 1.0f / rate - dt;
    return hold > 0.0f ? hold : 0.0f;   // NaN: 0
}

float recoil_return_time(float &hold, float dt) {
    if (!std::isfinite(dt) || !(dt > 0.0f)) return dt;
    const float time = dt - hold;
    hold = hold > dt ? hold - dt : 0.0f;
    return time > 0.0f ? time : 0.0f;
}

bool install_recoil_rate(unsigned char *image, uint64_t size) {
    uint64_t at[kSites];
    unsigned found = 0;
    for (unsigned i = 0; i < kSites; i++) {
        at[i] = find_unique(image, size, kSiteList[i].bytes, kSiteList[i].length);
        found += at[i] != kNotFound;
    }
    if (!found) return false;
    const uint64_t lea = at[kReturn1] - kClockLeaBack;
    if (found != kSites || at[kReturn1] < kClockLeaBack || image[lea] != 0x48 || image[lea + 1] != 0x8d ||
        image[lea + 2] != 0x05) {
        bytes_differ("weapon recoil rate");
        return false;
    }
    if (switched_off("UNCHARTED_U3_RECOIL_RATE")) return false;
    int32_t rel;
    std::memcpy(&rel, image + lea + 3, 4);
    const int64_t clock = static_cast<int64_t>(lea + 7) + rel;
    if (clock < 0 || static_cast<uint64_t>(clock) + 8 > size) {
        bytes_differ("weapon recoil rate");
        return false;
    }
    g_clock = image + clock;
    struct Hook {
        std::initializer_list<unsigned char> arguments;
        uint64_t handler;
        bool keep;   // the replaced instruction runs after the call
    };
    // mov rdi,rsp (the saved xmm registers), then mov rsi, r14 (the parameters) / r15 (the kick state) / rax (the clock)
    const Hook hooks[kSites] = {
        {{0x48, 0x89, 0xe7, 0x4c, 0x89, 0xf6}, reinterpret_cast<uint64_t>(&follow_a), false},
        {{0x48, 0x89, 0xe7, 0x4c, 0x89, 0xf6}, reinterpret_cast<uint64_t>(&follow_b), false},
        {{0x48, 0x89, 0xe7, 0x4c, 0x89, 0xfe}, reinterpret_cast<uint64_t>(&shot), true},
        {{0x48, 0x89, 0xe7, 0x4c, 0x89, 0xfe}, reinterpret_cast<uint64_t>(&no_shot), true},
        {{0x48, 0x89, 0xe7, 0x48, 0x89, 0xc6}, reinterpret_cast<uint64_t>(&return_1), false},
        {{0x48, 0x89, 0xe7, 0x48, 0x89, 0xc6}, reinterpret_cast<uint64_t>(&return_2), false},
    };
    const unsigned char *stub[kSites];
    for (unsigned i = 0; i < kSites; i++) {
        const Site &s = kSiteList[i];
        const uint64_t hook = at[i] + s.at;
        stub[i] = call_stub(image, size, hooks[i].arguments, hooks[i].handler, hooks[i].keep ? image + hook : nullptr,
                            hooks[i].keep ? s.replaced : 0, hook + s.replaced);
        if (!stub[i]) return false;
    }
    for (unsigned i = 0; i < kSites; i++)
        if (!jump_to(image, at[i] + kSiteList[i].at, kSiteList[i].replaced, stub[i])) return false;
    std::printf("Uncharted 3: weapon recoil follows and returns at any frame rate as at %g FPS (net games) / %g FPS "
                "(campaign) (%#llx, %#llx, %#llx, %#llx, %#llx, %#llx)\n",
                static_cast<double>(kRecoilRateNetGame), static_cast<double>(kRecoilRateCampaign),
                static_cast<unsigned long long>(at[kFollowA] + kSiteList[kFollowA].at),
                static_cast<unsigned long long>(at[kFollowB] + kSiteList[kFollowB].at),
                static_cast<unsigned long long>(at[kShot] + kSiteList[kShot].at),
                static_cast<unsigned long long>(at[kNoShot] + kSiteList[kNoShot].at),
                static_cast<unsigned long long>(at[kReturn1] + kSiteList[kReturn1].at),
                static_cast<unsigned long long>(at[kReturn2] + kSiteList[kReturn2].at));
    std::fflush(stdout);
    return true;
}

}  // namespace u3fix
