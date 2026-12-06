// near_reserve.cpp - stub space near the guest image (near_reserve.h). The runtime and the unit tests link it (the
// tests link u3fix/hook.cpp, which takes its stub pages from here, without probe.cpp).
#include "near_reserve.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#ifdef __APPLE__
#include <mach/mach.h>
#include <mach/mach_vm.h>
#endif
#endif

uint64_t near_reserve_take_offset(std::atomic<uint64_t> &used, uint64_t size, uint64_t bytes) {
    if (bytes == 0 || bytes > size) return kNearNone;
    bytes = (bytes + kNearPiece - 1) & ~(kNearPiece - 1);
    uint64_t at = used.load(std::memory_order_relaxed);
    do {
        if (at > size || size - at < bytes) return kNearNone;
    } while (!used.compare_exchange_weak(at, at + bytes, std::memory_order_relaxed));
    return at;
}

namespace {

// Reserves `size` bytes exactly at `at`, nullptr when that space is taken.
unsigned char *reserve_at(uintptr_t at, uint64_t size) {
#ifdef _WIN32
    return static_cast<unsigned char *>(VirtualAlloc(reinterpret_cast<void *>(at), size, MEM_RESERVE, PAGE_NOACCESS));
#else
#ifdef __APPLE__
    // no MAP_FIXED_NOREPLACE: the address is a hint
    const int flags = MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE;
#else
    const int flags = MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED_NOREPLACE;
#endif
    void *p = mmap(reinterpret_cast<void *>(at), size, PROT_NONE, flags, -1, 0);
    if (p == MAP_FAILED) return nullptr;
    if (p != reinterpret_cast<void *>(at)) {
        // a hint placed elsewhere (macOS; Linux before 4.17 takes MAP_FIXED_NOREPLACE as a hint too)
        munmap(p, size);
        return nullptr;
    }
    return static_cast<unsigned char *>(p);
#endif
}

// Calls gap(lo, hi) for the free address ranges from `from` on, in address order, until it returns true or the
// ranges pass `to`.
template <typename Gap>
void for_each_free_range(uintptr_t from, uintptr_t to, Gap &&gap) {
#ifdef _WIN32
    MEMORY_BASIC_INFORMATION info;
    for (uintptr_t at = from; at < to && VirtualQuery(reinterpret_cast<void *>(at), &info, sizeof info);
         at = reinterpret_cast<uintptr_t>(info.BaseAddress) + info.RegionSize) {
        const uintptr_t base = reinterpret_cast<uintptr_t>(info.BaseAddress);
        if (info.State == MEM_FREE && gap(base, base + info.RegionSize)) return;
    }
#elif defined(__APPLE__)
    uintptr_t free_from = from;
    for (mach_vm_address_t at = from; free_from < to;) {
        mach_vm_size_t size = 0;
        vm_region_basic_info_data_64_t info;
        mach_msg_type_number_t count = VM_REGION_BASIC_INFO_COUNT_64;
        mach_port_t object = MACH_PORT_NULL;
        if (mach_vm_region(mach_task_self(), &at, &size, VM_REGION_BASIC_INFO_64, reinterpret_cast<vm_region_info_t>(&info),
                           &count, &object) != KERN_SUCCESS) {
            gap(free_from, UINTPTR_MAX);   // nothing mapped after free_from
            return;
        }
        if (at > free_from && gap(free_from, at)) return;
        if (at + size > free_from) free_from = at + size;
        at += size;
    }
#else
    // /proc/self/maps lists the mappings sorted; the free ranges lie between them
    FILE *maps = std::fopen("/proc/self/maps", "r");
    if (!maps) return;
    uintptr_t free_from = from;
    bool line_start = true, done = false;
    char line[512];
    while (!done && free_from < to && std::fgets(line, sizeof line, maps)) {
        const bool parse = line_start;
        line_start = line[0] && line[std::strlen(line) - 1] == '\n';
        unsigned long long start = 0, end = 0;
        if (!parse || std::sscanf(line, "%llx-%llx", &start, &end) != 2 || end <= free_from) continue;
        if (start > free_from) done = gap(free_from, static_cast<uintptr_t>(start));
        free_from = static_cast<uintptr_t>(end);
    }
    std::fclose(maps);
    if (!done && free_from < to) gap(free_from, UINTPTR_MAX);
#endif
}

// The first free 64 KiB-aligned range of `size` bytes inside [lo, hi), reserved; nullptr when there is none.
unsigned char *reserve_between(uintptr_t lo, uintptr_t hi, uint64_t size) {
    unsigned char *found = nullptr;
    if (lo >= hi || hi - lo < size) return nullptr;
    for_each_free_range(lo, hi, [&](uintptr_t gap_lo, uintptr_t gap_hi) {
        const uintptr_t at = ((gap_lo > lo ? gap_lo : lo) + kNearPiece - 1) & ~(kNearPiece - 1);
        const uintptr_t end = gap_hi < hi ? gap_hi : hi;
        if (at < end && end - at >= size) found = reserve_at(at, size);
        return found != nullptr;
    });
    return found;
}

// The runtime's reserve: set once before other threads start, then only read.
std::atomic<unsigned char *> g_base{nullptr};
std::atomic<uint64_t> g_used{0};
std::atomic<bool> g_ran_out{false};

}  // namespace

