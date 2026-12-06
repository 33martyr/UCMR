// Uncharted 3 1.02, 6 Dec 2026: weapon IK is skipped for a frame whose final locator is not finite.
//
// The weapon IK solver checks the translation of its final locator for NaN or infinity and, when one is found, enters
// an assertion block that ends in the assertion trap. The runtime steps over that trap (probe.cpp, host_linux.cpp), so
// the solver went on with the bad locator and could write non-finite weapon arm and hand joints (co-op Airport and
// Yemen). The assertion block now jumps to the solver's normal exit, the one it takes for a blend weight of 0: the
// joints are left as they are for that frame. Frames with a finite locator run exactly as before, campaign included.
// The skips are counted: the first one prints a line, then a count at most once a minute while they go on (to find what
// produces the bad locator, such as a remote character's network pose).
//
// Found by its bytes (the branch around the block and the block's first instructions); the exit is checked by its bytes
// too. UNCHARTED_U3_WEAPON_IK_GUARD=0 leaves the block alone (the runtime then steps over the assertion as before).
#include "u3fix.h"
#include "u3fix_hook.h"

#include <cstdio>
#include <cstring>

namespace u3fix {

namespace {

// je over the block (all lanes finite); mov rax,[rip+..] (the optional report); test rax,rax; je
constexpr unsigned char kSite[] = {0x74, 0x59, 0x48, 0x8b, 0x05, 0x81, 0x03, 0xc1, 0x00, 0x48, 0x85, 0xc0, 0x74, 0x4b};
constexpr unsigned kBlock = 2;           // the block's first instruction
constexpr unsigned kReplaced = 7;        // mov rax,[rip+..]
// the exit: lea rax,[stack guard]; mov rax,[rax]; cmp rax,[rbp-0x30]; jne; add rsp,0x268; pop rbx, r12..r15, rbp; ret
constexpr unsigned char kExit[] = {0x48, 0x8d, 0x05, 0xfe, 0x38, 0x70, 0x00, 0x48, 0x8b, 0x00, 0x48, 0x3b,
                                   0x45, 0xd0, 0x75, 0x12, 0x48, 0x81, 0xc4, 0x68, 0x02, 0x00, 0x00, 0x5b,
                                   0x41, 0x5c, 0x41, 0x5d, 0x41, 0x5e, 0x41, 0x5f, 0x5d, 0xc3};
constexpr uint64_t kExitFromSite = 0x13f5;

EventCount g_skips;

__attribute__((sysv_abi)) void ik_skipped() {
    bool line_due = false;
    const uint64_t total = g_skips.add(&line_due);
    if (total == 1)
        std::printf("Uncharted 3: weapon IK skipped (non-finite locator)\n");
    else if (line_due)
        std::printf("Uncharted 3: weapon IK skips so far: %llu\n", static_cast<unsigned long long>(total));
    else
        return;
    std::fflush(stdout);
}

}  // namespace

uint64_t weapon_ik_skips() { return g_skips.total.load(std::memory_order_relaxed); }

bool install_weapon_ik_guard(unsigned char *image, uint64_t size) {
    const uint64_t at = find_unique(image, size, kSite, sizeof kSite);
    if (at == kNotFound) return false;
    if (at + kExitFromSite + sizeof kExit > size || std::memcmp(image + at + kExitFromSite, kExit, sizeof kExit) != 0) {
        bytes_differ("weapon IK guard");
        return false;
    }
    if (switched_off("UNCHARTED_U3_WEAPON_IK_GUARD")) return false;
    const unsigned char *stub =
        call_stub(image, size, {}, reinterpret_cast<uint64_t>(&ik_skipped), nullptr, 0, at + kExitFromSite);
    if (!stub || !jump_to(image, at + kBlock, kReplaced, stub)) return false;
    std::printf("Uncharted 3: weapon IK is skipped for a frame whose locator is not finite (%#llx -> %#llx)\n",
                static_cast<unsigned long long>(at + kBlock), static_cast<unsigned long long>(at + kExitFromSite));
    std::fflush(stdout);
    return true;
}

}  // namespace u3fix
