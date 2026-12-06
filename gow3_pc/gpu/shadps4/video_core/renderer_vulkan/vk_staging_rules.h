// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <bit>
#include <cstdint>
#include <span>

// Rules of the staging pool's large buffers (vk_staging_buffer_pool.cpp), over plain numbers so
// they can be tested without a GPU.
namespace Vulkan {

/// The size a new large staging buffer gets for a request: rounded up to a quarter of the
/// request's power of two (at least 64 KiB), so close sizes share buffers.
inline uint64_t StagingAllocationSize(uint64_t size) {
    const uint64_t step = std::max<uint64_t>(std::bit_floor(size) / 4, uint64_t{64} << 10);
    return (size + step - 1) / step * step;
}

/// Whether a free large buffer of `entry_size` bytes may serve a request of `size` bytes. Video
/// memory (and every type when the host keep rule is off) takes buffers up to 1.25 x the
/// request; host memory with the keep rule on takes up to 2 x the request, so the two buffers
/// made at start (32 and 64 MiB) serve every request from just over 16 MiB to 64 MiB. A buffer
/// of the request's allocation size always fits.
inline bool StagingLargeFits(uint64_t entry_size, uint64_t size, bool host_keep) {
    const uint64_t limit =
        std::max(host_keep ? size * 2 : size + size / 4, StagingAllocationSize(size));
    return entry_size >= size && entry_size <= limit;
}

/// One large staging buffer of a memory type, as the trim rule sees it.
struct StagingTrimEntry {
    uint64_t size = 0;
    uint64_t last_used_frame = 0;
    bool held = false;     ///< taken by a deferred request that is not given back yet
    bool gpu_done = false; ///< the GPU finished its last use
    bool permanent = false; ///< made at start: counted, never given back
    bool free = false;     ///< out: the buffer is given back
};

/// Chooses which large buffers of one memory type are given back at frame `frame`. Only idle
/// ones can go (not held, GPU done, unused for `idle_frames` or more). With `keep_bytes` 0 all of
/// them go. Otherwise they go oldest first only while the type's large buffers together are over
/// `keep_bytes`: those that fit under it stay however long they have been idle. A permanent one
/// never goes, so a big one-off buffer cannot push the start buffers out.
inline void ChooseStagingToFree(std::span<StagingTrimEntry> entries, uint64_t frame,
                                uint64_t idle_frames, uint64_t keep_bytes) {
    uint64_t total = 0;
    for (StagingTrimEntry& entry : entries) {
        entry.free = false;
        total += entry.size;
    }
    const auto idle = [&](const StagingTrimEntry& entry) {
        return !entry.permanent && !entry.held && entry.gpu_done &&
               frame - entry.last_used_frame >= idle_frames;
    };
    if (keep_bytes == 0) {
        for (StagingTrimEntry& entry : entries) {
            entry.free = idle(entry);
        }
        return;
    }
    while (total > keep_bytes) {
        StagingTrimEntry* oldest = nullptr;
        for (StagingTrimEntry& entry : entries) {
            if (!entry.free && idle(entry) &&
                (!oldest || entry.last_used_frame < oldest->last_used_frame)) {
                oldest = &entry;
            }
        }
        if (!oldest) {
            break;
        }
        oldest->free = true;
        total -= oldest->size;
    }
}

} // namespace Vulkan
