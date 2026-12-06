// Uncharted 3 1.02: make weapon recoil follow and automatic-rifle recoil return independent of FPS.
//
// UpdateKickBack has two frame-counted steps that change recoil above PS3's 30 FPS:
// 1. Aim follow applies a fixed per-frame fraction k regardless of dt, doubling shake at 60 FPS.
//    Replace k with 1 - (1 - k)^(30 * dt) when dt < 1/30 s.
// 2. Automatic weapons (+0x54 == 1) skip recoil return on the shot frame (1/30 s on PS3, but
//    1/60..1/144 s on PC). Hold return for 1/30 s after each shot, then return by remaining dt.
// At 30 FPS or below nothing changes. GOW3_U3_RECOIL_FPS=0 disables this fix.
#include "u3fix.h"
#include "u3fix_hook.h"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace u3fix {

namespace {

constexpr float kPs3Frame = 1.0f / 30.0f;

constexpr unsigned char kSiteK2[] = {
    0xc4, 0xc1, 0x7a, 0x10, 0x56, 0x14, 0xc5, 0xf8, 0x2e, 0xc2, 0xc5, 0xf8, 0x28, 0xe0, 0x72, 0x0d};
constexpr unsigned char kSiteK0[] = {
    0xc4, 0xc1, 0x7a, 0x10, 0x46, 0x14, 0xc5, 0xf8, 0x2e, 0xe0, 0xc5, 0xf8, 0x28, 0xdc, 0x72, 0x0d};
constexpr unsigned char kSiteShot[] = {
    0xc4, 0xc1, 0x7a, 0x11, 0x47, 0x14, 0xc4, 0xc1, 0x7a, 0x10, 0x4f, 0x20, 0xc5, 0xfa, 0x10, 0xad};
constexpr unsigned char kSiteNoShot[] = {
    0xc4, 0xc1, 0x7a, 0x10, 0x4f, 0x04, 0xc4, 0xc1, 0x7a, 0x10, 0x47, 0x14, 0xc5, 0xf2, 0x59, 0xd1};
constexpr unsigned char kSiteDt3[] = {
    0xc5, 0xe2, 0x59, 0x58, 0x14, 0xc5, 0xea, 0x5c, 0xdb, 0xc5, 0xd8, 0x57, 0xe4, 0xc5, 0xda, 0x5f};
constexpr unsigned char kSiteDt2[] = {
    0xc5, 0xea, 0x59, 0x50, 0x14, 0xc5, 0xf2, 0x5c, 0xd2, 0xc5, 0xe0, 0x57, 0xdb, 0xc5, 0xe2, 0x5f};

const unsigned char *g_clock_proc_slot = nullptr;
float g_dt_eff = 0.0f;

struct RecoilHold {
    const void *state = nullptr;
    float wait = 0.0f;
};
RecoilHold g_holds[8];
unsigned g_hold_next = 0;
std::atomic<uint32_t> g_shots{0};

float current_dt() {
    if (!g_clock_proc_slot) return 0.0f;
    const unsigned char *const proc =
        *reinterpret_cast<const unsigned char *const volatile *>(g_clock_proc_slot);
    const unsigned char *const clk =
        proc ? *reinterpret_cast<const unsigned char *const volatile *>(proc + 0xa0) : nullptr;
    const float dt = clk ? *reinterpret_cast<const volatile float *>(clk + 0x14) : 0.0f;
    return dt > 0.0f && dt < 1.0f ? dt : 0.0f;
}

float *hold_for(const void *state) {
    for (auto &entry : g_holds) {
        if (entry.state == state) return &entry.wait;
    }
    RecoilHold &slot = g_holds[g_hold_next++ % 8];
    slot.state = state;
    slot.wait = 0.0f;
    return &slot.wait;
}

__attribute__((sysv_abi)) float scale_kick_k(float k) {
    const float dt = current_dt();
    if (!(dt > 0.0f) || dt >= kPs3Frame || !(k > 0.0f) || k >= 1.0f) return k;
    return 1.0f - std::pow(1.0f - k, dt * 30.0f);
}

__attribute__((sysv_abi)) void on_auto_shot(void *state) {
    const float dt = current_dt();
    *hold_for(state) = dt > 0.0f && dt < kPs3Frame ? kPs3Frame - dt : 0.0f;
    if (g_shots.fetch_add(1, std::memory_order_relaxed) == 0) {
        std::printf("Uncharted 3: recoil cadence active at %.0f FPS (post-shot hold %.1f ms)\n",
                    dt > 0.0f ? 1.0 / dt : 0.0,
                    dt > 0.0f && dt < kPs3Frame ? (kPs3Frame - dt) * 1000.0 : 0.0);
        std::fflush(stdout);
    }
}

__attribute__((sysv_abi)) void on_auto_noshot(void *state) {
    const float dt = current_dt();
    float *const wait = hold_for(state);
    if (*wait >= dt) {
        *wait -= dt;
        g_dt_eff = 0.0f;
    } else {
        g_dt_eff = dt - *wait;
        *wait = 0.0f;
    }
}

void emit_jmp_abs(unsigned char *p, unsigned &n, uint64_t dst) {
    const unsigned char op[] = {0xff, 0x25, 0x00, 0x00, 0x00, 0x00};
    std::memcpy(p + n, op, sizeof(op));
    n += sizeof(op);
    std::memcpy(p + n, &dst, 8);
    n += 8;
}

void emit_call_abs(unsigned char *p, unsigned &n, const void *fn) {
    const unsigned char op[] = {0xff, 0x15, 0x02, 0x00, 0x00, 0x00, 0xeb, 0x08};
    const uint64_t addr = reinterpret_cast<uint64_t>(fn);
    std::memcpy(p + n, op, sizeof(op));
    n += sizeof(op);
    std::memcpy(p + n, &addr, 8);
    n += 8;
}

// Relay preserving GPR scratch regs (rax..r11) and xmm0..xmm15 across a SysV C++ call.
unsigned build_relay(unsigned char *p, const void *fn, int kind) {
    static constexpr unsigned char kHead[] = {
        0x55, 0x48, 0x89, 0xe5, 0x48, 0x83, 0xe4, 0xf0, 0x48, 0x81, 0xec, 0x00, 0x01, 0x00, 0x00,
        0xc5, 0xf8, 0x11, 0x04, 0x24, 0xc5, 0xf8, 0x11, 0x4c, 0x24, 0x10,
        0xc5, 0xf8, 0x11, 0x54, 0x24, 0x20, 0xc5, 0xf8, 0x11, 0x5c, 0x24, 0x30,
        0xc5, 0xf8, 0x11, 0x64, 0x24, 0x40, 0xc5, 0xf8, 0x11, 0x6c, 0x24, 0x50,
        0xc5, 0xf8, 0x11, 0x74, 0x24, 0x60, 0xc5, 0xf8, 0x11, 0x7c, 0x24, 0x70,
        0xc5, 0x78, 0x11, 0x84, 0x24, 0x80, 0x00, 0x00, 0x00,
        0xc5, 0x78, 0x11, 0x8c, 0x24, 0x90, 0x00, 0x00, 0x00,
        0xc5, 0x78, 0x11, 0x94, 0x24, 0xa0, 0x00, 0x00, 0x00,
        0xc5, 0x78, 0x11, 0x9c, 0x24, 0xb0, 0x00, 0x00, 0x00,
        0xc5, 0x78, 0x11, 0xa4, 0x24, 0xc0, 0x00, 0x00, 0x00,
        0xc5, 0x78, 0x11, 0xac, 0x24, 0xd0, 0x00, 0x00, 0x00,
        0xc5, 0x78, 0x11, 0xb4, 0x24, 0xe0, 0x00, 0x00, 0x00,
        0xc5, 0x78, 0x11, 0xbc, 0x24, 0xf0, 0x00, 0x00, 0x00,
        0x50, 0x51, 0x52, 0x56, 0x57, 0x41, 0x50, 0x41, 0x51, 0x41, 0x52, 0x41, 0x53, 0x41, 0x53};
    static constexpr unsigned char kTail[] = {
        0x41, 0x5b, 0x41, 0x5b, 0x41, 0x5a, 0x41, 0x59, 0x41, 0x58, 0x5f, 0x5e, 0x5a, 0x59, 0x58,
        0xc5, 0xf8, 0x10, 0x04, 0x24, 0xc5, 0xf8, 0x10, 0x4c, 0x24, 0x10,
        0xc5, 0xf8, 0x10, 0x54, 0x24, 0x20, 0xc5, 0xf8, 0x10, 0x5c, 0x24, 0x30,
        0xc5, 0xf8, 0x10, 0x64, 0x24, 0x40, 0xc5, 0xf8, 0x10, 0x6c, 0x24, 0x50,
        0xc5, 0xf8, 0x10, 0x74, 0x24, 0x60, 0xc5, 0xf8, 0x10, 0x7c, 0x24, 0x70,
        0xc5, 0x78, 0x10, 0x84, 0x24, 0x80, 0x00, 0x00, 0x00,
        0xc5, 0x78, 0x10, 0x8c, 0x24, 0x90, 0x00, 0x00, 0x00,
        0xc5, 0x78, 0x10, 0x94, 0x24, 0xa0, 0x00, 0x00, 0x00,
        0xc5, 0x78, 0x10, 0x9c, 0x24, 0xb0, 0x00, 0x00, 0x00,
        0xc5, 0x78, 0x10, 0xa4, 0x24, 0xc0, 0x00, 0x00, 0x00,
        0xc5, 0x78, 0x10, 0xac, 0x24, 0xd0, 0x00, 0x00, 0x00,
        0xc5, 0x78, 0x10, 0xb4, 0x24, 0xe0, 0x00, 0x00, 0x00,
        0xc5, 0x78, 0x10, 0xbc, 0x24, 0xf0, 0x00, 0x00, 0x00,
        0x48, 0x89, 0xec, 0x5d, 0xc3};
    static constexpr unsigned char kArgK[] = {0xc4, 0xc1, 0x7a, 0x10, 0x46, 0x14};
    static constexpr unsigned char kArgState[] = {0x4c, 0x89, 0xff};
    static constexpr unsigned char kOutXmm2[] = {
        0xc5, 0xf0, 0x57, 0xc9, 0xc5, 0xf2, 0x10, 0xc8, 0xc5, 0xf8, 0x11, 0x4c, 0x24, 0x70};
    static constexpr unsigned char kOutXmm0[] = {
        0xc5, 0xf0, 0x57, 0xc9, 0xc5, 0xf2, 0x10, 0xc8, 0xc5, 0xf8, 0x11, 0x4c, 0x24, 0x50};

    unsigned n = 0;
    std::memcpy(p + n, kHead, sizeof(kHead));
    n += sizeof(kHead);
    if (kind <= 1) {
        std::memcpy(p + n, kArgK, sizeof(kArgK));
        n += sizeof(kArgK);
    } else {
        std::memcpy(p + n, kArgState, sizeof(kArgState));
        n += sizeof(kArgState);
    }
    emit_call_abs(p, n, fn);
    if (kind == 0) {
        std::memcpy(p + n, kOutXmm2, sizeof(kOutXmm2));
        n += sizeof(kOutXmm2);
    } else if (kind == 1) {
        std::memcpy(p + n, kOutXmm0, sizeof(kOutXmm0));
        n += sizeof(kOutXmm0);
    }
    std::memcpy(p + n, kTail, sizeof(kTail));
    n += sizeof(kTail);
    return n;
}

}  // namespace

