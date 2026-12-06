// Uncharted 3 1.02: scale aim-assist target tracking over a 30 FPS horizon (max(dt, 1/30 s)).
//
// Aim-assist tracking projects target and camera motion over one frame (dt) and adds the resulting
// screen-space delta to a per-second turn rate. Above 30 FPS that delta shrinks proportionally
// (half at 60 FPS, a quarter at 120 FPS). Measuring the step over h = max(dt, 1/30 s) keeps tracking
// consistent across frame rates while leaving 30 FPS and below unchanged.
// GOW3_U3_AIM_ASSIST_FPS=0 disables this fix.
#include "u3fix.h"
#include "u3fix_hook.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace u3fix {

namespace {

// vbroadcastss xmm1,[rax+0x14]; vmulps xmm1,xmm1,[rbx+0x2f0]; vaddps xmm1,xmm0,xmm1;
// mov r15,r14; vmovaps xmm2,[r15+0x40]; vsubps xmm3,xmm2,[r15+0x70]; vaddps xmm3,xmm2,xmm3
constexpr unsigned char kSite[37] = {
    0xc4, 0xe2, 0x79, 0x18, 0x48, 0x14,
    0xc5, 0xf0, 0x59, 0x8b, 0xf0, 0x02, 0x00, 0x00,
    0xc5, 0xf8, 0x58, 0xc9,
    0x4d, 0x89, 0xf7,
    0xc4, 0xc1, 0x78, 0x28, 0x57, 0x40,
    0xc4, 0xc1, 0x68, 0x5c, 0x5f, 0x70,
    0xc5, 0xe8, 0x58, 0xdb};

constexpr unsigned char kHead[] = {
    0xc5, 0xfa, 0x10, 0x58, 0x14,   // vmovss xmm3,[rax+0x14] (dt)
    0xc5, 0xe8, 0x57, 0xd2,         // vxorps xmm2,xmm2,xmm2
    0xc5, 0xf8, 0x2e, 0xda,         // vucomiss xmm3,xmm2
    0x76, 0x00};                    // jbe fallback (dt <= 0 or NaN)

constexpr unsigned char kScaled[] = {
    0xb8, 0x89, 0x88, 0x08, 0x3d,                   // mov eax, 0x3d088889 (1/30 s)
    0xc5, 0xf9, 0x6e, 0xe0,                         // vmovd xmm4, eax
    0xc5, 0xe2, 0x5f, 0xcc,                         // vmaxss xmm1, xmm3, xmm4 (h = max(dt, 1/30))
    0xc5, 0xf2, 0x5e, 0xe3,                         // vdivss xmm4, xmm1, xmm3 (k = h / dt)
    0xc5, 0xf0, 0xc6, 0xc9, 0x00,                   // vshufps xmm1, xmm1, xmm1, 0
    0xc5, 0xd8, 0xc6, 0xe4, 0x00,                   // vshufps xmm4, xmm4, xmm4, 0
    0xc5, 0xf0, 0x59, 0x8b, 0xf0, 0x02, 0x00, 0x00, // vmulps xmm1, xmm1, [rbx+0x2f0]
    0xc5, 0xf8, 0x58, 0xc9,                         // vaddps xmm1, xmm0, xmm1
    0x4d, 0x89, 0xf7,                               // mov r15, r14
    0xc4, 0xc1, 0x78, 0x28, 0x57, 0x40,             // vmovaps xmm2, [r15+0x40]
    0xc4, 0xc1, 0x68, 0x5c, 0x5f, 0x70,             // vsubps xmm3, xmm2, [r15+0x70]
    0xc5, 0xe0, 0x59, 0xdc,                         // vmulps xmm3, xmm3, xmm4
    0xc5, 0xe8, 0x58, 0xdb};                        // vaddps xmm3, xmm2, xmm3

void emit_jmp_abs(unsigned char *p, unsigned &n, uint64_t dst) {
    const unsigned char op[] = {0xff, 0x25, 0x00, 0x00, 0x00, 0x00};
    std::memcpy(p + n, op, sizeof(op));
    n += sizeof(op);
    std::memcpy(p + n, &dst, 8);
    n += 8;
}

}  // namespace

bool install_aim_assist_fps(unsigned char *image, uint64_t size) {
    const char *env = std::getenv("GOW3_U3_AIM_ASSIST_FPS");
    if (env && env[0] == '0') return false;
    const uint64_t at = find_unique(image, size, kSite, sizeof(kSite));
    if (at == kNotFound) return false;
    unsigned char *stub = stub_page_near(image, size);
    if (!stub) return false;

    const uint64_t resume = reinterpret_cast<uint64_t>(image + at + sizeof(kSite));
    unsigned n = 0;
    std::memcpy(stub + n, kHead, sizeof(kHead));
    n += sizeof(kHead);
    const unsigned jbe_patch = n - 1;
    std::memcpy(stub + n, kScaled, sizeof(kScaled));
    n += sizeof(kScaled);
    emit_jmp_abs(stub, n, resume);
    stub[jbe_patch] = static_cast<unsigned char>(n - (jbe_patch + 1));
    std::memcpy(stub + n, kSite, sizeof(kSite));
    n += sizeof(kSite);
    emit_jmp_abs(stub, n, resume);

    if (!finish_stub(stub) || !jump_to(image, at, sizeof(kSite), stub)) return false;
    std::printf("Uncharted 3: aim-assist target tracking uses a 30 FPS step horizon (%#llx, "
                "GOW3_U3_AIM_ASSIST_FPS=0: off)\n",
                static_cast<unsigned long long>(at));
    std::fflush(stdout);
    return true;
}

}  // namespace u3fix
