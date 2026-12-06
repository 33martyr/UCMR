// aim_assist_fps.cpp: keep aim-assist target and camera lead projection anchored to a 30 Hz horizon.
#include "code_emit.h"
#include "u3fix_hook.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace u3fix {

void project_aim_assist_30hz(float dt, const float target_pos[4], const float target_vel[4],
                             const float cam_pos[4], const float cam_prev[4],
                             float out_target_next[4], float out_cam_pos[4], float out_cam_next[4]) {
    constexpr float kHorizon30 = 1.0f / 30.0f;
    const bool valid_dt = std::isfinite(dt) && dt > 0.0f;
    const float horizon = valid_dt ? std::max(dt, kHorizon30) : dt;
    const float cam_scale = (valid_dt && dt > 1e-6f) ? (horizon / dt) : 1.0f;
    for (int i = 0; i < 4; ++i) {
        out_target_next[i] = target_pos[i] + target_vel[i] * horizon;
        out_cam_pos[i] = cam_pos[i];
        out_cam_next[i] = cam_pos[i] + (cam_pos[i] - cam_prev[i]) * cam_scale;
    }
}

namespace {

// 37-byte projection sequence in the aim-assist solver:
//   vbroadcastss xmm1, [rax + 0x14]
//   vmulps xmm1, xmm1, [rbx + 0x2f0]
//   vaddps xmm1, xmm0, xmm1
//   mov r15, r14
//   vmovaps xmm2, [r15 + 0x40]
//   vsubps xmm3, xmm2, [r15 + 0x70]
//   vaddps xmm3, xmm2, xmm3
constexpr unsigned char kProjectionBlock[] = {
    0xc4, 0xe2, 0x79, 0x18, 0x48, 0x14,
    0xc5, 0xf0, 0x59, 0x8b, 0xf0, 0x02, 0x00, 0x00,
    0xc5, 0xf8, 0x58, 0xc9,
    0x4d, 0x89, 0xf7,
    0xc4, 0xc1, 0x78, 0x28, 0x57, 0x40,
    0xc4, 0xc1, 0x68, 0x5c, 0x5f, 0x70,
    0xc5, 0xe8, 0x58, 0xdb,
};

__attribute__((sysv_abi)) void aim_assist_callback(CpuContext *ctx) {
    const auto *clock = reinterpret_cast<const unsigned char *>(ctx->rax);
    const auto *target = reinterpret_cast<const unsigned char *>(ctx->rbx);
    const auto *aim_obj = reinterpret_cast<const unsigned char *>(ctx->r14);
    ctx->r15 = ctx->r14;

    float dt = 0.0f;
    float vel[4] = {};
    float cam[4] = {};
    float cam_prev[4] = {};
    std::memcpy(&dt, clock + 0x14, sizeof(dt));
    std::memcpy(vel, target + 0x2f0, sizeof(vel));
    std::memcpy(cam, aim_obj + 0x40, sizeof(cam));
    std::memcpy(cam_prev, aim_obj + 0x70, sizeof(cam_prev));

    project_aim_assist_30hz(dt, ctx->xmm[0], vel, cam, cam_prev, ctx->xmm[1], ctx->xmm[2], ctx->xmm[3]);
}

}  // namespace

bool install_aim_assist_fps(unsigned char *image, uint64_t size) {
    if (const char *env = std::getenv("GOW3_U3_AIM_ASSIST_FPS"); env && env[0] == '0') return false;
    const uint64_t at = find_unique(image, size, kProjectionBlock, sizeof(kProjectionBlock));
    if (at == kNotFound) return false;

    unsigned char *stub = stub_page_near(image, size);
    if (!stub) return false;

    StubBuilder sb(stub);
    sb.emit_context_call(&aim_assist_callback);
    sb.jmp_rel32(image + at + sizeof(kProjectionBlock));

    if (!sb.ok() || !finish_stub(stub) ||
        !jump_to(image, at, static_cast<unsigned>(sizeof(kProjectionBlock)), stub)) {
        return false;
    }

    std::printf("Uncharted 3: aim-assist projection anchored to 30 Hz horizon (%#llx)\n",
                static_cast<unsigned long long>(at));
    std::fflush(stdout);
    return true;
}

}  // namespace u3fix
