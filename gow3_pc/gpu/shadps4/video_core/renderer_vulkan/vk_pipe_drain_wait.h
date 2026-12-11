// SPDX-License-Identifier: GPL-2.0-or-later
// gow3 11 Dec 2026: stage A's sleep while it drains the two-stage draw pipeline (vk_draw_pipe.h).
//
// Drain waited for the draw recording thread in a pause loop, then in a std::this_thread::yield()
// loop. A Mac (Apple M5 Pro, the runtime under Rosetta 2) in an Uncharted 3 match spent 60-75% of
// the GPU command thread's time in such drains: ~80 a second of ~9 ms each, as the recording
// thread waited for the GPU. The yield loop counts as processor time, so that thread showed 80-90%
// of a core and 14-27 us per draw while it mostly waited. This puts stage A to
// sleep on the `consumed` counter instead; the recording thread wakes it once it has run every
// packet stage A published. Only who waits how changes: stage A goes on exactly when it did before
// (when `consumed` reaches its head), so no result changes.

#pragma once

#include <atomic>
#include <cstdint>
#include <cstdlib>
#ifdef _WIN32
#include <windows.h>
#endif

namespace Vulkan {

class PipeDrainWait {
public:
    /// GOW3_PIPE_DRAIN_SLEEP=1/0 turns the sleep on or off. Default: on on macOS (above), off
    /// elsewhere (a desktop drain is short and rare: 3% of the command thread on Windows).
    static bool Enabled() {
        static const bool on = [] {
            if (const char* env = std::getenv("GOW3_PIPE_DRAIN_SLEEP"); env && env[0]) {
                return env[0] == '1';
            }
#ifdef __APPLE__
            return true;
#else
            return false;
#endif
        }();
        return on;
    }

    /// Stage A: one sleep while `consumed` has not reached `target`. Returns after a wake, a change
    /// of `consumed` (Windows: also after 1 ms); the caller re-checks `consumed` in its loop.
    void Sleep(std::atomic<std::uint64_t>& consumed, std::uint64_t target) {
        waiting.store(true, std::memory_order_seq_cst);
        std::uint64_t seen = consumed.load(std::memory_order_seq_cst);
        if (seen != target) {
#ifdef _WIN32
            WaitOnAddress(&consumed, &seen, sizeof(seen), 1);
#else
            consumed.wait(seen, std::memory_order_seq_cst);
#endif
        }
        waiting.store(false, std::memory_order_relaxed);
    }

    /// Stage B, after `consumed.store(at, seq_cst)`: wakes a sleeping stage A once it has run every
    /// published packet (`at == published`), so a long drain costs one wake, not one per packet.
    /// Stage A drains to its head, which it has published before it drains, and sets `waiting`
    /// before it reads `consumed`; stage B stores `consumed` before it reads `waiting` (both
    /// sequentially consistent): either A sees the final value and does not sleep, or B sees A
    /// waiting and wakes it. `waiting` is read first: with no drain asleep, one load as before.
    void Wake(std::atomic<std::uint64_t>& consumed, std::uint64_t at,
              const std::atomic<std::uint64_t>& published) {
        if (waiting.load(std::memory_order_seq_cst) && at == published.load(std::memory_order_seq_cst)) {
#ifdef _WIN32
            WakeByAddressSingle(&consumed);
#else
            consumed.notify_one();
#endif
        }
    }

private:
    alignas(64) std::atomic<bool> waiting{false};
};

} // namespace Vulkan
