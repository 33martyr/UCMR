// Uncharted 3 1.02: sign-extend team index -1 when a Team Objective round ends with no winner.
//
// Ending a tied objective leaves team = -1 in r13d. PS4 1.02 zero-extended r13d via `mov eax, r13d`
// before multiplying by 0x130, adding 0x12ffffffed0 to the base pointer and faulting. Replacing the
// 3-byte `mov eax, r13d` with `movsxd rax, r13d` restores signed indexing as on PS3.
#include "u3fix.h"
#include "u3fix_hook.h"

#include <cstdio>

namespace u3fix {

namespace {

// mov eax,r13d; imul rax,rax,0x130; movsx eax,word ptr [rbx+rax+0x5c1a]
constexpr unsigned char kSite[] = {
    0x44, 0x89, 0xe8, 0x48, 0x69, 0xc0, 0x30, 0x01, 0x00, 0x00, 0x0f, 0xbf, 0x84, 0x03, 0x1a, 0x5c};

}  // namespace

bool install_obj_tie_signext(unsigned char *image, uint64_t size) {
    const uint64_t at = find_unique(image, size, kSite, sizeof(kSite));
    if (at == kNotFound) return false;
    // movsxd rax, r13d
    image[at + 0] = 0x49;
    image[at + 1] = 0x63;
    image[at + 2] = 0xc5;
    std::printf("Uncharted 3: Team Objective tie sign-extends team index -1 (%#llx)\n",
                static_cast<unsigned long long>(at));
    std::fflush(stdout);
    return true;
}

}  // namespace u3fix
