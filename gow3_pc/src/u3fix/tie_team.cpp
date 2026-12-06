// Uncharted 3 1.02, 6 Dec 2026: a tied team round reads team -1 with its sign kept instead of crashing.
//
// A round-end function of the team modes keeps the winning team's index in r13d. With no winner given it picks the team
// with the higher score; on a tie the index stays -1. One use of the index guards it and sign-extends it before the
// 0x130-byte team stride; a later use (reading a 16-bit team field of the score manager) zero-extends it instead, so -1
// becomes an offset about 0x130 * 4 GiB past the score manager and the game faults when a round ends tied. That move
// now sign-extends too, the same three-byte instruction the function uses for its first use: a tied round reads the
// neighbouring 0x130-byte entry inside the same global (as PS3's 32-bit pointers do) and goes on to the code every
// index other than 0 and 1 takes. Team modes only, so net games only. Found by its bytes.
// UNCHARTED_U3_TIE_TEAM=0 leaves them alone.
#include "u3fix.h"
#include "u3fix_hook.h"

#include <cstdio>
#include <cstring>

namespace u3fix {

namespace {

// mov eax,r13d; imul rax,rax,0x130; movsx eax,word [rbx+rax+0x5c1a]
constexpr unsigned char kSite[] = {0x44, 0x89, 0xe8, 0x48, 0x69, 0xc0, 0x30, 0x01, 0x00, 0x00,
                                   0x0f, 0xbf, 0x84, 0x03, 0x1a, 0x5c, 0x00, 0x00};
constexpr unsigned char kSignExtend[] = {0x49, 0x63, 0xc5};   // movsxd rax,r13d

}  // namespace

bool install_tie_team(unsigned char *image, uint64_t size) {
    const uint64_t at = find_unique(image, size, kSite, sizeof kSite);
    if (at == kNotFound) return false;
    if (switched_off("UNCHARTED_U3_TIE_TEAM")) return false;
    std::memcpy(image + at, kSignExtend, sizeof kSignExtend);
    std::printf("Uncharted 3: a tied team round reads team -1 like PS3 instead of crashing (%#llx)\n",
                static_cast<unsigned long long>(at));
    std::fflush(stdout);
    return true;
}

}  // namespace u3fix
