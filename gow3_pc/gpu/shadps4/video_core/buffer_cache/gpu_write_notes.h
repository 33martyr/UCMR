// SPDX-License-Identifier: GPL-2.0-or-later
// gow3 9 Dec 2026: short cuts for the notes the buffer cache takes of every GPU write
// (BufferCache::GpuRangesAdd). Uncharted 3 multiplayer runs ~1,450 small compute jobs a frame,
// each writing 1-4 ranges; noting them took 7.5% of the draw recording thread on a 6-core
// laptop, where that thread was 75-93% busy. Both short cuts skip work whose result is
// already there, so the notes stay exactly the same (tests/test_gpu_write_notes.cpp checks
// them against a model). How often they apply depends on the game: GOW3_AB_TEST=1 counts it.
#pragma once

#include <array>
#include <utility>

#include "common/types.h"

namespace VideoCore {

/// Intervals of a set of ranges that recent adds ended up in. Where the writes of a frame lie in
/// a few large intervals of the set of GPU-written ranges, a range inside a kept interval is in
/// the set already and adding it would change nothing. The owner calls Drop for everything it
/// takes out of the set; a set that only grows otherwise keeps every kept interval whole.
class KeptSpans {
public:
    /// Whether [address, address + size) lies in a kept interval.
    [[nodiscard]] bool Holds(u64 address, u64 size) const noexcept {
        for (const auto& [lo, hi] : spans) {
            if (lo <= address && address + size <= hi) {
                return true;
            }
        }
        return false;
    }

    /// [lo, hi) is whole in the set now.
    void Keep(u64 lo, u64 hi) noexcept {
        spans[next++ % spans.size()] = {lo, hi};
    }

    /// [address, end) leaves the set.
    void Drop(u64 address, u64 end) noexcept {
        for (auto& span : spans) {
            if (span.first < end && address < span.second) {
                span = {};
            }
        }
    }

private:
    std::array<std::pair<u64, u64>, 8> spans{}; ///< {0, 0}: empty
    u32 next = 0;
};

/// The newest tick noted per page, for a map that takes `map[page] = tick` with ticks that never
/// go back: a page last noted with the current tick already has it in the map. The owner calls
/// Clear when it removes entries from the map.
class PageNotes {
public:
    /// True when `page` was noted with `tick` (the map write can be skipped); else remembers it.
    [[nodiscard]] bool Noted(u64 page, u64 tick) noexcept {
        auto& note = notes[page & (notes.size() - 1)];
        if (note.page == page && note.tick == tick) {
            return true;
        }
        note = {page, tick};
        return false;
    }

    void Clear() noexcept {
        notes.fill({});
    }

private:
    struct Note {
        u64 page = ~u64{0};
        u64 tick = 0;
    };
    std::array<Note, 4096> notes{};
};

} // namespace VideoCore
