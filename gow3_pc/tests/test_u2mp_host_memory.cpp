// u2mp host memory test (gow3_pc/src/u2mp/host_memory.h). Build: ninja -C gow3_pc/out/gpu u2mp-host-memory-test
// HostCodeWrite on a read-only page: it learns the page's protection (Linux /proc/self/maps, macOS Mach, Windows
// VirtualProtect), makes the page writable, the write lands, and the page is readable afterwards; on an address that is
// not mapped it refuses (POSIX: ENOMEM, as mprotect).
#include "../src/u2mp/host_memory.h"

#include <cstdio>
#include <cstring>
#ifndef _WIN32
#include <sys/mman.h>
#include <unistd.h>
#endif

static int failures = 0;
#define CHECK(c)                                                                  \
    do {                                                                          \
        if (!(c)) { ++failures; std::printf("FAIL line %d: %s\n", __LINE__, #c); } \
    } while (0)

// one page of our own, read-only, holding `fill`
static unsigned char *read_only_page(size_t &size, unsigned char fill) {
#ifdef _WIN32
    SYSTEM_INFO info;
    GetSystemInfo(&info);
    size = info.dwPageSize;
    auto *p = static_cast<unsigned char *>(VirtualAlloc(nullptr, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    if (!p) return nullptr;
    std::memset(p, fill, size);
    DWORD old = 0;
    VirtualProtect(p, size, PAGE_READONLY, &old);
#else
    size = size_t(sysconf(_SC_PAGESIZE));
    void *m = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (m == MAP_FAILED) return nullptr;
    auto *p = static_cast<unsigned char *>(m);
    std::memset(p, fill, size);
    mprotect(p, size, PROT_READ);
#endif
    return p;
}

int main() {
    size_t size = 0;
    unsigned char *page = read_only_page(size, 0x5a);
    CHECK(page != nullptr);
    if (!page) return 1;
    {
        const u2mp::HostCodeWrite writable(page + 16, 8);
        CHECK(writable.ok());
        if (writable.ok()) std::memcpy(page + 16, "U2MPTEST", 8);
    }
    CHECK(std::memcmp(page + 16, "U2MPTEST", 8) == 0);   // the write landed, and the page is still readable
    CHECK(page[15] == 0x5a && page[24] == 0x5a);
    {   // a second time on the same page (its protection was put back, and is found again)
        const u2mp::HostCodeWrite writable(page, 1);
        CHECK(writable.ok());
        if (writable.ok()) page[0] = 0xa5;
    }
    CHECK(page[0] == 0xa5);
#ifndef _WIN32
    munmap(page, size);   // not mapped any more: refused, with mprotect's ENOMEM
    {
        const u2mp::HostCodeWrite writable(page, 1);
        CHECK(!writable.ok());
        CHECK(writable.error() == ENOMEM);
    }
#endif
    std::printf("u2mp host memory: %s\n", failures ? "FAILED" : "all checks passed");
    return failures ? 1 : 0;
}
