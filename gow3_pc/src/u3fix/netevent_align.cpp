// Uncharted 3 1.02, 6 Dec 2026: five net events written with aligned vector stores are allocated 16-byte aligned.
//
// Net events come from the game's net message allocator (size, heap tag, alignment). Five event allocations (event
// 0x6f at three places, 0x7c and 0x7d) ask for 8-byte alignment, but the code that fills them writes 16-byte vector
// fields with aligned stores, which fault on a block that is 8 bytes off a 16-byte boundary. Whether the pool hands out
// such a block depends on its state, so the crash comes and goes in long sessions. Their sibling events of the same
// layout already ask for 16; these five now do too (one immediate byte each). The wire format is not touched. Each
// place is found by its bytes (mov edi,size; mov edx,8; call) and its call must reach the allocator, checked by the
// allocator's first bytes. All five or none change. UNCHARTED_U3_NETEVENT_ALIGN=0 leaves them alone.
#include "u3fix.h"
#include "u3fix_hook.h"

#include <cstdio>
#include <cstring>

namespace u3fix {

namespace {

constexpr unsigned kSites = 5;
constexpr unsigned kLength = 15;
// mov edi,size; mov edx,8; call the allocator
constexpr unsigned char kSite[kSites][kLength] = {
    {0xbf, 0x90, 0x00, 0x00, 0x00, 0xba, 0x08, 0x00, 0x00, 0x00, 0xe8, 0x1d, 0x04, 0x6e, 0x00},   // event 0x6f
    {0xbf, 0x90, 0x00, 0x00, 0x00, 0xba, 0x08, 0x00, 0x00, 0x00, 0xe8, 0xb2, 0xe7, 0x6d, 0x00},   // event 0x6f
    {0xbf, 0x90, 0x00, 0x00, 0x00, 0xba, 0x08, 0x00, 0x00, 0x00, 0xe8, 0xd7, 0x90, 0x6d, 0x00},   // event 0x6f
    {0xbf, 0x00, 0x01, 0x00, 0x00, 0xba, 0x08, 0x00, 0x00, 0x00, 0xe8, 0x02, 0x8d, 0x6d, 0x00},   // event 0x7c
    {0xbf, 0xc0, 0x00, 0x00, 0x00, 0xba, 0x08, 0x00, 0x00, 0x00, 0xe8, 0x24, 0x8c, 0x6d, 0x00},   // event 0x7d
};
constexpr unsigned kAlignment = 6;   // the low byte of mov edx's immediate
// the allocator's first instructions: push rbp; mov rbp,rsp; push r15..rbx; push rax; mov r14d,edx (the alignment)
constexpr unsigned char kAllocator[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41,
                                        0x55, 0x41, 0x54, 0x53, 0x50, 0x41, 0x89, 0xd6};

}  // namespace

bool install_netevent_align(unsigned char *image, uint64_t size) {
    uint64_t at[kSites];
    unsigned found = 0;
    bool ok = true;
    for (unsigned i = 0; i < kSites; i++) {
        at[i] = find_unique(image, size, kSite[i], kLength);
        if (at[i] == kNotFound) {
            ok = false;
            continue;
        }
        found++;
        int32_t rel;
        std::memcpy(&rel, image + at[i] + 11, 4);
        const int64_t target = static_cast<int64_t>(at[i] + kLength) + rel;
        if (target < 0 || static_cast<uint64_t>(target) + sizeof kAllocator > size ||
            std::memcmp(image + target, kAllocator, sizeof kAllocator) != 0)
            ok = false;
    }
    if (!found) return false;
    if (!ok) {
        bytes_differ("net event alignment");
        return false;
    }
    if (switched_off("UNCHARTED_U3_NETEVENT_ALIGN")) return false;
    for (unsigned i = 0; i < kSites; i++) image[at[i] + kAlignment] = 0x10;
    std::printf("Uncharted 3: five net events are allocated 16-byte aligned for their vector fields (%#llx %#llx %#llx "
                "%#llx %#llx)\n",
                static_cast<unsigned long long>(at[0] + 5), static_cast<unsigned long long>(at[1] + 5),
                static_cast<unsigned long long>(at[2] + 5), static_cast<unsigned long long>(at[3] + 5),
                static_cast<unsigned long long>(at[4] + 5));
    std::fflush(stdout);
    return true;
}

}  // namespace u3fix
