// weapon_ik_finite.cpp: skip SolveWeaponIk cleanly when the game detects a non-finite final locator.
#include "u3fix_hook.h"

#include <cstdio>
#include <cstring>

namespace u3fix {

namespace {

// Taken only when the preceding finite check fails on finalLocator; PS4 traps after logging.
constexpr unsigned char kNonFiniteBranch[] = {
    0x48, 0x8b, 0x05, 0x81, 0x03, 0xc1, 0x00,  // mov rax, [rip + ...]
    0x48, 0x85, 0xc0,                          // test rax, rax
    0x74, 0x4b,                                // jz +0x4b
    0x48, 0x8d, 0x3d, 0x8b, 0xb2, 0x4b,        // lea rdi, [rip + ...]
};

constexpr uint64_t kEpilogueDelta = 0x13f3;
constexpr unsigned char kEpilogueCheck[] = {
    0x48, 0x8d, 0x05, 0xfe, 0x38, 0x70, 0x00,  // lea rax, [rip + ...]
    0x48, 0x8b, 0x00,                          // mov rax, [rax]
    0x48, 0x3b, 0x45, 0xd0,                    // cmp rax, [rbp - 0x30]
    0x75, 0x12,                                // jne __stack_chk_fail
};

}  // namespace

bool install_weapon_ik_finite(unsigned char *image, uint64_t size) {
    const uint64_t at = find_unique(image, size, kNonFiniteBranch, sizeof(kNonFiniteBranch));
    if (at == kNotFound || at + kEpilogueDelta + sizeof(kEpilogueCheck) > size) return false;
    if (std::memcmp(image + at + kEpilogueDelta, kEpilogueCheck, sizeof(kEpilogueCheck)) != 0) return false;

    if (!jump_to(image, at, 5, image + at + kEpilogueDelta)) return false;
    std::printf("Uncharted 3: SolveWeaponIk skips non-finite locator cleanly (%#llx -> %#llx)\n",
                static_cast<unsigned long long>(at),
                static_cast<unsigned long long>(at + kEpilogueDelta));
    std::fflush(stdout);
    return true;
}

}  // namespace u3fix
