// SPDX-License-Identifier: GPL-2.0-or-later
// Fences behind guest memory copies (shim/gow3_copy.h), as Scheduler::SignalAfterHostCopies uses the copy threads
// (video_core/renderer_vulkan/vk_scheduler.h): one thread starts copies and hands fences to a second one, which
// signals a fence itself while Gow3Copy::Idle() and leaves it to Gow3Copy::AfterCopies else. No fence may be
// signalled before the copies started before it, and all are signalled once and in order. No game needed.

#include "gow3_copy.h"
#include "gow3_threads.h"
#include "video_core/renderer_vulkan/vk_handover_list.h"

#undef NDEBUG
#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <thread>
#include <vector>

namespace {

using u64 = std::uint64_t;

struct Fence {
    Fence* next_handed{};
    u64 number{};
    u64 copies{}; ///< started before it
};

struct Fences {
    explicit Fences(u64 count) : fences(count + 1), copied(count * 4) {}

    std::vector<Fence> fences;
    std::vector<unsigned char> copied; ///< by the copy threads
    Vulkan::HandoverList<Fence> handed;
    std::atomic<bool> stop{false};
    std::atomic<u64> signalled{0};
    u64 copies_seen = 0; ///< by the fences, one after the other
    u64 at_once = 0, after_copies = 0;

    static void Copy(const Gow3Copy::Item& item) {
        for (u64 i = 0; i < item.extra; ++i) {
            Gow3Threads::Pause();
        }
        static_cast<Fences*>(item.context)->copied[item.source] = 1;
    }

    void Signal(const Fence& fence) {
        assert(signalled.load(std::memory_order_relaxed) == fence.number - 1);
        for (; copies_seen < fence.copies; ++copies_seen) {
            assert(copied[copies_seen]);
        }
        signalled.store(fence.number, std::memory_order_release);
    }

    void Record() {
        while (true) {
            Fence* fence = handed.TakeAll();
            if (!fence) {
                if (stop.load(std::memory_order_acquire) && handed.Empty()) {
                    return;
                }
                Gow3Threads::Pause();
                continue;
            }
            do {
                Fence* const next = fence->next_handed;
                if (Gow3Copy::Idle()) {
                    Signal(*fence);
                    ++at_once;
                } else {
                    Gow3Copy::AfterCopies([this, fence] { Signal(*fence); });
                    ++after_copies;
                }
                fence = next;
            } while (fence);
        }
    }

    /// As Scheduler::WaitDeferredSignals.
    void Wait(u64 number) {
        for (unsigned turn = 1; signalled.load(std::memory_order_acquire) < number; ++turn) {
            Gow3Copy::WaitAsync();
            Gow3Threads::PauseOrYield(turn);
        }
    }
};

/// `count` fences, `copying` of 16 behind up to 4 new copies of up to `work` pauses each.
void Round(unsigned seed, u64 count, unsigned copying, unsigned work, unsigned gap) {
    Fences test{count};
    std::thread recorder{[&] { test.Record(); }};
    std::minstd_rand random{seed};
    u64 copies = 0;
    for (u64 number = 1; number <= count; ++number) {
        for (unsigned n = random() % 16 < copying ? 1 + random() % 4 : 0; n > 0; --n) {
            const Gow3Copy::Item item{&Fences::Copy, &test, copies++, 0, 64, random() % work};
            if (random() % 8) {
                Gow3Copy::QueueCopy(item);
            } else {
                Gow3Copy::Async([item] { item.run(item); });
            }
        }
        Fence& fence = test.fences[number];
        fence.number = number;
        fence.copies = copies;
        Gow3Copy::FlushBatch();
        test.handed.Push(&fence);
        if (random() % 200 == 0) {
            test.Wait(number);
            assert(test.copies_seen == copies);
        }
        for (unsigned i = random() % gap; i > 0; --i) {
            Gow3Threads::Pause();
        }
    }
    test.Wait(count);
    test.stop.store(true, std::memory_order_release);
    recorder.join();
    assert(test.signalled.load() == count && test.copies_seen == copies);
    std::printf("  %llu fences, %llu copies: %llu signalled at once, %llu after the copies\n",
                static_cast<unsigned long long>(count), static_cast<unsigned long long>(copies),
                static_cast<unsigned long long>(test.at_once), static_cast<unsigned long long>(test.after_copies));
}

} // namespace

int main() {
    std::thread([] {
        std::this_thread::sleep_for(std::chrono::seconds(240));
        std::fprintf(stderr, "fence-order-test: a fence was never signalled\n");
        std::_Exit(1);
    }).detach();
    // Few copies: most fences find the copy threads idle, some just as they finish.
    Round(1, 200'000, 1, 20, 4);
    // Copies about as long as the time between fences.
    Round(2, 100'000, 4, 40, 40);
    // Copies nearly always under way.
    Round(3, 100'000, 14, 60, 8);
    std::printf("fence-order-test: ok\n");
    return 0;
}