unsigned char *near_reserve_map(const unsigned char *image, uint64_t image_size, uint64_t size) {
    const uintptr_t start = reinterpret_cast<uintptr_t>(image);
    const uintptr_t end = start + image_size;
    // above the image, past one unmapped 64 KiB gap that keeps catching overruns of the image
    const uintptr_t above = (end + 2 * kNearPiece - 1) & ~(kNearPiece - 1);
    if (unsigned char *p = reserve_between(above, end + kNearReach, size)) return p;
    // below it, not under the first 64 KiB
    const uintptr_t below = start > kNearReach + kNearPiece ? start - kNearReach : kNearPiece;
    return reserve_between(below, start, size);
}

bool near_reserve_commit(unsigned char *p, size_t bytes, bool executable) {
#ifdef _WIN32
    return VirtualAlloc(p, bytes, MEM_COMMIT, executable ? PAGE_EXECUTE_READWRITE : PAGE_READWRITE) == p;
#else
    return mprotect(p, bytes, PROT_READ | PROT_WRITE | (executable ? PROT_EXEC : 0)) == 0;
#endif
}

void near_reserve_init(const unsigned char *image, uint64_t image_size) {
    if (const char *value = std::getenv("GOW3_NEAR_RESERVE"); value && value[0] == '0') return;
    unsigned char *base = near_reserve_map(image, image_size, kNearReserveSize);
    if (!base) {
        std::puts("Runtime: near-image reserve: no free 16 MiB within jump range; stubs search for space as before");
        return;
    }
    g_base.store(base, std::memory_order_release);
    std::printf("Runtime: near-image reserve: 16 MiB at %p (image %p-%p); hook, red-zone and CPU-emulation stubs come "
                "from it (GOW3_NEAR_RESERVE=0 turns it off)\n",
                static_cast<void *>(base), static_cast<const void *>(image),
                static_cast<const void *>(image + image_size));
    std::fflush(stdout);
}

unsigned char *near_reserve_take(size_t bytes, bool executable) {
    unsigned char *base = g_base.load(std::memory_order_acquire);
    if (!base) return nullptr;
    const uint64_t offset = near_reserve_take_offset(g_used, kNearReserveSize, bytes);
    if (offset == kNearNone) {
        if (!g_ran_out.exchange(true, std::memory_order_relaxed)) {
            std::puts("Runtime: near-image reserve used up; stubs search for space as before");
            std::fflush(stdout);
        }
        return nullptr;
    }
    const size_t rounded = (bytes + kNearPiece - 1) & ~(kNearPiece - 1);
    return near_reserve_commit(base + offset, rounded, executable) ? base + offset : nullptr;
}

void near_reserve_report() {
    if (!g_base.load(std::memory_order_acquire)) return;
    std::printf("Runtime: near-image reserve: %zu KiB of 16384 KiB used\n",
                static_cast<size_t>(g_used.load(std::memory_order_relaxed) >> 10));
    std::fflush(stdout);
}
