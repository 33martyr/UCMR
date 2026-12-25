// SPDX-License-Identifier: GPL-2.0-or-later
// gow3: helper thread sizing. Counts follow the hardware threads this process may run on
// (the affinity mask, so `taskset` can emulate a Steam Deck), and speculative helpers run as
// SCHED_IDLE: they use cores the game leaves idle and never take time from its threads.

#pragma once

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string_view>
#include <thread>
#ifdef _WIN32
#include <bit>
#include <windows.h>
#elif defined(__APPLE__)
#include <pthread.h>
#include <pthread/qos.h>
#else
#include <sched.h>
#include <sys/resource.h>
#include <unistd.h>
#endif

namespace Gow3Threads {
#ifndef __APPLE__
/// gow3 22 Dec 2026: GOW3_BACKGROUND_PRIORITY=lowest: the helpers get the lowest priority of the normal threads (nice 19 on
/// Linux) instead of the idle one, to compare the two under load. Anything else: idle, as before.
inline bool BackgroundLowest() {
    static const bool lowest = [] {
        const char* env = std::getenv("GOW3_BACKGROUND_PRIORITY");
        return env && std::string_view{env} == "lowest";
    }();
    return lowest;
}
#endif

#ifdef _WIN32
/// Hardware threads available to the process (its affinity mask).
inline unsigned Available() {
    DWORD_PTR process = 0, system = 0;
    if (GetProcessAffinityMask(GetCurrentProcess(), &process, &system) && process) {
        return std::max(1, std::popcount(static_cast<unsigned long long>(process)));
    }
    return std::max(1u, std::thread::hardware_concurrency());
}

/// The calling thread only runs when cores are otherwise idle (lowest Windows priority).
inline void MakeBackground() {
    SetThreadPriority(GetCurrentThread(),
                      BackgroundLowest() ? THREAD_PRIORITY_LOWEST : THREAD_PRIORITY_IDLE);
}
#elif defined(__APPLE__)
/// Hardware threads available to the process (macOS has no affinity masks).
inline unsigned Available() { return std::max(1u, std::thread::hardware_concurrency()); }

/// The calling thread only runs when cores are otherwise idle (macOS's background quality of service).
inline void MakeBackground() { pthread_set_qos_class_self_np(QOS_CLASS_BACKGROUND, 0); }

/// The calling thread makes the frame: when there are more busy threads than cores, it gets one first. macOS gives a
/// thread without a class the same share as every other one, so the game's job workers and other programs held up the
/// few threads each frame waits for. GOW3_FRAME_THREAD_PRIORITY=0: no class, as before.
inline void MakeFrameThread() {
    static const bool on = [] {
        const char* env = std::getenv("GOW3_FRAME_THREAD_PRIORITY");
        return !(env && env[0] == '0');
    }();
    if (on) {
        pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
    }
}
#else

/// Hardware threads available to the process.
inline unsigned Available() {
    cpu_set_t set;
    CPU_ZERO(&set);
    if (sched_getaffinity(0, sizeof(set), &set) == 0) {
        return std::max(1, CPU_COUNT(&set));
    }
    return std::max(1u, std::thread::hardware_concurrency());
}

/// The calling thread only runs on otherwise idle cores (falls back to the lowest nice level).
inline void MakeBackground() {
    sched_param param{};
    if (BackgroundLowest() || sched_setscheduler(0, SCHED_IDLE, &param) != 0) {
        setpriority(PRIO_PROCESS, static_cast<id_t>(gettid()), 19);
    }
}
#endif

#ifndef __APPLE__
/// The calling thread makes the frame: when there are more busy threads than cores, it gets one first. Otherwise the game's
/// job workers and other programs hold up the few threads each frame waits for.
/// GOW3_FRAME_THREAD_PRIORITY=1 puts it one step above the game's threads, 2 two steps, 0 leaves it with them. Default: 1 on
/// Windows; 0 on Linux, where it is not measured yet (nice -5 and -10, which the system refuses without CAP_SYS_NICE or a
/// matching RLIMIT_NICE: the thread then stays as it is).
inline void MakeFrameThread() {
    static const int level = [] {
        const char* env = std::getenv("GOW3_FRAME_THREAD_PRIORITY");
#ifdef _WIN32
        constexpr int standard = 1;
#else
        constexpr int standard = 0;
#endif
        return env ? std::clamp(std::atoi(env), 0, 2) : standard;
    }();
    if (level == 0) {
        return;
    }
#ifdef _WIN32
    const bool set = SetThreadPriority(GetCurrentThread(), level == 1 ? THREAD_PRIORITY_ABOVE_NORMAL
                                                                      : THREAD_PRIORITY_HIGHEST) != 0;
#else
    const bool set = setpriority(PRIO_PROCESS, static_cast<id_t>(gettid()), level == 1 ? -5 : -10) == 0;
#endif
    std::printf("Frame thread priority %d: %s\n", level, set ? "set" : "refused by the system");
}
#endif

/// How long a thread that feeds the frame looks for its next piece of work before it sleeps: `many` microseconds with 12
/// or more hardware threads, `few` with fewer (Steam Deck: 8), where the spin takes time from the game's own threads.
/// macOS: 10 on every Mac. Measured on an M5 Pro, longer spins bring no frame rate and cost power at a frame rate limit.
inline std::chrono::microseconds SpinTime(int many, int few) {
#ifdef __APPLE__
    (void)many, (void)few;
    return std::chrono::microseconds(10);
#else
    return std::chrono::microseconds(Available() >= 12 ? many : few);
#endif
}

/// gow3 22 Dec 2026: the environment variable `name` in microseconds, or `usual` without it (to measure spin times
/// without a rebuild).
inline std::chrono::microseconds SpinTimeFrom(const char* name, std::chrono::microseconds usual) {
    const char* env = std::getenv(name);
    return env && *env ? std::chrono::microseconds(std::max(0, std::atoi(env))) : usual;
}

/// One pause of a spin loop: the core's other hardware thread gets the resources meanwhile.
inline void Pause() {
#if defined(__x86_64__) || defined(__i386__)
    __builtin_ia32_pause();
#elif defined(__aarch64__)
    __asm__ __volatile__("isb");
#else
    std::this_thread::yield();
#endif
}

/// gow3 22 Dec 2026: one turn of a loop that waits a moment for another thread. A yield is a system call, and a loop of them
/// keeps the core as busy as work does: only every 32nd turn yields (every 1-2 us on a recent x86-64 processor), so
/// a thread that waits for this processor still gets it. The other turns pause.
inline void PauseOrYield(unsigned turn) {
    if (turn & 31) {
        Pause();
    } else {
        std::this_thread::yield();
    }
}

/// Looks for `done()` this way for at most `limit`; returns whether it became true. For waits before a sleep that mostly
/// end within that time: a thread that sleeps costs two system calls and comes back tens of microseconds late.
template <typename Done>
bool PauseUntil(std::chrono::microseconds limit, Done&& done) {
    const auto until = std::chrono::steady_clock::now() + limit;
    for (unsigned turn = 1; !done(); ++turn) {
        PauseOrYield(turn);
        if (!(turn & 31) && std::chrono::steady_clock::now() >= until) {
            return done();
        }
    }
    return true;
}

} // namespace Gow3Threads
