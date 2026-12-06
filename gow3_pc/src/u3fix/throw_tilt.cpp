// throw_tilt.cpp: bypass Sixaxis motion-sensor throw pitch when no gyroscope is active.
#include "u3fix_hook.h"

#include <cstdio>
#include <cstdlib>

namespace u3fix {

namespace {

// Both idol and grenade throw pitch branches test the profile's motion-sensor throw option and
// skip the tilt computation on zero. With zeroed motion-sensor vectors on PC, taking the active
// branch forces throws to the upward pitch clamp instead of throwing forward.
constexpr unsigned char kIdolBranch[] = {
    0x83, 0xbc, 0x81, 0x2c, 0x52, 0x00, 0x00, 0x00,  // cmp dword ptr [rcx + rax*4 + 0x522c], 0
    0x0f, 0x84, 0xfa, 0x01, 0x00, 0x00,              // jz rel32
};

constexpr unsigned char kGrenadeBranch[] = {
    0x83, 0xbc, 0x81, 0x2c, 0x52, 0x00, 0x00, 0x00,  // cmp dword ptr [rcx + rax*4 + 0x522c], 0
    0x74, 0x36,                                      // jz rel8
    0x48, 0x8d, 0xbb, 0x40, 0x0f, 0x00,              // lea rdi, [rbx + 0xf40]
};

}  // namespace

bool install_throw_tilt(unsigned char *image, uint64_t size) {
    if (const char *env = std::getenv("GOW3_U3_THROW_TILT"); env && env[0] == '0') return false;
    const uint64_t idol = find_unique(image, size, kIdolBranch, sizeof(kIdolBranch));
    const uint64_t grenade = find_unique(image, size, kGrenadeBranch, sizeof(kGrenadeBranch));
    if (idol == kNotFound || grenade == kNotFound) return false;

    image[idol + 8] = 0x90;     // nop
    image[idol + 9] = 0xe9;     // jmp rel32 (preserves existing rel32 displacement)
    image[grenade + 8] = 0xeb;  // jmp rel8  (preserves existing rel8 displacement)

    std::printf("Uncharted 3: disabled motion-sensor throw tilt without gyro (idol %#llx, grenade %#llx)\n",
                static_cast<unsigned long long>(idol), static_cast<unsigned long long>(grenade));
    std::fflush(stdout);
    return true;
}

}  // namespace u3fix
