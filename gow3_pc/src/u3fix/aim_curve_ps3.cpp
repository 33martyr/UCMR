// aim_curve_ps3.cpp: restore PS3 aim stick curve (raw deadzone entry, node axis lock, and node exponent).
#include "code_emit.h"
#include "u3fix_hook.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace u3fix {

void apply_ps3_axis_lock(const AxisLockParams &p, float &x, float &y) {
    if (p.enabled == 0) return;
    const float ax = std::fabs(x);
    const float ay = std::fabs(y);
    if (ax > p.horiz_min_x && ay < p.horiz_max_y) {
        y = 0.0f;
    }
    if (ay > p.vert_min_y && ax < p.vert_max_x) {
        x = 0.0f;
    }
}

float resolve_stick_exponent(float node_exponent) {
    constexpr float kFallback = 0.65f;
    if (!std::isfinite(node_exponent) || node_exponent < 0.1f || node_exponent > 8.0f) {
        return kFallback;
    }
    return node_exponent;
}

namespace {

// 1. Radial 0.05 dead zone block added in PS4 1.02; +0xff resumes at the node's own deadzone check.
constexpr unsigned char kRadialDeadzone[] = {
    0xc5, 0xfa, 0x10, 0x50, 0x18,  // vmovss xmm2, [rax + 0x18]
    0xc5, 0xfa, 0x10, 0x40, 0x1c,  // vmovss xmm0, [rax + 0x1c]
    0xc5, 0xea, 0x59, 0xca,        // vmulss xmm1, xmm2, xmm2
    0xc5, 0xfa,
};
constexpr uint64_t kDeadzoneSkip = 0xff;
constexpr unsigned char kAfterDeadzone[] = {
    0xc5, 0xfa, 0x10, 0x40, 0x10,                    // vmovss xmm0, [rax + 0x10]
    0xc5, 0xfa, 0x10, 0x8b, 0xe8, 0x13, 0x00, 0x00,  // vmovss xmm1, [rbx + 0x13e8]
};

// 2. Point right before powf on X where xmm2 loads -1.0f (8 bytes).
constexpr unsigned char kAxisLockSite[] = {
    0xc5, 0xfa, 0x10, 0x15, 0x8b, 0xc5, 0xb1, 0x00,  // vmovss xmm2, [rip + ...] (-1.0f)
    0xc5, 0xe0, 0x57, 0xdb,                          // vxorps xmm3, xmm3, xmm3
    0xc5, 0xf8, 0x2e, 0xd8,                          // vucomiss xmm3, xmm0
};

// 3 & 4. Hardcoded 0.65f loads into xmm1 right before powf for X and Y (8 bytes each).
constexpr unsigned char kExpXSite[] = {
    0xc5, 0xfa, 0x10, 0x0d, 0x5c, 0xc5, 0xb1, 0x00,  // vmovss xmm1, [rip + ...] (0.65f)
    0xe8, 0xcf, 0x31, 0xa7, 0x00,                    // call powf
    0xc5, 0xfa, 0x10,
};
constexpr unsigned char kExpYSite[] = {
    0xc5, 0xfa, 0x10, 0x0d, 0xf6, 0xc4, 0xb1, 0x00,  // vmovss xmm1, [rip + ...] (0.65f)
    0xe8, 0x69, 0x31, 0xa7, 0x00,                    // call powf
    0xc5, 0xfa, 0x10,
};

bool verify_rip_float(const unsigned char *image, uint64_t size, uint64_t load_at, float expected) {
    if (load_at + 8 > size) return false;
    int32_t disp = 0;
    std::memcpy(&disp, image + load_at + 4, sizeof(disp));
    const int64_t target = static_cast<int64_t>(load_at + 8) + disp;
    if (target < 0 || static_cast<uint64_t>(target) + 4 > size) return false;
    float value = 0.0f;
    std::memcpy(&value, image + target, sizeof(value));
    return std::fabs(value - expected) < 1e-5f;
}

__attribute__((sysv_abi)) void axis_lock_callback(CpuContext *ctx) {
    // Replaces `vmovss xmm2, [rip + disp32]` loading -1.0f.
    ctx->xmm[2][0] = -1.0f;
    const auto *aim = reinterpret_cast<const unsigned char *>(ctx->rbx);
    auto *frame = reinterpret_cast<unsigned char *>(ctx->rbp);
    if (!aim || !frame) return;

    AxisLockParams p{};
    std::memcpy(&p.enabled, aim + 0x13f0, sizeof(p.enabled));
    std::memcpy(&p.horiz_min_x, aim + 0x13f4, sizeof(p.horiz_min_x));
    std::memcpy(&p.horiz_max_y, aim + 0x13f8, sizeof(p.horiz_max_y));
    std::memcpy(&p.vert_max_x, aim + 0x13fc, sizeof(p.vert_max_x));
    std::memcpy(&p.vert_min_y, aim + 0x1400, sizeof(p.vert_min_y));

    float x = ctx->xmm[1][0];
    float y = 0.0f;
    std::memcpy(&y, frame - 0x40, sizeof(y));

    apply_ps3_axis_lock(p, x, y);

    ctx->xmm[1][0] = x;
    if (x == 0.0f) ctx->xmm[0][0] = 0.0f;
    std::memcpy(frame - 0x40, &y, sizeof(y));
}

__attribute__((sysv_abi)) void exponent_callback(CpuContext *ctx) {
    const auto *aim = reinterpret_cast<const unsigned char *>(ctx->rbx);
    float node_exp = 0.65f;
    if (aim) {
        std::memcpy(&node_exp, aim + 0x13e4, sizeof(node_exp));
    }
    ctx->xmm[1][0] = resolve_stick_exponent(node_exp);
}

}  // namespace

