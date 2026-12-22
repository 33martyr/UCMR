// SPDX-License-Identifier: GPL-2.0-or-later
// gow3 22 Dec 2026: objects handed from one thread to another without a lock and without an
// allocation, and the wake-up of a thread that sleeps until it is handed something. The thread
// recording draws gives its commands to the Vulkan recording thread this way (vk_scheduler.h):
// ~2,000 times a frame in Uncharted 3, where the two threads met in a mutex often enough that a
// third of the hand-over's time was the system call of waiting for it.

#pragma once

#include <atomic>
#include <mutex>

namespace Vulkan {

/// A list linked through the objects themselves (`T* next_handed`), the newest first. Any thread may
/// push; one thread at a time takes. The list does not own the objects.
template <typename T>
class HandoverList {
public:
    /// Hands `item` over, with everything this thread wrote before. The first try takes the list for
    /// empty, as it mostly is: a look at it first would get the cache line from the taking thread
    /// twice, once to read it and once to write it.
    void Push(T* item) noexcept {
        T* head = nullptr;
        do {
            item->next_handed = head;
        } while (!newest.compare_exchange_weak(head, item, std::memory_order_seq_cst,
                                               std::memory_order_relaxed));
    }

    /// Takes everything handed over so far, linked from the oldest to the newest; null: nothing.
    [[nodiscard]] T* TakeAll() noexcept {
        if (newest.load(std::memory_order_relaxed) == nullptr) {
            return nullptr; // without a locked instruction
        }
        T* item = newest.exchange(nullptr, std::memory_order_acquire);
        T* oldest = nullptr;
        while (item) {
            T* const next = item->next_handed;
            item->next_handed = oldest;
            oldest = item;
            item = next;
        }
        return oldest;
    }

    /// Takes the object handed over last; null: nothing. As only one thread takes, the object read
    /// here stays in the list, and its link as it is, until the exchange succeeds.
    [[nodiscard]] T* TakeNewest() noexcept {
        T* item = newest.load(std::memory_order_acquire);
        while (item && !newest.compare_exchange_weak(item, item->next_handed,
                                                     std::memory_order_acquire,
                                                     std::memory_order_acquire)) {
        }
        return item;
    }

    /// Nothing to take. Sequentially consistent, as Push: see SleepFlag.
    [[nodiscard]] bool Empty() const noexcept {
        return newest.load(std::memory_order_seq_cst) == nullptr;
    }

private:
    alignas(64) std::atomic<T*> newest{nullptr};
};

/// One thread sleeps on a condition variable until another one has something for it; the other
/// thread takes the mutex and wakes it only when it does sleep.
///
/// The sleeper raises the flag, then looks whether it has to sleep (Look, the predicate of its
/// wait, under the mutex). The other thread first makes what the sleeper looks at true, then reads
/// the flag (Wake). All four accesses are sequentially consistent: either the sleeper sees the
/// change and does not sleep, or the other thread sees the flag. It then takes the mutex once, so
/// the sleeper is in its wait and gets the notification.
///
/// Wake lowers the flag: until the sleeper runs again (tens of microseconds), further calls cost
/// one load instead of a wake-up each. Every Look raises it again, so a sleeper woken for something
/// it had taken already does not go back to sleep with the flag down.
class SleepFlag {
public:
    template <typename Ready>
    [[nodiscard]] bool Look(Ready&& ready) noexcept {
        asleep.store(true, std::memory_order_seq_cst);
        return ready();
    }

    /// The sleeper, after its wait.
    void Awake() noexcept {
        asleep.store(false, std::memory_order_relaxed);
    }

    [[nodiscard]] bool Asleep() const noexcept {
        return asleep.load(std::memory_order_seq_cst);
    }

    /// The other thread, after a sequentially consistent write to what `ready` reads. Returns
    /// whether it had to wake the sleeper.
    template <typename Mutex, typename Condition>
    bool Wake(Mutex& mutex, Condition& condition) {
        if (!Asleep() || !asleep.exchange(false, std::memory_order_seq_cst)) {
            return false;
        }
        {
            std::scoped_lock lock{mutex};
        }
        condition.notify_one();
        return true;
    }

private:
    std::atomic<bool> asleep{false};
};

} // namespace Vulkan
