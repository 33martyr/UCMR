// Stage A's sleep in the draw pipeline's drain (video_core/renderer_vulkan/vk_pipe_drain_wait.h):
// a producer publishes packets, a consumer runs them one by one (storing `consumed`, then Wake),
// and the producer drains (spins briefly, then sleeps) after every batch. Every drain must end
// once the consumer has run the whole batch, never earlier and never hang: the wake comes only
// when the consumer catches up, so a lost wake would show as a hang (the watchdog fails the test).
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <thread>
#include "video_core/renderer_vulkan/vk_pipe_drain_wait.h"

namespace {

struct Pipe {
    std::atomic<std::uint64_t> published{0};
    std::atomic<std::uint64_t> consumed{0};
    std::atomic<bool> stop{false};
    Vulkan::PipeDrainWait wait;
};

// One round: `batches` batches of up to `max_batch` packets; the consumer takes `work_ns` per
// packet (with jitter), the producer drains after each batch, spinning `spins` times first.
void Round(unsigned seed, int batches, int max_batch, int work_ns, unsigned spins) {
    Pipe pipe;
    std::thread consumer([&pipe, seed, work_ns] {
        std::mt19937 rng(seed);
        std::uint64_t at = 0;
        while (!pipe.stop.load(std::memory_order_acquire)) {
            const std::uint64_t available = pipe.published.load(std::memory_order_acquire);
            if (available == at) {
                std::this_thread::yield();
                continue;
            }
            if (work_ns) {
                const auto until = std::chrono::steady_clock::now() +
                                   std::chrono::nanoseconds(work_ns / 2 + rng() % (work_ns + 1));
                while (std::chrono::steady_clock::now() < until) {
                }
            }
            ++at;
            pipe.consumed.store(at, std::memory_order_seq_cst);
            pipe.wait.Wake(pipe.consumed, at, pipe.published);
        }
    });
    std::mt19937 rng(seed * 7 + 1);
    std::uint64_t head = 0;
    for (int b = 0; b < batches; ++b) {
        const int n = 1 + int(rng() % unsigned(max_batch));
        for (int i = 0; i < n; ++i) {
            ++head;
            pipe.published.store(head, std::memory_order_seq_cst);
        }
        for (unsigned s = 0; pipe.consumed.load(std::memory_order_acquire) != head; ++s) {
            if (s >= spins) {
                pipe.wait.Sleep(pipe.consumed, head);
            }
        }
        // The drain ended with every packet run, and the consumer never runs past the head.
        assert(pipe.consumed.load() == head);
    }
    pipe.stop.store(true, std::memory_order_release);
    consumer.join();
    assert(pipe.consumed.load() == head);
}

} // namespace

int main() {
    // A hang (a lost wake) fails the test instead of blocking the test run.
    std::thread([] {
        std::this_thread::sleep_for(std::chrono::seconds(60));
        std::fprintf(stderr, "pipe-drain-wait-test: a drain hung (lost wake)\n");
        std::_Exit(1);
    }).detach();
    unsigned seed = 1;
    // Sleep at once (no spin): every drain that waits goes through Sleep/Wake.
    for (int r = 0; r < 20; ++r) {
        Round(seed++, 2000, 4, 0, 0);
    }
    // Packets that take a while: drains sleep through several consumer steps.
    for (int r = 0; r < 10; ++r) {
        Round(seed++, 300, 16, 20000, 0);
    }
    // The spin first, as in DrawPipe::Drain.
    for (int r = 0; r < 10; ++r) {
        Round(seed++, 2000, 8, 2000, 4096);
    }
    std::printf("pipe-drain-wait-test: ok\n");
    return 0;
}
