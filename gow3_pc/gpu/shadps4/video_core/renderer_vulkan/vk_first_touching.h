// SPDX-License-Identifier: GPL-2.0-or-later
// gow3 22 Dec 2026: the scan of Rasterizer::NotePendingGpuWrite for the first noted range that a new
// one touches, mostly without the scan. Dispatches write their outputs one behind the other: the
// range is nearly always one of the few that grew last, behind a hundred others in the list.
// tests/test_first_touching.cpp compares it with the plain scan.
#pragma once

#include <algorithm>
#include <array>

#include "common/types.h"

namespace Vulkan {

/// Hints for a list of ranges ([begin, end) each), which may touch each other. A hint is a range of
/// the list and the room around it: no range before it in the list reaches into that. So a new range
/// within the room that touches the hint's range touches none before it, and a scan from the start
/// would end there, too.
class FirstTouching {
public:
    FirstTouching() {
        Clear();
    }

    /// The index of the first of `ranges` that shares a byte with [begin, end) or adjoins it;
    /// ranges.size() if none does (the caller appends the new range then).
    template <class Ranges>
    [[nodiscard]] u32 Find(const Ranges& ranges, VAddr begin, VAddr end) noexcept {
        const u32 size = static_cast<u32>(ranges.size());
        for (const Hint& hint : hints) {
            if (hint.index < size && begin > hint.room_begin && end < hint.room_end &&
                begin <= ranges[hint.index].end && ranges[hint.index].begin <= end) {
                return hint.index;
            }
        }
        Hint found{0, 0, ~VAddr{0}};
        for (; found.index < size; ++found.index) {
            const auto& range = ranges[found.index];
            if (range.end < begin) {
                found.room_begin = std::max(found.room_begin, range.end);
            } else if (range.begin > end) {
                found.room_end = std::min(found.room_end, range.begin);
            } else {
                break;
            }
        }
        hints[next++ % hints.size()] = found;
        return found.index;
    }

    /// The range at `index` grew: it is kept out of the room of the hints behind it.
    template <class Ranges>
    void Grown(const Ranges& ranges, u32 index) noexcept {
        const auto& grown = ranges[index];
        for (Hint& hint : hints) {
            if (hint.index <= index || hint.index >= ranges.size()) {
                continue;
            }
            if (grown.end <= ranges[hint.index].begin) {
                hint.room_begin = std::max(hint.room_begin, grown.end);
            } else if (grown.begin >= ranges[hint.index].end) {
                hint.room_end = std::min(hint.room_end, grown.begin);
            } else {
                hint.index = ~0u;
            }
        }
    }

    /// Ranges were taken out of the list.
    void Clear() noexcept {
        for (Hint& hint : hints) {
            hint.index = ~0u;
        }
    }

private:
    struct Hint {
        u32 index = ~0u;
        VAddr room_begin = 0, room_end = 0;
    };
    std::array<Hint, 4> hints;
    u32 next = 0;
};

} // namespace Vulkan
