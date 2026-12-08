// SPDX-License-Identifier: GPL-2.0-or-later
// gow3: small read-only guest buffers (constants) copied by the GPU command thread (stage A of
// the draw pipeline, vk_draw_pipe.h) into this ring, so the draw recording thread only binds
// them. Positions are monotonic byte counts; a region is reused once the submission that
// recorded its last draw has completed on the GPU. Stage B stamps each packet it records with
// the submission tick (Stamp), stage A retires stamps whose tick the GPU has passed.

#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <optional>

#include "gow3_toggles.h"
#include "common/assert.h"
#include "common/types.h"
#include "video_core/buffer_cache/buffer.h"
#include "video_core/renderer_vulkan/vk_ring_reuse.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"

namespace Vulkan {

/// gow3 8 Dec 2026 (#191): GOW3_RING_REUSE=0 copies every constant buffer again, as before (no
/// reuse of identical recent copies, vk_ring_reuse.h). While running, toggle bit 56
/// (Gow3Toggle::ConstantRingReuse) stops reusing.
inline bool RingReuseWanted() {
    static const bool wanted = [] {
        const char* env = std::getenv("GOW3_RING_REUSE");
        return !(env && env[0] == '0');
    }();
    return wanted;
}

class ConstantRing {
public:
    /// 32 MiB as before, and the bytes kept for reused copies (RingReuse::Window).
    static constexpr u64 Capacity = (32ull << 20) + RingReuse::Window;

    ConstantRing(const Instance& instance, Scheduler& scheduler_)
        : scheduler{scheduler_},
          buffer{instance, 0, Capacity, VideoCore::MemoryType::Stream, "gow3 constant ring"},
          // Reuse compares with the ring's bytes: not when reading them is slow (write-combined
          // video memory, GOW3_STREAM_MEMORY=device or host).
          reserve{RingReuseWanted() && buffer.is_cached ? RingReuse::Window : 0} {
        ASSERT(!buffer.mapped_data.empty());
        std::printf("Constant ring: reuse of identical copies %s\n",
                    reserve                ? "on (GOW3_RING_REUSE=0 turns it off)"
                    : !RingReuseWanted()   ? "off (GOW3_RING_REUSE=0)"
                                           : "off (ring memory not cached)");
        std::fflush(stdout);
    }

    /// Stage A: the ring offset of a recent copy of `size` bytes from `key` (RingReuse::Key) that
    /// equal `bytes`, or nullopt (then Allocate, copy and NoteCopy).
    std::optional<u64> FindCopy(u64 key, u64 size, const void* bytes) {
        if (!reserve || Gow3Toggle::Disabled(Gow3Toggle::ConstantRingReuse)) {
            return std::nullopt;
        }
        const auto offset = reuse.Find(key, size, bytes, position, buffer.mapped_data.data(),
                                       Capacity);
        Gow3Stats::ring_reused.store(reuse.reused, std::memory_order_relaxed);
        Gow3Stats::ring_reused_bytes.store(reuse.reused_bytes, std::memory_order_relaxed);
        Gow3Stats::ring_reuse_changed.store(reuse.changed, std::memory_order_relaxed);
        return offset;
    }
    /// Stage A, after copying `size` bytes from `key` into the latest allocation.
    void NoteCopy(u64 key, u64 size) {
        if (reserve) {
            reuse.Note(key, size, position - size);
        }
    }

    [[nodiscard]] vk::Buffer Handle() const noexcept {
        return buffer.Handle();
    }

    /// Stage A: `size` bytes at `alignment`; returns the ring offset, or nullopt when the ring is
    /// still in use by the GPU (the caller leaves the binding to stage B).
    std::optional<u64> Allocate(u64 size, u64 alignment) {
        const u64 at = RingPlace(position, size, alignment, Capacity);
        const auto in_use = [&] { return RingRegionInUse(at + size, Capacity, retired, reserve); };
        Gow3Stats::Bump(Gow3Stats::ring_allocations);
        if (in_use()) {
            Retire();
            if (in_use()) {
                Gow3Stats::Bump(Gow3Stats::ring_failed);
                return std::nullopt;
            }
        }
        position = at + size;
        return at % Capacity;
    }

