// SPDX-License-Identifier: GPL-2.0-or-later
// gow3: helper thread sizing. Counts follow the hardware threads this process may run on
// (the affinity mask, so `taskset` can emulate a Steam Deck), and speculative helpers run as
// SCHED_IDLE: they use cores the game leaves idle and never take time from its threads.

#pragma once

#include <algorithm>
#include <chrono>
#include <cstdlib>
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
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_IDLE);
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
    if (sched_setscheduler(0, SCHED_IDLE, &param) != 0) {
        setpriority(PRIO_PROCESS, static_cast<id_t>(gettid()), 19);
    }
}
#endif

#ifndef __APPLE__
/// The calling thread makes the frame (macOS only: not measured on Windows and Linux).
inline void MakeFrameThread() {}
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

} // namespace Gow3Threads
