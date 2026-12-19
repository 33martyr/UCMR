// The locks of the frame's threads (common/spin_mutex.h, common/srw_shared_mutex.h): one writer at a time, readers
// together, and try_lock as the C++ library defines it. No game or Vulkan device needed.

#include <atomic>
#include <cassert>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <shared_mutex>
#include <thread>
#include <vector>

#include "common/spin_mutex.h"
#include "common/srw_shared_mutex.h"

namespace {

constexpr int Threads = 8, Rounds = 20000;

template <typename Body>
void OnThreads(Body body) {
    std::vector<std::thread> threads;
    for (int i = 0; i < Threads; ++i) {
        threads.emplace_back(body, i);
    }
    for (auto& thread : threads) {
        thread.join();
    }
}

/// Every thread counts up two plain numbers under the lock: none is lost, and they never differ.
template <typename Mutex>
void OneAtATime() {
    Mutex mutex;
    long first = 0, second = 0;
    OnThreads([&](int) {
        for (int i = 0; i < Rounds; ++i) {
            std::scoped_lock lock{mutex};
            assert(first == second);
            ++first;
            ++second;
        }
    });
    assert(first == static_cast<long>(Threads) * Rounds && second == first);
}

template <typename Mutex>
void TryLock() {
    Mutex mutex;
    assert(mutex.try_lock());
    std::thread{[&] { assert(!mutex.try_lock()); }}.join();
    mutex.unlock();
    std::thread{[&] {
        assert(mutex.try_lock());
        mutex.unlock();
    }}.join();
}

/// A thread that waits on a condition variable gives the lock up and has it again afterwards.
void ConditionVariable() {
    Common::SpinMutex mutex;
    std::condition_variable_any changed;
    int turn = 0;
    OnThreads([&](int me) {
        for (int i = 0; i < 200; ++i) {
            std::unique_lock lock{mutex};
            changed.wait(lock, [&] { return turn % Threads == me; });
            ++turn;
            changed.notify_all();
        }
    });
    assert(turn == Threads * 200);
}

void SharedReaders() {
    Common::SrwSharedMutex mutex;
    // All readers hold it at once: each waits inside for the others.
    std::atomic<int> inside{0};
    OnThreads([&](int) {
        std::shared_lock lock{mutex};
        ++inside;
        while (inside.load() != Threads) {
            std::this_thread::yield();
        }
    });
    // A reader keeps writers out, a writer keeps both out.
    mutex.lock_shared();
    std::thread{[&] {
        assert(!mutex.try_lock());
        assert(mutex.try_lock_shared());
        mutex.unlock_shared();
    }}.join();
    mutex.unlock_shared();
    mutex.lock();
    std::thread{[&] { assert(!mutex.try_lock() && !mutex.try_lock_shared()); }}.join();
    mutex.unlock();
    // One writer among readers: they never see half of a change.
    long first = 0, second = 0;
    OnThreads([&](int me) {
        for (int i = 0; i < Rounds; ++i) {
            if (me == 0) {
                std::unique_lock lock{mutex};
                ++first;
                ++second;
            } else {
                std::shared_lock lock{mutex};
                assert(first == second);
            }
        }
    });
    assert(first == Rounds);
}

} // namespace

int main() {
    OneAtATime<Common::SpinMutex>();
    OneAtATime<Common::SrwSharedMutex>();
    TryLock<Common::SpinMutex>();
    TryLock<Common::SrwSharedMutex>();
    ConditionVariable();
    SharedReaders();
    std::printf("locks: ok\n");
}
