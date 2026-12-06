// Uncharted 3 1.02, 6 Dec 2026: the net spider manager fills its flocking job data like the base class.
//
// The spider manager's init allocates a settings block (+0x328) and one block per spider group (+0x330 + 8 i). The base
// class's init also writes, per group, the pair {group, settings} at +0x340 + 0x10 i: the flocking update hands that
// pair to its job as the job's data. The net class's init (used in multiplayer, "Creepy Crawlers") creates the
// settings and the groups but no pairs, so the job read null pointers and the game crashed when the spiders came. When
// the net class's init has made its groups it now fills the same pairs, one per group made; the group list ends where
// the pairs begin, so at most two groups have room. Nothing is written when no group was made.
//
// The init's last instructions (the loop's compare and the epilogue) are found by their bytes, and the function's first
// bytes and its group size are checked too. The stub calls the fill with the manager (r15) and the number of groups made
// (ebx), keeps rax, then runs the epilogue it replaced. UNCHARTED_U3_SPIDER_PAIRS=0 leaves it alone.
#include "u3fix.h"
#include "u3fix_hook.h"

#include <cstdio>
#include <cstring>

namespace u3fix {

namespace {

// cmp ebx,eax; jl loop; add rsp,8; pop rbx; pop r14; pop r15; pop rbp; ret
constexpr unsigned char kSite[] = {0x39, 0xc3, 0x7c, 0x85, 0x48, 0x83, 0xc4, 0x08,
                                   0x5b, 0x41, 0x5e, 0x41, 0x5f, 0x5d, 0xc3};
constexpr unsigned kEpilogue = 4;
constexpr unsigned kEpilogueLength = 11;
// the function's first 16 bytes: push rbp; mov rbp,rsp; push r15; push r14; push rbx; push rax; mov r15,rdi; ...
constexpr unsigned char kEntry[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56,
                                    0x53, 0x50, 0x49, 0x89, 0xff, 0x65, 0x48, 0x8b};
constexpr uint64_t kEntryBack = 0x137;
constexpr unsigned char kGroupSize[] = {0xbe, 0x90, 0xb8, 0x00, 0x00};   // mov esi,0xb890
constexpr uint64_t kGroupSizeBack = 0x3e;

constexpr unsigned kSettings = 0x328, kGroups = 0x330, kPairs = 0x340, kMaxGroups = 2;

__attribute__((sysv_abi)) void spider_init_done(unsigned char *self, int32_t groups) { fill_spider_pairs(self, groups); }

}  // namespace

void fill_spider_pairs(unsigned char *self, int32_t groups) {
    for (int32_t i = 0; i < groups && i < static_cast<int32_t>(kMaxGroups); i++) {
        std::memcpy(self + kPairs + 0x10 * i, self + kGroups + 8 * i, 8);
        std::memcpy(self + kPairs + 0x10 * i + 8, self + kSettings, 8);
    }
}

bool install_spider_pairs(unsigned char *image, uint64_t size) {
    const uint64_t at = find_unique(image, size, kSite, sizeof kSite);
    if (at == kNotFound) return false;
    if (at < kEntryBack || std::memcmp(image + at - kEntryBack, kEntry, sizeof kEntry) != 0 ||
        std::memcmp(image + at - kGroupSizeBack, kGroupSize, sizeof kGroupSize) != 0) {
        bytes_differ("net spider pairs");
        return false;
    }
    if (switched_off("UNCHARTED_U3_SPIDER_PAIRS")) return false;
    // mov rdi,r15; mov esi,ebx; then the epilogue (it returns, so the stub's jump back is never reached)
    const unsigned char *stub =
        call_stub(image, size, {0x4c, 0x89, 0xff, 0x89, 0xde}, reinterpret_cast<uint64_t>(&spider_init_done),
                  image + at + kEpilogue, kEpilogueLength, at + kEpilogue + kEpilogueLength);
    if (!stub || !jump_to(image, at + kEpilogue, kEpilogueLength, stub)) return false;
    std::printf("Uncharted 3: the net spider manager fills its flocking job data like the base class (%#llx)\n",
                static_cast<unsigned long long>(at + kEpilogue));
    std::fflush(stdout);
    return true;
}

}  // namespace u3fix
