// Fences written by their last part (video_core/amdgpu/fence_parts.h, RunEventWriteEop) reach
// memory in the order they were issued, however the two threads that complete the parts
// interleave: the draw recording thread lands the readbacks in order, the Vulkan recording thread
// runs its signals in order. Fences without a readback have only the second part (the recorder
// fences).
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <functional>
#include <mutex>
#include <random>
#include <thread>
#include <vector>
#include "video_core/amdgpu/fence_parts.h"

namespace {

// A thread that runs its callbacks one after another in the order they were queued.
class InOrder {
public:
    explicit InOrder(unsigned seed) : rng(seed), worker([this] { Run(); }) {}
    ~InOrder() {
        {
            std::scoped_lock lock{mutex};
            closing = true;
        }
        cv.notify_one();
        worker.join();
    }
    void Push(std::function<void()> fn) {
        {
            std::scoped_lock lock{mutex};
            queue.push_back(std::move(fn));
        }
        cv.notify_one();
    }

private:
    void Run() {
        for (;;) {
            std::function<void()> fn;
            {
                std::unique_lock lock{mutex};
                cv.wait(lock, [this] { return closing || !queue.empty(); });
                if (queue.empty()) {
                    return;
                }
                fn = std::move(queue.front());
                queue.pop_front();
            }
            if (rng() % 4 == 0) {
                std::this_thread::sleep_for(std::chrono::microseconds(rng() % 50));
            }
            fn();
        }
    }
    std::minstd_rand rng;
    std::mutex mutex;
    std::condition_variable cv;
    std::deque<std::function<void()>> queue;
    bool closing = false;
    std::thread worker; // last: started once the members above exist
};

// The draw recording thread (this one) issues the fences and lands the readbacks, in order, at
// random points (BufferCache::CompleteReadbacks runs there: DeferUntilLastReadback and the landings
// share its queue without a lock). The recording thread's signals run on their own thread.
void Round(unsigned seed, int fences) {
    std::mutex written_mutex;
    std::vector<int> written;
    std::minstd_rand rng(seed);
    std::deque<std::function<void()>> landings; // the parts waiting for a readback, in order
    const auto land = [&landings] {
        auto part = std::move(landings.front());
        landings.pop_front();
        part();
    };
    {
        InOrder recorder(seed * 7 + 2);
        for (int i = 0; i < fences; ++i) {
            while (!landings.empty() && rng() % 3 == 0) {
                land();
            }
            const auto write = [&written_mutex, &written, i] {
                std::scoped_lock lock{written_mutex};
                written.push_back(i);
            };
            // RunEventWriteEop: with no fence waiting for a readback, a fence may take the recorder
            // path (no readback of its own) or follow a new readback; with one waiting, it always
            // queues behind the newest readback too.
            const unsigned kind = landings.empty() ? rng() % 2 : 1;
            if (kind == 0) { // a recorder fence: the copies before it only
                recorder.Push(write);
                continue;
            }
            const auto part = AmdGpu::FenceAfterParts(2, write);
            landings.push_back(part);
            if (rng() % 8 == 0) {
                std::this_thread::sleep_for(std::chrono::microseconds(rng() % 30));
            }
            recorder.Push(part);
        }
        while (!landings.empty()) {
            land();
        }
    } // the recording thread finishes its queue
    assert(static_cast<int>(written.size()) == fences);
    for (int i = 0; i < fences; ++i) {
        if (written[i] != i) {
            std::fprintf(stderr, "seed %u: fence %d written in place of %d\n", seed, written[i], i);
            assert(false);
        }
    }
}

} // namespace

int main() {
    // one part: runs at the first call, never again
    int runs = 0;
    const auto once = AmdGpu::FenceAfterParts(1, [&runs] { ++runs; });
    once();
    assert(runs == 1);
    // two parts: only the second call writes
    const auto two = AmdGpu::FenceAfterParts(2, [&runs] { ++runs; });
    two();
    assert(runs == 1);
    two();
    assert(runs == 2);
    for (unsigned seed = 1; seed <= 200; ++seed) {
        Round(seed, 300);
    }
    std::printf("fence-parts-test: ok\n");
    return 0;
}
