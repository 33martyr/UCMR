// Uncharted 3 1.02: sanitize NaN or unnormalized Havok joint transforms before hkQsTransform::isOk.
//
// PS4 1.02 runs hkQsTransform::isOk assertions in MapToRagdoll (absent on PS3) that trap with
// int 0x41 on a single NaN position/scale or slightly unnormalized quaternion (e.g. Airport IGC).
// At isOk entry, replace NaN positions with the thread's last finite position, NaN scales with 1,
// and renormalize (or reset to identity) bad quaternions. GOW3_U3_JOINT_GUARD=0 disables this fix.
#include "u3fix.h"
#include "u3fix_hook.h"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace u3fix {

namespace {

// hkQsTransform::isOk prologue (0x112770): push rbp; mov rbp,rsp; push r14; push rbx; vxorps xmm0; vmovaps xmm1,[rdi]
constexpr unsigned char kSite[] = {
    0x55, 0x48, 0x89, 0xe5, 0x41, 0x56, 0x53, 0xc5, 0xf8, 0x57, 0xc0, 0xc5, 0xf8, 0x28, 0x0f, 0xc5};
constexpr unsigned kReplaced = 6;

std::atomic<uint64_t> g_repaired{0};

__attribute__((sysv_abi)) void sanitize_joint(float *t) {
    if (!t) return;
    thread_local float last_good[3] = {0.0f, 0.0f, 0.0f};
    const bool pos_bad = std::isnan(t[0]) || std::isnan(t[1]) || std::isnan(t[2]);
    const bool scale_bad = std::isnan(t[8]) || std::isnan(t[9]) || std::isnan(t[10]);
    const bool q_bad = std::isnan(t[4]) || std::isnan(t[5]) || std::isnan(t[6]) || std::isnan(t[7]);
    const float len2 = q_bad ? 0.0f : t[4] * t[4] + t[5] * t[5] + t[6] * t[6] + t[7] * t[7];
    const float off = std::fabs(len2 - 1.0f);
    if (!pos_bad) {
        last_good[0] = t[0];
        last_good[1] = t[1];
        last_good[2] = t[2];
    }
    if (!pos_bad && !scale_bad && !q_bad && off < 0.001f) return;

    g_repaired.fetch_add(1, std::memory_order_relaxed);
    if (pos_bad) {
        t[0] = last_good[0];
        t[1] = last_good[1];
        t[2] = last_good[2];
    }
    if (scale_bad) {
        t[8] = t[9] = t[10] = 1.0f;
    }
    if (q_bad || len2 < 1e-6f || len2 > 1e12f) {
        t[4] = t[5] = t[6] = 0.0f;
        t[7] = 1.0f;
    } else if (off >= 0.001f) {
        const float inv = 1.0f / std::sqrt(len2);
        t[4] *= inv;
        t[5] *= inv;
        t[6] *= inv;
        t[7] *= inv;
    }
}

}  // namespace

bool install_joint_transform_guard(unsigned char *image, uint64_t size) {
    const char *env = std::getenv("GOW3_U3_JOINT_GUARD");
    if (env && env[0] == '0') return false;
    const uint64_t at = find_unique(image, size, kSite, sizeof(kSite));
    if (at == kNotFound) return false;

    unsigned char *stub = stub_page_near(image, size);
    if (!stub) return false;

    // Entry rsp is 8 mod 16: 6 pushes + sub rsp,8 aligns rsp to 16 before call.
    static constexpr unsigned char kSave[] = {
        0x57, 0x56, 0x52, 0x51, 0x41, 0x50, 0x41, 0x51,   // push rdi, rsi, rdx, rcx, r8, r9
        0x48, 0x83, 0xec, 0x08};                          // sub rsp, 8
    static constexpr unsigned char kCall[] = {
        0xff, 0x15, 0x02, 0x00, 0x00, 0x00, 0xeb, 0x08};  // call [rip+2]; jmp +8
    static constexpr unsigned char kRestore[] = {
        0x48, 0x83, 0xc4, 0x08,                           // add rsp, 8
        0x41, 0x59, 0x41, 0x58, 0x59, 0x5a, 0x5e, 0x5f};  // pop r9, r8, rcx, rdx, rsi, rdi
    static constexpr unsigned char kJmp[] = {0xff, 0x25, 0x00, 0x00, 0x00, 0x00};

    unsigned n = 0;
    std::memcpy(stub + n, kSave, sizeof(kSave));
    n += sizeof(kSave);
    std::memcpy(stub + n, kCall, sizeof(kCall));
    n += sizeof(kCall);
    const uint64_t fn = reinterpret_cast<uint64_t>(&sanitize_joint);
    std::memcpy(stub + n, &fn, 8);
    n += 8;
    std::memcpy(stub + n, kRestore, sizeof(kRestore));
    n += sizeof(kRestore);
    std::memcpy(stub + n, kSite, kReplaced);
    n += kReplaced;
    std::memcpy(stub + n, kJmp, sizeof(kJmp));
    n += sizeof(kJmp);
    const uint64_t resume = reinterpret_cast<uint64_t>(image + at + kReplaced);
    std::memcpy(stub + n, &resume, 8);

    if (!finish_stub(stub) || !jump_to(image, at, kReplaced, stub)) return false;
    std::printf("Uncharted 3: hkQsTransform::isOk sanitizes invalid joint transforms (%#llx, "
                "GOW3_U3_JOINT_GUARD=0: off)\n",
                static_cast<unsigned long long>(at));
    std::fflush(stdout);
    return true;
}

}  // namespace u3fix
