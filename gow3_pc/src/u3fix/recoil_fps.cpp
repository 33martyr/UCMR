// recoil_fps.cpp: make weapon recoil follow damping and post-shot recovery hold independent of frame rate.
#include "code_emit.h"
#include "u3fix_hook.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>

namespace u3fix {

float scale_recoil_lerp(float k_at_30hz, float dt) {
    if (!std::isfinite(k_at_30hz) || !std::isfinite(dt) || dt <= 0.0f) return k_at_30hz;
    if (k_at_30hz <= 0.0f) return 0.0f;
    if (k_at_30hz >= 1.0f) return 1.0f;
    const float frames = 30.0f * dt;
    return 1.0f - std::pow(1.0f - k_at_30hz, frames);
}

void RecoilHoldTracker::record_shot(uintptr_t key, float dt) {
    constexpr float kFrame30 = 1.0f / 30.0f;
    const float safe_dt = (std::isfinite(dt) && dt > 0.0f) ? dt : kFrame30;
    const float hold = std::max(0.0f, kFrame30 - safe_dt);
    Slot *slot = find_or_alloc(key);
    slot->hold_remaining = hold;
}

float RecoilHoldTracker::consume_recovery_dt(uintptr_t key, float dt) {
    if (!std::isfinite(dt) || dt <= 0.0f) return dt;
    Slot *slot = find(key);
    if (!slot || slot->hold_remaining <= 0.0f) return dt;
    if (dt <= slot->hold_remaining) {
        slot->hold_remaining -= dt;
        return 0.0f;
    }
    const float effective = dt - slot->hold_remaining;
    slot->hold_remaining = 0.0f;
    return effective;
}

RecoilHoldTracker::Slot *RecoilHoldTracker::find(uintptr_t key) {
    for (Slot &s : slots_) {
        if (s.key == key) return &s;
    }
    return nullptr;
}

RecoilHoldTracker::Slot *RecoilHoldTracker::find_or_alloc(uintptr_t key) {
    if (Slot *existing = find(key)) return existing;
    for (Slot &s : slots_) {
        if (s.key == 0) {
            s.key = key;
            s.hold_remaining = 0.0f;
            return &s;
        }
    }
    Slot &evict = slots_[next_evict_ % std::size(slots_)];
    ++next_evict_;
    evict.key = key;
    evict.hold_remaining = 0.0f;
    return &evict;
}

namespace {

constexpr unsigned char kRecoilK2[] = {
    0xc4, 0xc1, 0x7a, 0x10, 0x56, 0x14,  // vmovss xmm2, [r14 + 0x14]
    0xc5, 0xf8, 0x2e, 0xc2,              // vucomiss xmm0, xmm2
    0xc5, 0xf8, 0x28, 0xe0,              // vmovaps xmm4, xmm0
    0x72, 0x0d,                          // jb +13
};

constexpr unsigned char kRecoilK0[] = {
    0xc4, 0xc1, 0x7a, 0x10, 0x46, 0x14,  // vmovss xmm0, [r14 + 0x14]
    0xc5, 0xf8, 0x2e, 0xe0,              // vucomiss xmm4, xmm0
    0xc5, 0xf8, 0x28, 0xdc,              // vmovaps xmm3, xmm4
    0x72, 0x0d,                          // jb +13
};

constexpr unsigned char kRecoilShot[] = {
    0xc4, 0xc1, 0x7a, 0x11, 0x47, 0x14,  // vmovss [r15 + 0x14], xmm0
    0xc4, 0xc1, 0x7a, 0x10, 0x4f, 0x20,  // vmovss xmm1, [r15 + 0x20]
    0xc5, 0xfa, 0x10, 0xad,              // vmovss xmm5, [rbp - ...]
};

constexpr unsigned char kRecoilNoShot[] = {
    0xc4, 0xc1, 0x7a, 0x10, 0x4f, 0x04,  // vmovss xmm1, [r15 + 0x04]
    0xc4, 0xc1, 0x7a, 0x10, 0x47, 0x14,  // vmovss xmm0, [r15 + 0x14]
    0xc5, 0xf2, 0x59, 0xd1,              // vmulss xmm2, xmm1, xmm1
};

constexpr unsigned char kRecoilDt3[] = {
    0xc5, 0xe2, 0x59, 0x58, 0x14,        // vmulss xmm3, xmm3, [rax + 0x14]
    0xc5, 0xea, 0x5c, 0xdb,              // vsubss xmm3, xmm2, xmm3
    0xc5, 0xd8, 0x57, 0xe4,              // vxorps xmm4, xmm4, xmm4
    0xc5, 0xda, 0x5f,                    // vmaxss ...
};

constexpr unsigned char kRecoilDt2[] = {
    0xc5, 0xea, 0x59, 0x50, 0x14,        // vmulss xmm2, xmm2, [rax + 0x14]
    0xc5, 0xf2, 0x5c, 0xd2,              // vsubss xmm2, xmm1, xmm2
    0xc5, 0xe0, 0x57, 0xdb,              // vxorps xmm3, xmm3, xmm3
    0xc5, 0xe2, 0x5f,                    // vmaxss ...
};

constexpr uint64_t kClockLeaBack = 23;
const unsigned char *const *g_clock_root_slot = nullptr;

float read_frame_dt() {
    constexpr float kDefaultDt = 1.0f / 30.0f;
    if (!g_clock_root_slot) return kDefaultDt;
    const unsigned char *root = *g_clock_root_slot;
    if (!root) return kDefaultDt;
    const unsigned char *clk = nullptr;
    std::memcpy(&clk, root + 0xa0, sizeof(clk));
    if (!clk) return kDefaultDt;
    float dt = kDefaultDt;
    std::memcpy(&dt, clk + 0x14, sizeof(dt));
    return (std::isfinite(dt) && dt > 0.0f) ? dt : kDefaultDt;
}

thread_local RecoilHoldTracker t_tracker{};
thread_local float t_recovery_dt = 0.0f;
thread_local bool t_have_recovery_dt = false;

__attribute__((sysv_abi)) void recoil_k2_cb(CpuContext *ctx) {
    const auto *cfg = reinterpret_cast<const unsigned char *>(ctx->r14);
    float k = 0.0f;
    if (cfg) std::memcpy(&k, cfg + 0x14, sizeof(k));
    ctx->xmm[2][0] = scale_recoil_lerp(k, read_frame_dt());
}

__attribute__((sysv_abi)) void recoil_k0_cb(CpuContext *ctx) {
    const auto *cfg = reinterpret_cast<const unsigned char *>(ctx->r14);
    float k = 0.0f;
    if (cfg) std::memcpy(&k, cfg + 0x14, sizeof(k));
    ctx->xmm[0][0] = scale_recoil_lerp(k, read_frame_dt());
}

__attribute__((sysv_abi)) void recoil_shot_cb(CpuContext *ctx) {
    auto *state = reinterpret_cast<unsigned char *>(ctx->r15);
    if (state) {
        std::memcpy(state + 0x14, &ctx->xmm[0][0], sizeof(float));
        t_tracker.record_shot(ctx->r15, read_frame_dt());
    }
    t_have_recovery_dt = false;
}

__attribute__((sysv_abi)) void recoil_noshot_cb(CpuContext *ctx) {
    const auto *state = reinterpret_cast<const unsigned char *>(ctx->r15);
    float cur = 0.0f;
    if (state) std::memcpy(&cur, state + 0x04, sizeof(cur));
    ctx->xmm[1][0] = cur;
    t_recovery_dt = t_tracker.consume_recovery_dt(ctx->r15, read_frame_dt());
    t_have_recovery_dt = true;
}

float pick_recovery_dt(const CpuContext *ctx) {
    if (t_have_recovery_dt) return t_recovery_dt;
    const auto *clk = reinterpret_cast<const unsigned char *>(ctx->rax);
    float dt = 0.0f;
    if (clk) std::memcpy(&dt, clk + 0x14, sizeof(dt));
    return dt;
}

__attribute__((sysv_abi)) void recoil_dt3_cb(CpuContext *ctx) {
    ctx->xmm[3][0] *= pick_recovery_dt(ctx);
}

__attribute__((sysv_abi)) void recoil_dt2_cb(CpuContext *ctx) {
    ctx->xmm[2][0] *= pick_recovery_dt(ctx);
}

}  // namespace

bool install_recoil_fps(unsigned char *image, uint64_t size) {
    if (const char *env = std::getenv("GOW3_U3_RECOIL_FPS"); env && env[0] == '0') return false;

    const uint64_t k2_at = find_unique(image, size, kRecoilK2, sizeof(kRecoilK2));
    const uint64_t k0_at = find_unique(image, size, kRecoilK0, sizeof(kRecoilK0));
    const uint64_t shot_at = find_unique(image, size, kRecoilShot, sizeof(kRecoilShot));
    const uint64_t noshot_at = find_unique(image, size, kRecoilNoShot, sizeof(kRecoilNoShot));
    const uint64_t dt3_at = find_unique(image, size, kRecoilDt3, sizeof(kRecoilDt3));
    const uint64_t dt2_at = find_unique(image, size, kRecoilDt2, sizeof(kRecoilDt2));
    if (k2_at == kNotFound || k0_at == kNotFound || shot_at == kNotFound ||
        noshot_at == kNotFound || dt3_at == kNotFound || dt2_at == kNotFound) {
        return false;
    }

    // Verify `lea rax, [rip + disp32]; mov rax, [rax]; mov rax, [rax + 0xa0]` 23 bytes before dt3.
    if (dt3_at < kClockLeaBack) return false;
    const uint64_t lea_at = dt3_at - kClockLeaBack;
    if (image[lea_at] != 0x48 || image[lea_at + 1] != 0x8d || image[lea_at + 2] != 0x05) return false;
    if (image[lea_at + 7] != 0x48 || image[lea_at + 8] != 0x8b || image[lea_at + 9] != 0x00) return false;
    if (image[lea_at + 10] != 0x48 || image[lea_at + 11] != 0x8b || image[lea_at + 12] != 0x80 ||
        image[lea_at + 13] != 0xa0 || image[lea_at + 14] != 0x00 ||
        image[lea_at + 15] != 0x00 || image[lea_at + 16] != 0x00) {
        return false;
    }

    int32_t clock_disp = 0;
    std::memcpy(&clock_disp, image + lea_at + 3, sizeof(clock_disp));
    const int64_t clock_slot_off = static_cast<int64_t>(lea_at + 7) + clock_disp;
    if (clock_slot_off < 0 || static_cast<uint64_t>(clock_slot_off) + 8 > size) return false;
    g_clock_root_slot = reinterpret_cast<const unsigned char *const *>(image + clock_slot_off);

    // Split across two 4 KiB stub pages (3 context trampolines per page) with generous margin.
    unsigned char *page_a = stub_page_near(image, size);
    unsigned char *page_b = stub_page_near(image, size);
    if (!page_a || !page_b) return false;

    StubBuilder sba(page_a);
    unsigned char *k2_stub = sba.cursor();
    sba.emit_context_call(&recoil_k2_cb);
    sba.jmp_rel32(image + k2_at + 6);

    unsigned char *k0_stub = sba.cursor();
    sba.emit_context_call(&recoil_k0_cb);
    sba.jmp_rel32(image + k0_at + 6);

    unsigned char *shot_stub = sba.cursor();
    sba.emit_context_call(&recoil_shot_cb);
    sba.jmp_rel32(image + shot_at + 6);

    StubBuilder sbb(page_b);
    unsigned char *noshot_stub = sbb.cursor();
    sbb.emit_context_call(&recoil_noshot_cb);
    sbb.jmp_rel32(image + noshot_at + 6);

    unsigned char *dt3_stub = sbb.cursor();
    sbb.emit_context_call(&recoil_dt3_cb);
    sbb.jmp_rel32(image + dt3_at + 5);

    unsigned char *dt2_stub = sbb.cursor();
    sbb.emit_context_call(&recoil_dt2_cb);
    sbb.jmp_rel32(image + dt2_at + 5);

    if (!sba.ok() || !sbb.ok() || !finish_stub(page_a) || !finish_stub(page_b)) return false;

    if (!jump_to(image, k2_at, 6, k2_stub) || !jump_to(image, k0_at, 6, k0_stub) ||
        !jump_to(image, shot_at, 6, shot_stub) || !jump_to(image, noshot_at, 6, noshot_stub) ||
        !jump_to(image, dt3_at, 5, dt3_stub) || !jump_to(image, dt2_at, 5, dt2_stub)) {
        return false;
    }

    std::printf("Uncharted 3: weapon recoil follow and recovery hold scaled for FPS (shot %#llx)\n",
                static_cast<unsigned long long>(shot_at));
    std::fflush(stdout);
    return true;
}

}  // namespace u3fix
