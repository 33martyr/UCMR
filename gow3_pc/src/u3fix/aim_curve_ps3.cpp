// Uncharted 3 1.02: restore PS3 controller aim-stick curve, axis lock, and per-weapon exponent.
//
// PS4 1.02 replaced the per-weapon aim node exponent ([rbx+0x13e4], e.g. 1.0 for rifles and 2.0
// for snipers) with a fixed 0.65 exponent, skipped the aim node's axis lock ([rbx+0x13f0..+0x1400]),
// and added a 0.05 radial dead zone before the curve. That made fine tracking stick deflections
// 1.3-1.9x faster on rifles and much faster on snipers than on PS3.
// GOW3_U3_AIM_CURVE=0 disables all three; GOW3_U3_AIM_DEADZONE=1 keeps the 0.05 radial dead zone.
#include "u3fix.h"
#include "u3fix_hook.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace u3fix {

namespace {

// 0x9291a7: start of 0.05 radial dead zone (first 5 bytes replaced)
constexpr unsigned char kZmSite[] = {
    0xc5, 0xfa, 0x10, 0x50, 0x18, 0xc5, 0xfa, 0x10, 0x40, 0x1c, 0xc5, 0xea, 0x59, 0xca, 0xc5, 0xfa};
constexpr uint64_t kZmBlockLen = 0xff;
constexpr unsigned char kZmEndCheck[] = {
    0xc5, 0xfa, 0x10, 0x40, 0x10, 0xc5, 0xfa, 0x10, 0x8b, 0xe8, 0x13, 0x00, 0x00};

// 0x929771: vmovss xmm2,[rip+disp32] (-1.0f) right after piecewise curve (first 8 bytes replaced)
constexpr unsigned char kLockSite[] = {
    0xc5, 0xfa, 0x10, 0x15, 0x8b, 0xc5, 0xb1, 0x00, 0xc5, 0xe0, 0x57, 0xdb, 0xc5, 0xf8, 0x2e, 0xd8};

// 0x9297a4 & 0x92980a: vmovss xmm1,[rip+disp32] (0.65f) before powf for X and Y (first 8 bytes replaced)
constexpr unsigned char kExpXSite[] = {
    0xc5, 0xfa, 0x10, 0x0d, 0x5c, 0xc5, 0xb1, 0x00, 0xe8, 0xcf, 0x31, 0xa7, 0x00, 0xc5, 0xfa, 0x10};
constexpr unsigned char kExpYSite[] = {
    0xc5, 0xfa, 0x10, 0x0d, 0xf6, 0xc4, 0xb1, 0x00, 0xe8, 0x69, 0x31, 0xa7, 0x00, 0xc5, 0xfa, 0x10};

bool check_rip_float(const unsigned char *image, uint64_t size, uint64_t at, float expected) {
    int32_t disp = 0;
    std::memcpy(&disp, image + at + 4, 4);
    const int64_t target = static_cast<int64_t>(at + 8) + disp;
    if (target < 0 || static_cast<uint64_t>(target) + 4 > size) return false;
    float value = 0.0f;
    std::memcpy(&value, image + target, 4);
    return value == expected;
}

void emit_jmp_abs(unsigned char *p, unsigned &n, uint64_t dst) {
    const unsigned char op[] = {0xff, 0x25, 0x00, 0x00, 0x00, 0x00};
    std::memcpy(p + n, op, sizeof(op));
    n += sizeof(op);
    std::memcpy(p + n, &dst, 8);
    n += 8;
}

// Raw stick bypass (xmm7 = x, xmm5 = y, xmm6 = 0)
constexpr unsigned char kZmStub[] = {
    0xc5, 0xfa, 0x10, 0x78, 0x18,   // vmovss xmm7,[rax+0x18]
    0xc5, 0xfa, 0x10, 0x68, 0x1c,   // vmovss xmm5,[rax+0x1c]
    0xc5, 0xc8, 0x57, 0xf6};        // vxorps xmm6,xmm6,xmm6

// Axis lock matching PS3 node thresholds (+0x13f0 flag, +0x13f4..+0x1400 bounds), then xmm2 = -1.0f
constexpr unsigned char kLockStub[] = {
    0x83, 0xbb, 0xf0, 0x13, 0x00, 0x00, 0x00,       // cmp dword [rbx+0x13f0], 0
    0x74, 0x4d,                                     // je done
    0xb8, 0xff, 0xff, 0xff, 0x7f,                   // mov eax, 0x7fffffff
    0xc5, 0xf9, 0x6e, 0xd8,                         // vmovd xmm3, eax
    0xc5, 0xf0, 0x54, 0xd3,                         // vandps xmm2, xmm1, xmm3 (|x|)
    0xc5, 0xfa, 0x10, 0x65, 0xc0,                   // vmovss xmm4, [rbp-0x40] (y)
    0xc5, 0xd8, 0x54, 0xe3,                         // vandps xmm4, xmm4, xmm3 (|y|)
    0xc5, 0xf8, 0x2e, 0x93, 0xf4, 0x13, 0x00, 0x00, // vucomiss xmm2, [rbx+0x13f4]
    0x76, 0x15,                                     // jbe check_y
    0xc5, 0xf8, 0x2e, 0xa3, 0xf8, 0x13, 0x00, 0x00, // vucomiss xmm4, [rbx+0x13f8]
    0x73, 0x0b,                                     // jae check_y
    0xc7, 0x45, 0xc0, 0x00, 0x00, 0x00, 0x00,       // mov dword [rbp-0x40], 0 (y = 0)
    0xc5, 0xd8, 0x57, 0xe4,                         // vxorps xmm4, xmm4, xmm4
    0xc5, 0xf8, 0x2e, 0xa3, 0x00, 0x14, 0x00, 0x00, // check_y: vucomiss xmm4, [rbx+0x1400]
    0x76, 0x0e,                                     // jbe done
    0xc5, 0xf8, 0x2e, 0x93, 0xfc, 0x13, 0x00, 0x00, // vucomiss xmm2, [rbx+0x13fc]
    0x73, 0x04,                                     // jae done
    0xc5, 0xf0, 0x57, 0xc9,                         // vxorps xmm1, xmm1, xmm1 (x = 0)
    0xb8, 0x00, 0x00, 0x80, 0xbf,                   // done: mov eax, 0xbf800000 (-1.0f)
    0xc5, 0xf9, 0x6e, 0xd0};                        // vmovd xmm2, eax

// Load node exponent [rbx+0x13e4], falling back to 0.65f if NaN or outside [0.1, 8.0]
constexpr unsigned char kExpStub[] = {
    0xc5, 0xfa, 0x10, 0x8b, 0xe4, 0x13, 0x00, 0x00, // vmovss xmm1, [rbx+0x13e4]
    0xb8, 0xcd, 0xcc, 0xcc, 0x3d,                   // mov eax, 0x3dcccccd (0.1f)
    0xc5, 0xf9, 0x6e, 0xd0,                         // vmovd xmm2, eax
    0xc5, 0xf8, 0x2e, 0xca,                         // vucomiss xmm1, xmm2
    0x72, 0x0f,                                     // jb fallback
    0xb8, 0x00, 0x00, 0x00, 0x41,                   // mov eax, 0x41000000 (8.0f)
    0xc5, 0xf9, 0x6e, 0xd0,                         // vmovd xmm2, eax
    0xc5, 0xf8, 0x2e, 0xd1,                         // vucomiss xmm2, xmm1
    0x73, 0x09,                                     // jae ok
    0xb8, 0x66, 0x66, 0x26, 0x3f,                   // fallback: mov eax, 0x3f266666 (0.65f)
    0xc5, 0xf9, 0x6e, 0xc8};                        // vmovd xmm1, eax

}  // namespace