bool install_recoil_fps(unsigned char *image, uint64_t size) {
    const char *env = std::getenv("GOW3_U3_RECOIL_FPS");
    if (env && env[0] == '0') return false;

    const uint64_t at_k2 = find_unique(image, size, kSiteK2, sizeof(kSiteK2));
    const uint64_t at_k0 = find_unique(image, size, kSiteK0, sizeof(kSiteK0));
    const uint64_t at_shot = find_unique(image, size, kSiteShot, sizeof(kSiteShot));
    const uint64_t at_noshot = find_unique(image, size, kSiteNoShot, sizeof(kSiteNoShot));
    const uint64_t at_dt3 = find_unique(image, size, kSiteDt3, sizeof(kSiteDt3));
    const uint64_t at_dt2 = find_unique(image, size, kSiteDt2, sizeof(kSiteDt2));
    if (at_k2 == kNotFound || at_k0 == kNotFound || at_shot == kNotFound ||
        at_noshot == kNotFound || at_dt3 == kNotFound || at_dt2 == kNotFound) {
        return false;
    }

    // Decode the frame-clock process slot from `lea rax, [rip+disp32]` 23 bytes before at_dt3.
    if (at_dt3 < 23 || image[at_dt3 - 23] != 0x48 || image[at_dt3 - 22] != 0x8d ||
        image[at_dt3 - 21] != 0x05) {
        return false;
    }
    int32_t clk_disp = 0;
    std::memcpy(&clk_disp, image + at_dt3 - 20, 4);
    const int64_t clk_off = static_cast<int64_t>(at_dt3 - 23 + 7) + clk_disp;
    if (clk_off < 0 || static_cast<uint64_t>(clk_off) + 8 > size) return false;

    unsigned char *page = stub_page_near(image, size);
    if (!page) return false;
    g_clock_proc_slot = image + clk_off;

    unsigned used = 0;
    const void *fns[4] = {
        reinterpret_cast<const void *>(&scale_kick_k),
        reinterpret_cast<const void *>(&scale_kick_k),
        reinterpret_cast<const void *>(&on_auto_shot),
        reinterpret_cast<const void *>(&on_auto_noshot),
    };
    unsigned char *relays[4] = {};
    for (int i = 0; i < 4; ++i) {
        relays[i] = page + used;
        used = (used + build_relay(page + used, fns[i], i) + 15u) & ~15u;
    }

    auto make_stub = [&](auto &&emit) -> unsigned char * {
        unsigned char *s = page + used;
        unsigned n = 0;
        emit(s, n);
        used = (used + n + 15u) & ~15u;
        return s;
    };

    unsigned char *s_k2 = make_stub([&](unsigned char *s, unsigned &n) {
        emit_call_abs(s, n, relays[0]);
        emit_jmp_abs(s, n, reinterpret_cast<uint64_t>(image + at_k2 + 6));
    });
    unsigned char *s_k0 = make_stub([&](unsigned char *s, unsigned &n) {
        emit_call_abs(s, n, relays[1]);
        emit_jmp_abs(s, n, reinterpret_cast<uint64_t>(image + at_k0 + 6));
    });
    unsigned char *s_shot = make_stub([&](unsigned char *s, unsigned &n) {
        std::memcpy(s + n, kSiteShot, 6);
        n += 6;
        emit_call_abs(s, n, relays[2]);
        emit_jmp_abs(s, n, reinterpret_cast<uint64_t>(image + at_shot + 6));
    });
    unsigned char *s_noshot = make_stub([&](unsigned char *s, unsigned &n) {
        emit_call_abs(s, n, relays[3]);
        std::memcpy(s + n, kSiteNoShot, 6);
        n += 6;
        emit_jmp_abs(s, n, reinterpret_cast<uint64_t>(image + at_noshot + 6));
    });
    auto make_dt_stub = [&](uint64_t site_at, unsigned char vex2, unsigned char modrm) {
        return make_stub([&](unsigned char *s, unsigned &n) {
            const uint64_t dt_addr = reinterpret_cast<uint64_t>(&g_dt_eff);
            s[n++] = 0x50;   // push rax
            s[n++] = 0x48;
            s[n++] = 0xb8;   // mov rax, &g_dt_eff
            std::memcpy(s + n, &dt_addr, 8);
            n += 8;
            s[n++] = 0xc5;
            s[n++] = vex2;
            s[n++] = 0x59;
            s[n++] = modrm;  // vmulss xmmN, xmmN, [rax]
            s[n++] = 0x58;   // pop rax
            emit_jmp_abs(s, n, reinterpret_cast<uint64_t>(image + site_at + 5));
        });
    };
    unsigned char *s_dt3 = make_dt_stub(at_dt3, 0xe2, 0x18);
    unsigned char *s_dt2 = make_dt_stub(at_dt2, 0xea, 0x10);
    if (used > 0x1000 || !finish_stub(page)) return false;

    if (!jump_to(image, at_k2, 6, s_k2) || !jump_to(image, at_k0, 6, s_k0) ||
        !jump_to(image, at_shot, 6, s_shot) || !jump_to(image, at_noshot, 6, s_noshot) ||
        !jump_to(image, at_dt3, 5, s_dt3) || !jump_to(image, at_dt2, 5, s_dt2)) {
        return false;
    }
    std::printf("Uncharted 3: weapon recoil follow and return scale independently of FPS (%#llx, "
                "GOW3_U3_RECOIL_FPS=0: off)\n",
                static_cast<unsigned long long>(at_k2));
    std::fflush(stdout);
    return true;
}

}  // namespace u3fix
