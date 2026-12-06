// joint_transform_guard.cpp: sanitize non-finite or denormalized joint transforms before hkQsTransform::isOk.
#include "code_emit.h"
#include "u3fix_hook.h"

#include <cmath>
#include <cstdio>

namespace u3fix {

bool sanitize_joint_transform(float *t, float last_valid_pos[3], bool *has_last_pos) {
    if (!t) return false;

    // Layout: translation [0..3], quaternion [4..7], scale [8..11].
    const bool pos_ok = std::isfinite(t[0]) && std::isfinite(t[1]) && std::isfinite(t[2]);
    const bool quat_finite =
        std::isfinite(t[4]) && std::isfinite(t[5]) && std::isfinite(t[6]) && std::isfinite(t[7]);
    const bool scale_ok = std::isfinite(t[8]) && std::isfinite(t[9]) && std::isfinite(t[10]);

    const float qlen2 =
        quat_finite ? (t[4] * t[4] + t[5] * t[5] + t[6] * t[6] + t[7] * t[7]) : 0.0f;
    const bool quat_unit = quat_finite && std::fabs(qlen2 - 1.0f) <= 1e-3f;

    if (pos_ok && quat_unit && scale_ok) {
        if (last_valid_pos && has_last_pos) {
            last_valid_pos[0] = t[0];
            last_valid_pos[1] = t[1];
            last_valid_pos[2] = t[2];
            *has_last_pos = true;
        }
        return false;
    }

    if (!pos_ok) {
        if (last_valid_pos && has_last_pos && *has_last_pos) {
            t[0] = last_valid_pos[0];
            t[1] = last_valid_pos[1];
            t[2] = last_valid_pos[2];
        } else {
            t[0] = 0.0f;
            t[1] = 0.0f;
            t[2] = 0.0f;
        }
    }
    if (!std::isfinite(t[3])) t[3] = 0.0f;

    if (!quat_unit) {
        if (quat_finite && qlen2 > 1e-12f && std::isfinite(qlen2)) {
            const float inv = 1.0f / std::sqrt(qlen2);
            t[4] *= inv;
            t[5] *= inv;
            t[6] *= inv;
            t[7] *= inv;
        } else {
            t[4] = 0.0f;
            t[5] = 0.0f;
            t[6] = 0.0f;
            t[7] = 1.0f;
        }
    }

    if (!scale_ok) {
        t[8] = 1.0f;
        t[9] = 1.0f;
        t[10] = 1.0f;
    }
    if (!std::isfinite(t[11])) t[11] = 0.0f;
    return true;
}

namespace {

// hkQsTransform::isOk prologue (first 6 bytes: push rbp; mov rbp, rsp; push r14).
constexpr unsigned char kIsOkPrologue[] = {
    0x55, 0x48, 0x89, 0xe5, 0x41, 0x56, 0x53,
    0xc5, 0xf8, 0x57, 0xc0,        // vxorps xmm0, xmm0, xmm0
    0xc5, 0xf8, 0x28, 0x0f, 0xc5,  // vmovaps xmm1, [rdi] ...
};

__attribute__((sysv_abi)) void sanitize_joint_entry(float *t) {
    thread_local float last_pos[3] = {0.0f, 0.0f, 0.0f};
    thread_local bool has_last = false;
    sanitize_joint_transform(t, last_pos, &has_last);
}

}  // namespace

bool install_joint_transform_guard(unsigned char *image, uint64_t size) {
    const uint64_t at = find_unique(image, size, kIsOkPrologue, sizeof(kIsOkPrologue));
    if (at == kNotFound) return false;

    unsigned char *stub = stub_page_near(image, size);
    if (!stub) return false;

    // At SysV function entry, rsp % 16 == 8 and rdi holds `this`. Pushing rdi aligns rsp to 16.
    StubBuilder sb(stub);
    sb.push(Reg::Rdi);
    sb.mov_ri64(Reg::Rax, reinterpret_cast<uint64_t>(&sanitize_joint_entry));
    sb.call_reg(Reg::Rax);
    sb.pop(Reg::Rdi);
    sb.emit_bytes(image + at, 6);
    sb.jmp_rel32(image + at + 6);

    if (!sb.ok() || !finish_stub(stub) || !jump_to(image, at, 6, stub)) return false;

    std::printf("Uncharted 3: hkQsTransform::isOk sanitizes invalid joint transforms (%#llx)\n",
                static_cast<unsigned long long>(at));
    std::fflush(stdout);
    return true;
}

}  // namespace u3fix
