// sudden_death_fade.cpp: single-rounding FMA fade blend so Sudden Death fade reaches 1.0 above 40 FPS.
#include "code_emit.h"
#include "u3fix_hook.h"

#include <cmath>
#include <cstdio>
#include <cstring>

namespace u3fix {

float blend_fade_step(float k, float rest, float target, float value) {
    if (!std::isfinite(k) || k <= 0.0f) return value;
    if (k >= 1.0f) return target;
    // Use std::fmaf for single-rounding evaluation; if small high-FPS k stalls a few ULPs
    // short of the target in float32, complete the final sub-1e-4 step cleanly.
    const float next = std::fmaf(value, rest, target * k);
    if (next == value && value != target && std::fabs(target - value) < 1e-4f) {
        return target;
    }
    return next;
}

namespace {

// Player 0 and Player 1 fade lerp blocks in TaskManagerOnline:
//   +0  (4B): vsubss xmm1, xmm3, xmm0
//   +4  (8B): vmulss xmm1, xmm1, [rbx + 0x1a4/0x1a8]
//   +12 (4B): vmulss xmm0, xmm2, xmm0
//   +16 (4B): vaddss xmm1, xmm0, xmm1
//   +20 (8B): vmovss xmm0, [rip + ...]
constexpr unsigned char kFadePlayer0[] = {
    0xc5, 0xe2, 0x5c, 0xc8,
    0xc5, 0xf2, 0x59, 0x8b, 0xa4, 0x01, 0x00, 0x00,
    0xc5, 0xea, 0x59, 0xc0,
    0xc5, 0xfa, 0x58, 0xc9,
    0xc5, 0xfa, 0x10, 0x05, 0x90, 0xcd, 0xdc, 0x00,
};

constexpr unsigned char kFadePlayer1[] = {
    0xc5, 0xe2, 0x5c, 0xc8,
    0xc5, 0xf2, 0x59, 0x8b, 0xa8, 0x01, 0x00, 0x00,
    0xc5, 0xea, 0x59, 0xc0,
    0xc5, 0xfa, 0x58, 0xc9,
    0xc5, 0xfa, 0x10, 0x05, 0xd9, 0xcc, 0xdc, 0x00,
};

template <size_t FieldOffset>
__attribute__((sysv_abi)) void fade_blend_cb(CpuContext *ctx) {
    const auto *obj = reinterpret_cast<const unsigned char *>(ctx->rbx);
    float current = 0.0f;
    if (obj) std::memcpy(&current, obj + FieldOffset, sizeof(current));
    const float k = ctx->xmm[0][0];
    const float rest = ctx->xmm[1][0];
    const float target = ctx->xmm[2][0];
    ctx->xmm[1][0] = blend_fade_step(k, rest, target, current);
}

}  // namespace

bool install_sudden_death_fade(unsigned char *image, uint64_t size) {
    const uint64_t p0 = find_unique(image, size, kFadePlayer0, sizeof(kFadePlayer0));
    const uint64_t p1 = find_unique(image, size, kFadePlayer1, sizeof(kFadePlayer1));
    if (p0 == kNotFound || p1 == kNotFound) return false;

    unsigned char *stub = stub_page_near(image, size);
    if (!stub) return false;

    StubBuilder sb(stub);
    unsigned char *s0 = sb.cursor();
    sb.emit_context_call(&fade_blend_cb<0x1a4>);
    sb.jmp_rel32(image + p0 + 20);

    unsigned char *s1 = sb.cursor();
    sb.emit_context_call(&fade_blend_cb<0x1a8>);
    sb.jmp_rel32(image + p1 + 20);

    if (!sb.ok() || !finish_stub(stub)) return false;
    if (!jump_to(image, p0 + 4, 16, s0) || !jump_to(image, p1 + 4, 16, s1)) return false;

    std::printf("Uncharted 3: online fade uses single-rounding FMA (%#llx, %#llx)\n",
                static_cast<unsigned long long>(p0 + 4), static_cast<unsigned long long>(p1 + 4));
    std::fflush(stdout);
    return true;
}

}  // namespace u3fix
