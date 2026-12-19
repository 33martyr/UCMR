// SPDX-License-Identifier: GPL-2.0-or-later
// gow3 19 Dec 2026: a mutex for critical sections of well under a microsecond that several threads enter thousands of
// times a frame. macOS puts a thread that finds a mutex taken to sleep in the kernel at once; Windows and Linux try
// again for a moment first or wake much cheaper. On macOS this one tries again for 3 microseconds before it sleeps;
// elsewhere it is std::mutex. GOW3_SPIN_LOCKS=0 (read once): std::mutex everywhere, as before.

#pragma once

#include <mutex>
#ifdef __APPLE__
#include <chrono>
#include <cstdlib>
#if defined(__x86_64__)
#include <immintrin.h>
#endif
#endif

namespace Common {

#ifdef __APPLE__
/// Calls `try_lock` until it succeeds, for at most 3 microseconds (GOW3_SPIN_LOCKS=<microseconds>). False: still taken,
/// sleep for it.
template <typename TryLock>
bool SpinForLock(TryLock&& try_lock) {
    static const auto limit = [] {
        const char* env = std::getenv("GOW3_SPIN_LOCKS");
        return std::chrono::microseconds(env ? std::atoi(env) : 3);
    }();
    if (limit.count() <= 0) {
        return false;
    }
    const auto start = std::chrono::steady_clock::now();
    for (unsigned tries = 1;; ++tries) {
#if defined(__x86_64__)
        _mm_pause();
#else
        __asm__ volatile("yield");
#endif
        if (try_lock()) {
            return true;
        }
        // The clock is read every 32 tries: it takes longer than a try.
        if (tries % 32 == 0 && std::chrono::steady_clock::now() - start >= limit) {
            return false;
        }
    }
}
#endif

class SpinMutex {
public:
    void lock() {
#ifdef __APPLE__
        if (mutex.try_lock() || SpinForLock([this] { return mutex.try_lock(); })) {
            return;
        }
#endif
        mutex.lock();
    }
    bool try_lock() {
        return mutex.try_lock();
    }
    void unlock() {
        mutex.unlock();
    }

private:
    std::mutex mutex;
};

} // namespace Common
