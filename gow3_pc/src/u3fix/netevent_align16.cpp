// Uncharted 3 1.02: request 16-byte alignment for NetEvents whose constructors use aligned vmovaps.
//
// Five allocation sites for NetEvents 0x6f, 0x7c, and 0x7d request 8-byte alignment from the
// network pool allocator, while their shared constructor initializes vector fields with vmovaps
// (which faults with #GP on 8-mod-16 addresses; PS3's stvx ignores the low 4 address bits).
// Raise the alignment immediate from 8 to 16 at all five sites.
#include "u3fix.h"
#include "u3fix_hook.h"

#include <cstdio>

namespace u3fix {

namespace {

// Each site starts with `mov edx, 8` (ba 08 00 00 00) followed by the unique call + store sequence.
constexpr unsigned char kSites[5][16] = {
    {0xba, 0x08, 0x00, 0x00, 0x00, 0xe8, 0xd7, 0x90, 0x6d, 0x00, 0x48, 0x89, 0xc3, 0xc6, 0x43, 0x09},
    {0xba, 0x08, 0x00, 0x00, 0x00, 0xe8, 0x1d, 0x04, 0x6e, 0x00, 0x48, 0x89, 0xc3, 0xc6, 0x43, 0x09},
    {0xba, 0x08, 0x00, 0x00, 0x00, 0xe8, 0xb2, 0xe7, 0x6d, 0x00, 0x48, 0x89, 0xc3, 0xc6, 0x43, 0x09},
    {0xba, 0x08, 0x00, 0x00, 0x00, 0xe8, 0x02, 0x8d, 0x6d, 0x00, 0x48, 0x89, 0xc3, 0xc6, 0x43, 0x09},
    {0xba, 0x08, 0x00, 0x00, 0x00, 0xe8, 0x24, 0x8c, 0x6d, 0x00, 0x48, 0x89, 0xc3, 0xc6, 0x43, 0x09},
};

}  // namespace

bool install_netevent_align16(unsigned char *image, uint64_t size) {
    uint64_t at[5];
    for (int i = 0; i < 5; ++i) {
        at[i] = find_unique(image, size, kSites[i], sizeof(kSites[i]));
        if (at[i] == kNotFound) return false;
    }
    for (int i = 0; i < 5; ++i) {
        image[at[i] + 1] = 0x10;
    }
    std::printf("Uncharted 3: NetEvent 0x6f/0x7c/0x7d allocations use 16-byte alignment (5 sites, "
                "first %#llx)\n",
                static_cast<unsigned long long>(at[0]));
    std::fflush(stdout);
    return true;
}

}  // namespace u3fix
