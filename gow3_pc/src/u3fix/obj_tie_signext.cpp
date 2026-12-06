// obj_tie_signext.cpp: sign-extend the winning team index (-1 on a Team Objective tie) before indexing.
#include "u3fix_hook.h"

#include <cstdio>

namespace u3fix {

namespace {

// Zero-extending r13d (-1 -> 0xffffffff) before imul rax, rax, 0x130 faults on a tied Team Objective.
constexpr unsigned char kTeamIndexLoad[] = {
    0x44, 0x89, 0xe8,                          // mov eax, r13d
    0x48, 0x69, 0xc0, 0x30, 0x01, 0x00, 0x00,  // imul rax, rax, 0x130
    0x0f, 0xbf, 0x84, 0x03, 0x1a, 0x5c,        // movsx eax, word ptr [rbx + rax + 0x5c1a]
};

}  // namespace

bool install_obj_tie_signext(unsigned char *image, uint64_t size) {
    const uint64_t at = find_unique(image, size, kTeamIndexLoad, sizeof(kTeamIndexLoad));
    if (at == kNotFound) return false;

    // Replace `mov eax, r13d` (44 89 e8) with `movsxd rax, r13d` (49 63 c5).
    image[at + 0] = 0x49;
    image[at + 1] = 0x63;
    image[at + 2] = 0xc5;

    std::printf("Uncharted 3: sign-extended tied Team Objective winner index (%#llx)\n",
                static_cast<unsigned long long>(at));
    std::fflush(stdout);
    return true;
}

}  // namespace u3fix
