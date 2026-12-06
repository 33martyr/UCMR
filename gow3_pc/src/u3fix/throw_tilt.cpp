// Uncharted 3 1.02: ignore the motion-sensor throw option when no controller tilt sensor is active.
//
// Imported PS3 profiles can have enable-six-axis-throw enabled. Without live controller gyro/gravity
// input, the game reads a fixed neutral tilt and caps the throw angle upward (+36 deg), turning
// idol and grenade throws into high short lobs. Both throw sites now take their option-off branch
// so throws fly along the camera aim trajectory. GOW3_U3_THROW_TILT=0 disables this fix.
#include "u3fix.h"
#include "u3fix_hook.h"

#include <cstdio>
#include <cstdlib>

namespace u3fix {

namespace {

// Idol throw: cmp dword ptr [rcx+rax*4+0x522c], 0; jz +0x1fa
constexpr unsigned char kIdolSite[] = {0x83, 0xbc, 0x81, 0x2c, 0x52, 0x00, 0x00,
                                       0x00, 0x0f, 0x84, 0xfa, 0x01, 0x00, 0x00};
// Grenade throw: cmp dword ptr [rcx+rax*4+0x522c], 0; jz +0x36; lea rbx,[rbx+0xf40]
constexpr unsigned char kGrenadeSite[] = {0x83, 0xbc, 0x81, 0x2c, 0x52, 0x00, 0x00, 0x00,
                                          0x74, 0x36, 0x48, 0x8d, 0xbb, 0x40, 0x0f, 0x00};

}  // namespace

bool install_throw_tilt_guard(unsigned char *image, uint64_t size) {
    const char *env = std::getenv("GOW3_U3_THROW_TILT");
    if (env && env[0] == '0') return false;
    const uint64_t idol = find_unique(image, size, kIdolSite, sizeof(kIdolSite));
    const uint64_t grenade = find_unique(image, size, kGrenadeSite, sizeof(kGrenadeSite));
    if (idol == kNotFound || grenade == kNotFound) return false;
    // Turn jz rel32 (0f 84 rel32) into nop; jmp rel32 (90 e9 rel32) targeting the exact same offset.
    image[idol + 8] = 0x90;
    image[idol + 9] = 0xe9;
    // Turn jz rel8 (74 36) into jmp rel8 (eb 36).
    image[grenade + 8] = 0xeb;
    std::printf("Uncharted 3: idol and grenade throws ignore motion-sensor tilt without a gyro "
                "(%#llx, %#llx; GOW3_U3_THROW_TILT=0: off)\n",
                static_cast<unsigned long long>(idol), static_cast<unsigned long long>(grenade));
    std::fflush(stdout);
    return true;
}

}  // namespace u3fix
