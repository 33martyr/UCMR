// SPDX-License-Identifier: GPL-2.0-or-later
// gow3 4 Nov 2026: a shared mutex on the system's reader/writer lock (Windows: a slim reader/writer
// lock; macOS since 19 Dec 2026: pthread_rwlock). libc++'s
// std::shared_mutex is a mutex plus two condition variables, so every shared lock takes and
// releases that inner mutex and readers on several threads (the GPU command thread, the
// draw-preparation workers, the shader compile workers) queue behind each other. The
// system's lock takes a shared lock with one atomic operation. Same rules as std::shared_mutex: not
// recursive, no upgrade. Linux: std::shared_mutex (libstdc++'s is the system's lock already). GOW3_SRW_LOCKS=0 (read once): std::shared_mutex, as before.
// gow3 27 Dec 2026: macOS puts a thread that finds the lock taken to sleep in the kernel at once, which takes far longer
// than the lock is held; there a thread tries again for a moment first, as SpinMutex does (GOW3_SPIN_LOCKS).

#pragma once

#include <cstdlib>
#include <shared_mutex>
#ifdef _WIN32
#include <windows.h>
#elif defined(__APPLE__)
#include <pthread.h>
#include "common/spin_mutex.h"
#endif

namespace Common {

class SrwSharedMutex {
public:
    void lock() {
#ifdef _WIN32
        if (UseSrw()) {
            AcquireSRWLockExclusive(&srw);
            return;
        }
#elif defined(__APPLE__)
        if (UseSrw()) {
            if (pthread_rwlock_trywrlock(&rw) != 0 &&
                !SpinForLock([this] { return pthread_rwlock_trywrlock(&rw) == 0; })) {
                pthread_rwlock_wrlock(&rw);
            }
            return;
        }
#endif
        fallback.lock();
    }
    bool try_lock() {
#ifdef _WIN32
        if (UseSrw()) {
            return TryAcquireSRWLockExclusive(&srw) != 0;
        }
#elif defined(__APPLE__)
        if (UseSrw()) {
            return pthread_rwlock_trywrlock(&rw) == 0;
        }
#endif
        return fallback.try_lock();
    }
    void unlock() {
#ifdef _WIN32
        if (UseSrw()) {
            ReleaseSRWLockExclusive(&srw);
            return;
        }
#elif defined(__APPLE__)
        if (UseSrw()) {
            pthread_rwlock_unlock(&rw);
            return;
        }
#endif
        fallback.unlock();
    }
    void lock_shared() {
#ifdef _WIN32
        if (UseSrw()) {
            AcquireSRWLockShared(&srw);
            return;
        }
#elif defined(__APPLE__)
        if (UseSrw()) {
            if (pthread_rwlock_tryrdlock(&rw) != 0 &&
                !SpinForLock([this] { return pthread_rwlock_tryrdlock(&rw) == 0; })) {
                pthread_rwlock_rdlock(&rw);
            }
            return;
        }
#endif
        fallback.lock_shared();
    }
    bool try_lock_shared() {
#ifdef _WIN32
        if (UseSrw()) {
            return TryAcquireSRWLockShared(&srw) != 0;
        }
#elif defined(__APPLE__)
        if (UseSrw()) {
            return pthread_rwlock_tryrdlock(&rw) == 0;
        }
#endif
        return fallback.try_lock_shared();
    }
    void unlock_shared() {
#ifdef _WIN32
        if (UseSrw()) {
            ReleaseSRWLockShared(&srw);
            return;
        }
#elif defined(__APPLE__)
        if (UseSrw()) {
            pthread_rwlock_unlock(&rw);
            return;
        }
#endif
        fallback.unlock_shared();
    }

private:
    static bool UseSrw() {
        static const bool on = [] {
            const char* env = std::getenv("GOW3_SRW_LOCKS");
            return !(env && env[0] == '0');
        }();
        return on;
    }
#ifdef _WIN32
    SRWLOCK srw = SRWLOCK_INIT;
#elif defined(__APPLE__)
    pthread_rwlock_t rw = PTHREAD_RWLOCK_INITIALIZER;
#endif
    std::shared_mutex fallback;
};

} // namespace Common
