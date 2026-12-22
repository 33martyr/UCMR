// SPDX-License-Identifier: GPL-2.0-or-later
// The lock-free hand-over between the recording threads (video_core/renderer_vulkan/vk_handover_list.h):
// everything arrives once, whole and in order, objects given back are used by one thread at a time, and a
// sleeping thread is always woken, also while the two sides change between the list and a locked queue as the
// scheduler does. No game or Vulkan device needed.

#include <atomic>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <memory>
#include <mutex>
#include <random>
#include <thread>
#include <vector>

#include "video_core/renderer_vulkan/vk_handover_list.h"

namespace {

using u64 = std::uint64_t;

struct Item {
    Item* next_handed{};
    u64 number{};
    u64 content[5]{};
};
constexpr u64 Used = ~u64{0}; ///< written by the taker before it gives an item back

void Pause(unsigned turns) {
    for (unsigned i = 0; i < turns; ++i) {
        std::atomic_signal_fence(std::memory_order_seq_cst);
    }
}

/// The two sides as in vk_scheduler.cpp: `items` like handed_pieces, `returned` like returned_chunks, `queue` the
/// locked way, and one sleep for each side.
struct Channel {
    Vulkan::HandoverList<Item> items, returned;
    std::mutex mutex;
    std::condition_variable_any taker_cv, giver_cv;
    std::deque<Item*> queue;
    std::atomic<std::size_t> queued{0};
    Vulkan::SleepFlag taker_sleep, giver_sleep;
    std::atomic<u64> done{0};
    std::atomic<bool> stop{false};
    u64 seen = 0; ///< the taker's own; the giver reads it once `done` says everything was taken
    u64 taker_sleeps = 0, wakes = 0, batches = 0;
};

void Check(Channel& channel, Item& item) {
    assert(item.number == channel.seen + 1);
    for (u64 i = 0; i < std::size(item.content); ++i) {
        assert(item.content[i] == item.number * (i + 3));
        item.content[i] = Used;
    }
    channel.seen = item.number;
    item.number = Used;
}

void Take(Channel& channel, unsigned seed, unsigned spins) {
    std::minstd_rand random{seed};
    while (true) {
        for (unsigned i = 0; i < spins && channel.items.Empty() &&
                             channel.queued.load(std::memory_order_acquire) == 0; ++i) {
            Pause(1);
        }
        if (Item* item = channel.items.TakeAll()) {
            ++channel.batches;
            do {
                Item* const next = item->next_handed;
                Check(channel, *item);
                channel.returned.Push(item);
                item = next;
            } while (item);
            channel.done.store(channel.seen, std::memory_order_seq_cst);
            channel.giver_sleep.Wake(channel.mutex, channel.giver_cv);
            Pause(random() % 40);
            continue;
        }
        std::unique_lock lock{channel.mutex};
        ++channel.taker_sleeps;
        channel.taker_cv.wait(lock, [&] {
            return channel.taker_sleep.Look([&] {
                return !channel.queue.empty() || !channel.items.Empty() ||
                       channel.stop.load(std::memory_order_seq_cst);
            });
        });
        channel.taker_sleep.Awake();
        if (channel.queue.empty()) {
            if (channel.items.Empty() && channel.stop.load()) {
                return;
            }
            continue;
        }
        Item* const item = channel.queue.front();
        channel.queue.pop_front();
        channel.queued.store(channel.queue.size(), std::memory_order_release);
        lock.unlock();
        Check(channel, *item);
        channel.returned.Push(item);
        channel.done.store(channel.seen, std::memory_order_seq_cst);
        channel.giver_sleep.Wake(channel.mutex, channel.giver_cv);
    }
}

/// `count` items in order, with pauses of up to `pause` turns between them; now and then the giver waits until all
/// are taken, and changes the way there when `both_ways`.
void Round(unsigned seed, u64 count, unsigned pause, unsigned spins, bool both_ways) {
    Channel channel;
    std::vector<std::unique_ptr<Item>> all;
    std::thread taker{[&] { Take(channel, seed + 1000, spins); }};
    std::minstd_rand random{seed};
    bool locked = false;
    u64 waits = 0;
    for (u64 number = 1; number <= count; ++number) {
        Item* item = channel.returned.TakeNewest();
        if (item) {
            // Given back, so nobody else looks at it any more.
            assert(item->number == Used && item->content[4] == Used);
        } else {
            item = all.emplace_back(std::make_unique<Item>()).get();
        }
        item->number = number;
        for (u64 i = 0; i < std::size(item->content); ++i) {
            item->content[i] = number * (i + 3);
        }
        if (locked) {
            bool wake;
            {
                std::scoped_lock lock{channel.mutex};
                channel.queue.push_back(item);
                wake = channel.taker_sleep.Asleep();
                channel.queued.store(channel.queue.size(), std::memory_order_release);
            }
            if (wake) {
                channel.taker_cv.notify_one();
            }
        } else {
            channel.items.Push(item);
            channel.wakes += channel.taker_sleep.Wake(channel.mutex, channel.taker_cv);
        }
        if (pause) {
            Pause(random() % pause);
        }
        if (random() % 97 == 0) {
            const auto taken = [&] {
                return channel.done.load(std::memory_order_seq_cst) == number;
            };
            for (unsigned i = random() % 2000; i > 0 && !taken(); --i) {
                Pause(1);
            }
            if (!taken()) {
                ++waits;
                std::unique_lock lock{channel.mutex};
                channel.giver_cv.wait(lock, [&] { return channel.giver_sleep.Look(taken); });
                channel.giver_sleep.Awake();
            }
            assert(channel.seen == number && channel.items.Empty() && channel.queue.empty());
            if (both_ways && random() % 3 == 0) {
                locked = !locked;
            }
        }
    }
    {
        std::scoped_lock lock{channel.mutex};
        channel.stop.store(true);
    }
    channel.taker_cv.notify_all();
    taker.join();
    assert(channel.seen == count && channel.items.Empty());
    // Every item came back exactly once.
    std::size_t back = 0;
    while (Item* item = channel.returned.TakeNewest()) {
        assert(item->number == Used);
        ++back;
    }
    assert(back == all.size());
    std::printf("  %llu items, %zu made, %llu batches, taker slept %llu times and was woken %llu, giver slept %llu\n",
                static_cast<unsigned long long>(count), all.size(),
                static_cast<unsigned long long>(channel.batches),
                static_cast<unsigned long long>(channel.taker_sleeps),
                static_cast<unsigned long long>(channel.wakes), static_cast<unsigned long long>(waits));
}

void SingleThread() {
    Vulkan::HandoverList<Item> list;
    Item items[4];
    assert(list.Empty() && !list.TakeAll() && !list.TakeNewest());
    for (Item& item : items) {
        list.Push(&item);
    }
    assert(!list.Empty());
    // One by one: the newest first.
    assert(list.TakeNewest() == &items[3]);
    // All: the oldest first.
    Item* item = list.TakeAll();
    for (int i = 0; i < 3; ++i, item = item->next_handed) {
        assert(item == &items[i]);
    }
    assert(!item && list.Empty());

    // A wake-up costs something only while the other side sleeps, and only once until it looks again.
    Vulkan::SleepFlag sleep;
    std::mutex mutex;
    std::condition_variable_any condition;
    assert(!sleep.Asleep() && !sleep.Wake(mutex, condition));
    assert(!sleep.Look([] { return false; }) && sleep.Asleep());
    assert(sleep.Wake(mutex, condition) && !sleep.Wake(mutex, condition));
    assert(sleep.Look([] { return true; }) && sleep.Asleep());
    sleep.Awake();
    assert(!sleep.Asleep());
}

} // namespace

int main() {
    // A hang (a lost wake-up) fails the test instead of blocking the test run.
    std::thread([] {
        std::this_thread::sleep_for(std::chrono::seconds(240));
        std::fprintf(stderr, "handover-list-test: a thread was never woken\n");
        std::_Exit(1);
    }).detach();
    SingleThread();
    unsigned seed = 1;
    // As fast as both can: long batches.
    Round(seed++, 1'000'000, 0, 200, false);
    // The taker sleeps at once whenever it finds nothing: nearly every item meets a taker that falls asleep or
    // wakes up.
    Round(seed++, 200'000, 400, 0, false);
    // Pauses about as long as the taker's spin: it falls asleep just as the next item comes.
    Round(seed++, 300'000, 800, 200, false);
    // The same with the locked queue in turn.
    Round(seed++, 200'000, 400, 0, true);
    Round(seed++, 300'000, 800, 200, true);
    std::printf("handover-list-test: ok\n");
    return 0;
}