    [[nodiscard]] u8* Data(u64 offset) noexcept {
        return buffer.mapped_data.data() + offset;
    }
    /// The ring's buffer (late-constant refresh, vk_rasterizer.cpp).
    [[nodiscard]] VideoCore::Buffer& Storage() noexcept {
        return buffer;
    }

    /// Stage A, after writing: makes the bytes visible to the GPU.
    void Flush(u64 offset, u64 size) {
        buffer.Flush(offset, size);
    }

    /// Stage A: the position the next packet's allocations end at.
    [[nodiscard]] u64 Position() const noexcept {
        return position;
    }

    /// Stage B, after recording a packet whose allocations end at `end`. Stamps of one
    /// submission tick are merged: only the last end per tick is published.
    void Stamp(u64 end) {
        const u64 tick = scheduler.CurrentTick();
        if (end == pending_end) {
            // gow3 4 Nov 2026: a full ring stops moving (every allocation fails), so the same end
            // comes again and again. Its region must still be published once a later tick
            // records, or it never retires and the ring stays full for the rest of the session
            // (every constant then bound by stage B, a GPU query per try).
            // GOW3_RING_STALL_FIX=0: as before.
            static const bool fix = [] {
                const char* env = std::getenv("GOW3_RING_STALL_FIX");
                return !(env && env[0] == '0');
            }();
            if (fix && tick != pending_tick && pending_end != last_published) {
                Publish(pending_end, pending_tick);
                pending_tick = tick;
                Gow3Stats::ring_stall_publishes.fetch_add(1, std::memory_order_relaxed);
            }
            return;
        }
        if (tick != pending_tick && pending_end != last_published) {
            Publish(pending_end, pending_tick);
        }
        pending_end = end;
        pending_tick = tick;
    }

private:
    void Publish(u64 end, u64 tick) {
        const u64 at = stamps_head.load(std::memory_order_relaxed);
        if (at - stamps_tail.load(std::memory_order_acquire) >= stamps.size()) {
            return; // full: this region retires with a later stamp
        }
        stamps[at % stamps.size()] = {end, tick};
        stamps_head.store(at + 1, std::memory_order_release);
        last_published = end;
    }

    void Retire() {
        auto* semaphore = scheduler.GetWorkSemaphore();
        // gow3 4 Nov 2026: Refresh asks the driver for the GPU's progress (a system call). While
        // the GPU is behind, every allocation comes here: the oldest stamp is first checked
        // against the progress already known, and the driver is asked at most every 20 us.
        // GOW3_RING_RETIRE_THROTTLE=0: a query every time, as before.
        static const bool throttle = [] {
            const char* env = std::getenv("GOW3_RING_RETIRE_THROTTLE");
            return !(env && env[0] == '0');
        }();
        const u64 tail = stamps_tail.load(std::memory_order_relaxed);
        const bool known_free = tail < stamps_head.load(std::memory_order_acquire) &&
                                semaphore->IsFree(stamps[tail % stamps.size()].tick);
        const auto now = std::chrono::steady_clock::now();
        if (!throttle || (!known_free && now - last_refresh >= std::chrono::microseconds(20))) {
            semaphore->Refresh();
            last_refresh = now;
            Gow3Stats::Bump(Gow3Stats::ring_queries);
        }
        u64 at = stamps_tail.load(std::memory_order_relaxed);
        const u64 head = stamps_head.load(std::memory_order_acquire);
        while (at < head && semaphore->IsFree(stamps[at % stamps.size()].tick)) {
            retired = stamps[at % stamps.size()].end;
            ++at;
        }
        stamps_tail.store(at, std::memory_order_release);
    }

    struct StampEntry {
        u64 end;
        u64 tick;
    };
    Scheduler& scheduler;
    VideoCore::Buffer buffer;
    const u64 reserve;    ///< RingReuse::Window with reuse, else 0
    RingReuse reuse;      ///< stage A
    u64 position = 0;     ///< stage A
    u64 retired = 0;      ///< stage A: the GPU is done with everything before this
    std::chrono::steady_clock::time_point last_refresh{}; ///< stage A
    u64 pending_end = 0, pending_tick = 0, last_published = 0; ///< stage B
    std::array<StampEntry, 1024> stamps{};
    alignas(64) std::atomic<u64> stamps_head{0}; ///< stage B writes
    alignas(64) std::atomic<u64> stamps_tail{0}; ///< stage A reads
};

} // namespace Vulkan
