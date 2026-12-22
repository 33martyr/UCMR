// SPDX-License-Identifier: GPL-2.0-or-later
// gow3 22 Dec 2026: overlap tests against the pieces of a readback. A readback of small GPU writes
// has up to a few hundred pieces. Put in order once, when it is queued, a binary search answers
// what a pass over all of them did. Free of the cache, so that tests/test_landing_ranges.cpp can
// compare these with the plain loops they stand for.
#pragma once

#include <algorithm>
#include <span>
#include <utility>

#include "common/types.h"

namespace VideoCore {

/// Address and size in bytes.
using AddressRange = std::pair<VAddr, u64>;

/// True when the ranges are in address order and none is empty or overlaps the next one (they may
/// touch): what OverlapsInOrder needs.
[[nodiscard]] inline bool InOrder(std::span<const AddressRange> ranges) noexcept {
    for (size_t i = 0; i < ranges.size(); ++i) {
        if (ranges[i].second == 0 ||
            (i != 0 && ranges[i].first < ranges[i - 1].first + ranges[i - 1].second)) {
            return false;
        }
    }
    return true;
}

/// Whether [lo, hi), which is not empty, shares a byte with one of the ranges (InOrder ones).
[[nodiscard]] inline bool OverlapsInOrder(std::span<const AddressRange> ranges, VAddr lo,
                                          VAddr hi) noexcept {
    // Ranges in order end in order too: the first one that ends after `lo` decides.
    const auto it = std::partition_point(ranges.begin(), ranges.end(), [lo](const AddressRange& range) {
        return range.first + range.second <= lo;
    });
    return it != ranges.end() && it->first < hi;
}

/// Puts the ranges in order: sorted by address, overlapping ones joined, empty ones left out.
template <typename Ranges>
void PutInOrder(Ranges& ranges) {
    std::sort(ranges.begin(), ranges.end());
    size_t count = 0;
    for (size_t i = 0; i < ranges.size(); ++i) {
        const auto [address, size] = ranges[i];
        if (size == 0) {
            continue;
        }
        if (count != 0 && address < ranges[count - 1].first + ranges[count - 1].second) {
            auto& last = ranges[count - 1];
            last.second = std::max(last.first + last.second, address + size) - last.first;
            continue;
        }
        ranges[count++] = {address, size};
    }
    ranges.resize(count);
}

/// Clears every entry (`address`, `size`; size 0: unused) that shares a byte with one of the ranges
/// (InOrder ones), as a pass over all entries for each range did.
template <typename Entries>
void ClearOverlapping(Entries& entries, std::span<const AddressRange> ranges) {
    if (ranges.empty()) {
        return;
    }
    const VAddr lo = ranges.front().first;
    const VAddr hi = ranges.back().first + ranges.back().second;
    for (auto& entry : entries) {
        if (entry.size && entry.address < hi && lo < entry.address + entry.size &&
            OverlapsInOrder(ranges, entry.address, entry.address + entry.size)) {
            entry = {};
        }
    }
}

} // namespace VideoCore