bool install_aim_curve_ps3(unsigned char *image, uint64_t size) {
    const char *env = std::getenv("GOW3_U3_AIM_CURVE");
    if (env && env[0] == '0') return false;
    const char *dz_env = std::getenv("GOW3_U3_AIM_DEADZONE");
    const bool keep_deadzone = dz_env && dz_env[0] == '1';

    const uint64_t zm = find_unique(image, size, kZmSite, sizeof(kZmSite));
    const uint64_t lock = find_unique(image, size, kLockSite, sizeof(kLockSite));
    const uint64_t ex = find_unique(image, size, kExpXSite, sizeof(kExpXSite));
    const uint64_t ey = find_unique(image, size, kExpYSite, sizeof(kExpYSite));
    if (zm == kNotFound || lock == kNotFound || ex == kNotFound || ey == kNotFound) return false;
    if (zm + kZmBlockLen + sizeof(kZmEndCheck) > size ||
        std::memcmp(image + zm + kZmBlockLen, kZmEndCheck, sizeof(kZmEndCheck)) != 0) {
        return false;
    }
    if (!check_rip_float(image, size, lock, -1.0f) ||
        !check_rip_float(image, size, ex, 0.65f) ||
        !check_rip_float(image, size, ey, 0.65f)) {
        return false;
    }

    unsigned char *page = stub_page_near(image, size);
    if (!page) return false;

    unsigned char *s_zm = page + 0x000;
    unsigned char *s_lock = page + 0x100;
    unsigned char *s_ex = page + 0x200;
    unsigned char *s_ey = page + 0x300;

    unsigned n = 0;
    std::memcpy(s_zm, kZmStub, sizeof(kZmStub));
    n = sizeof(kZmStub);
    emit_jmp_abs(s_zm, n, reinterpret_cast<uint64_t>(image + zm + kZmBlockLen));

    n = sizeof(kLockStub);
    std::memcpy(s_lock, kLockStub, sizeof(kLockStub));
    emit_jmp_abs(s_lock, n, reinterpret_cast<uint64_t>(image + lock + 8));

    n = sizeof(kExpStub);
    std::memcpy(s_ex, kExpStub, sizeof(kExpStub));
    emit_jmp_abs(s_ex, n, reinterpret_cast<uint64_t>(image + ex + 8));

    n = sizeof(kExpStub);
    std::memcpy(s_ey, kExpStub, sizeof(kExpStub));
    emit_jmp_abs(s_ey, n, reinterpret_cast<uint64_t>(image + ey + 8));

    if (!finish_stub(page)) return false;
    if (!keep_deadzone && !jump_to(image, zm, 5, s_zm)) return false;
    if (!jump_to(image, lock, 8, s_lock) || !jump_to(image, ex, 8, s_ex) || !jump_to(image, ey, 8, s_ey)) {
        return false;
    }
    std::printf("Uncharted 3: aim stick uses PS3 node exponent and axis lock (%s; %#llx, "
                "GOW3_U3_AIM_CURVE=0: off)\n",
                keep_deadzone ? "0.05 dead zone kept" : "no 0.05 dead zone",
                static_cast<unsigned long long>(lock));
    std::fflush(stdout);
    return true;
}

}  // namespace u3fix
