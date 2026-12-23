// SPDX-License-Identifier: GPL-2.0-or-later
// gow3 22 Dec 2026: stretches of buffers that hold no access the game's next compute write has to
// wait for (Runtime::IsDispatchWriteHazard). Uncharted 3 skins its crowds with ~1,680 dispatches a
// frame, 97% of them in runs of one shader whose dispatches write slices that follow one another
// in memory. Each written view asked up to four trees of tracked ranges for its slice (3.6% of the
// draw recording thread); one such look-up also tells how far the free stretch around the slice
// goes, and the slices after it are answered from that.
// The owner calls Cut for every access it adds to what the look-up counts and Clear when it counts
// more (Runtime::NoteGameWait), so a kept stretch is free at any time (tests/test_free_extents.cpp
// checks that against the trees).
#pragma once

#include <algorithm>
#include <array>

#include "common/types.h"

namespace Vulkan {

class FreeExtents {
public:
    /// Whether [start, end] (start <= end) lies in a kept stretch of `resource`.
    [[nodiscard]] bool Holds(u64 resource, u64 start, u64 end) noexcept {
        if (!used) {
            return false;
        }
        for (Extent& extent : extents) {
            if (extent.resource == resource && extent.lo <= start && end <= extent.hi) {
                extent.at = start;
                return true;
            }
        }
        return false;
    }

    /// [lo, hi] of `resource` (not 0) holds no such access; `at` is where it was looked up.
    void Keep(u64 resource, u64 lo, u64 hi, u64 at) noexcept {
        extents[next++ % extents.size()] = {resource, lo, hi, at};
        used = true;
    }

    /// An access to [start, end] of `resource` was added. A stretch around it keeps the side the
    /// look-ups are on: the upper one when the last of them was in the added range or above it (a
    /// run of slices goes on there), else the lower one.
    void Cut(u64 resource, u64 start, u64 end) noexcept {
        if (!used) {
            return;
        }
        for (Extent& extent : extents) {
            if (extent.resource != resource || end < extent.lo || extent.hi < start) {
                continue;
            }
            const bool below = extent.lo < start;
            const bool above = end < extent.hi;
            if (above && (extent.at >= start || !below)) {
                extent.lo = end + 1;
                extent.at = std::max(extent.at, extent.lo);
            } else if (below) {
                extent.hi = start - 1;
                extent.at = std::min(extent.at, extent.hi);
            } else {
                extent = {};
            }
        }
    }

    void Clear() noexcept {
        if (used) {
            extents.fill({});
            used = false;
        }
    }

private:
    struct Extent {
        u64 resource = 0; ///< 0: none
        u64 lo = 0, hi = 0;
        u64 at = 0; ///< start of the last look-up answered here
    };
    std::array<Extent, 8> extents{};
    u32 next = 0;
    bool used = false; ///< some stretch was kept since the last Clear
};

} // namespace Vulkan
