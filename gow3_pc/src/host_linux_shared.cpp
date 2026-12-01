// host_linux_shared.cpp - the Linux platform functions (host_linux.h) that the runtime and its unit tests share: the
// tests link this file as they link compat_win.cpp on Windows, without the signal handlers of host_linux.cpp. Windows
// keeps its own bodies (runtime_kernel.c, compat_win.cpp) and does not build this file.
#include "host_linux.h"

#include <cerrno>
#include <ctime>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

#include <sys/mman.h>
#ifdef __APPLE__
#include <mach/mach.h>
#include <mach/mach_vm.h>
#endif
#ifdef __APPLE__
#include <sched.h>
#endif
#include <system_error>

#include <x86intrin.h>

// The CPU's time stamp counter frequency for GOW3_NATIVE_TSC: TSC ticks across a 100 ms sleep, divided by the time the
// monotonic clock saw pass (Windows measures the same 100 ms against QueryPerformanceCounter).
extern "C" uint64_t host_linux_tsc_hz(void) {
    timespec begin{}, end{};
    clock_gettime(CLOCK_MONOTONIC, &begin);
    const uint64_t start = __rdtsc();
    timespec pause{0, 100000000}, rest{};
    while (nanosleep(&pause, &rest) != 0) pause = rest;
    const uint64_t stop = __rdtsc();
    clock_gettime(CLOCK_MONOTONIC, &end);
    const long double seconds =
        static_cast<long double>(end.tv_sec - begin.tv_sec) + static_cast<long double>(end.tv_nsec - begin.tv_nsec) / 1e9L;
    return static_cast<uint64_t>(static_cast<long double>(stop - start) / seconds);
}

#ifdef __APPLE__
// macOS has no pthread_mutex_timedlock / pthread_rwlock_timed*lock: the lock is tried until the deadline (CLOCK_REALTIME,
// as those calls take it) passes, yielding at first and then pausing 0.2 ms between tries. The try's own answer when
// it is not "busy"; ETIMEDOUT once the deadline has passed.
extern "C" int host_macos_timed(int (*attempt)(void *), void *lock, const struct timespec *deadline) {
    for (unsigned tries = 0;; ++tries) {
        const int e = attempt(lock);
        if (e != EBUSY) return e;
        timespec now{};
        clock_gettime(CLOCK_REALTIME, &now);
        if (now.tv_sec > deadline->tv_sec || (now.tv_sec == deadline->tv_sec && now.tv_nsec >= deadline->tv_nsec))
            return ETIMEDOUT;
        if (tries < 64) {
            sched_yield();
        } else {
            timespec pause{0, 200000};
            nanosleep(&pause, nullptr);
        }
    }
}
#endif

// (here, not in host_linux.cpp: the hooks the tests link use it too)
extern "C" unsigned char *host_linux_alloc_between(uintptr_t lo, uintptr_t hi, size_t bytes, int prot) {
    constexpr uintptr_t granule = 0x10000;
    // the mapped ranges, in address order (/proc/self/maps lists them sorted)
    std::vector<std::pair<uintptr_t, uintptr_t>> used;
#ifdef __APPLE__
    for (mach_vm_address_t at = lo;;) {
        mach_vm_size_t size = 0;
        vm_region_basic_info_data_64_t info;
        mach_msg_type_number_t count = VM_REGION_BASIC_INFO_COUNT_64;
        mach_port_t object = MACH_PORT_NULL;
        if (mach_vm_region(mach_task_self(), &at, &size, VM_REGION_BASIC_INFO_64, reinterpret_cast<vm_region_info_t>(&info),
                           &count, &object) != KERN_SUCCESS || at >= hi)
            break;
        used.emplace_back(at, at + size);
        at += size;
    }
#else
    std::ifstream maps("/proc/self/maps");
    for (std::string line; std::getline(maps, line);) {
        unsigned long long start = 0, end = 0;
        if (std::sscanf(line.c_str(), "%llx-%llx", &start, &end) == 2) used.emplace_back(start, end);
    }
#endif
    uintptr_t free_from = lo;
    used.emplace_back(UINTPTR_MAX, UINTPTR_MAX);
    for (const auto &[start, end] : used) {
        if (end <= free_from) continue;
        if (start > free_from) {
            const uintptr_t at = (free_from + granule - 1) & ~(granule - 1);
            if (at >= hi) break;
            if (at + bytes <= start && at + bytes <= hi) {
#ifdef __APPLE__
                // no MAP_FIXED_NOREPLACE: the address as a hint, kept only when it is the one given
                void *p = mmap(reinterpret_cast<void *>(at), bytes, prot, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
                if (p != MAP_FAILED && p != reinterpret_cast<void *>(at)) {
                    munmap(p, bytes);
                    p = MAP_FAILED;
                }
#else
                void *p = mmap(reinterpret_cast<void *>(at), bytes, prot, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE,
                               -1, 0);
#endif
                if (p != MAP_FAILED) return static_cast<unsigned char *>(p);
            }
        }
        if (end > free_from) free_from = end;
        if (free_from >= hi) break;
    }
    return nullptr;
}

// A folder and everything in it, or a single file (save data folders, test folders).
extern "C" int compat_remove_tree(const char *path) {
    std::error_code ec;
    std::filesystem::remove_all(path, ec);
    return ec ? -1 : 0;
}