bool install_aim_curve_ps3(unsigned char *image, uint64_t size) {
    if (const char *env = std::getenv("GOW3_U3_AIM_CURVE"); env && env[0] == '0') return false;

    const uint64_t dz_at = find_unique(image, size, kRadialDeadzone, sizeof(kRadialDeadzone));
    const uint64_t lock_at = find_unique(image, size, kAxisLockSite, sizeof(kAxisLockSite));
    const uint64_t ex_at = find_unique(image, size, kExpXSite, sizeof(kExpXSite));
    const uint64_t ey_at = find_unique(image, size, kExpYSite, sizeof(kExpYSite));
    if (dz_at == kNotFound || lock_at == kNotFound || ex_at == kNotFound || ey_at == kNotFound) {
        return false;
    }

    if (dz_at + kDeadzoneSkip + sizeof(kAfterDeadzone) > size) return false;
    if (std::memcmp(image + dz_at + kDeadzoneSkip, kAfterDeadzone, sizeof(kAfterDeadzone)) != 0) return false;
    if (!verify_rip_float(image, size, lock_at, -1.0f) ||
        !verify_rip_float(image, size, ex_at, 0.65f) ||
        !verify_rip_float(image, size, ey_at, 0.65f)) {
        return false;
    }

    const bool keep_radial_dz = [] {
        const char *env = std::getenv("GOW3_U3_AIM_DEADZONE");
        return env && env[0] == '1';
    }();

    unsigned char *stub = stub_page_near(image, size);
    if (!stub) return false;

    StubBuilder sb(stub);

    unsigned char *dz_stub = nullptr;
    if (!keep_radial_dz) {
        dz_stub = sb.cursor();
        sb.vmovss_load_mem_disp32(7, Reg::Rax, 0x18);
        sb.vmovss_load_mem_disp32(5, Reg::Rax, 0x1c);
        sb.vxorps_zero(6);
        sb.jmp_rel32(image + dz_at + kDeadzoneSkip);
    }

    unsigned char *lock_stub = sb.cursor();
    sb.emit_context_call(&axis_lock_callback);
    sb.jmp_rel32(image + lock_at + 8);

    unsigned char *ex_stub = sb.cursor();
    sb.emit_context_call(&exponent_callback);
    sb.jmp_rel32(image + ex_at + 8);

    unsigned char *ey_stub = sb.cursor();
    sb.emit_context_call(&exponent_callback);
    sb.jmp_rel32(image + ey_at + 8);

    if (!sb.ok() || !finish_stub(stub)) return false;

    if (dz_stub && !jump_to(image, dz_at, 5, dz_stub)) return false;
    if (!jump_to(image, lock_at, 8, lock_stub)) return false;
    if (!jump_to(image, ex_at, 8, ex_stub)) return false;
    if (!jump_to(image, ey_at, 8, ey_stub)) return false;

    std::printf("Uncharted 3: restored PS3 aim curve (axis lock %#llx, exponents %#llx/%#llx%s)\n",
                static_cast<unsigned long long>(lock_at), static_cast<unsigned long long>(ex_at),
                static_cast<unsigned long long>(ey_at),
                keep_radial_dz ? ", keeping 0.05 radial dead zone" : ", raw dead zone entry");
    std::fflush(stdout);
    return true;
}

}  // namespace u3fix
