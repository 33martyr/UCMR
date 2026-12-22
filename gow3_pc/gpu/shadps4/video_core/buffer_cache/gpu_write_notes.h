// SPDX-License-Identifier: GPL-2.0-or-later
// gow3 9 Dec 2026: short cuts for the notes the buffer cache takes of every GPU write
// (BufferCache::GpuRangesAdd). Uncharted 3 multiplayer runs ~1,450 small compute jobs a frame,
// each writing 1-4 ranges; noting them took 7.5% of the draw recording thread on a 6-core
// laptop, where that thread was 75-93% busy. Both short cuts skip work whose result is
// already there, so the notes stay exactly the same (tests/test_gpu_write_notes.cpp checks
// them against a model). How often they apply depends on the game: GOW3_AB_TEST=1 counts it.
#pragma once

#include <array>
#include <memory>
#include <optional>
#include <unordered_map>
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

    /// gow3 22 Dec 2026: the same in the place of a kept interval that is part of the new one, so
    /// writes that follow one another take one entry and do not push the others out.
    void Grow(u64 lo, u64 hi) noexcept {
        for (auto& span : spans) {
            if (lo <= span.first && span.second <= hi) {
                span = {lo, hi};
                return;
            }
        }
        Keep(lo, hi);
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

/// gow3 9 Dec 2026: page number -> scheduler tick of the newest small GPU write into it, in
/// blocks of 4096 pages (16 MiB of addresses) with a slot per page. std::unordered_map's
/// insert-or-assign took 3.7% of the draw recording thread in Uncharted 3 (a division by the
/// bucket count and a node walk on every miss of PageNotes); a write's pages share a block here,
/// and Set keeps the block it used last. A slot holds tick + 1, so 0 means "no tick".
class PageTicks {
public:
    [[nodiscard]] std::optional<u64> Find(u64 page) const {
        const auto it = blocks.find(page >> BlockBits);
        if (it == blocks.end()) {
            return std::nullopt;
        }
        const u64 slot = it->second->slots[page & BlockMask];
        return slot ? std::optional<u64>{slot - 1} : std::nullopt;
    }

    void Set(u64 page, u64 tick) {
        const u64 key = page >> BlockBits;
        if (key != last_key || !last_block) {
            auto& block = blocks[key];
            if (!block) {
                block = std::make_unique<Block>();
            }
            last_key = key;
            last_block = block.get();
        }
        u64& slot = last_block->slots[page & BlockMask];
        used += slot == 0;
        last_block->used += slot == 0;
        slot = tick + 1;
    }

    /// Removes every entry with pred(page, tick) true; returns how many.
    template <typename Pred>
    size_t EraseIf(Pred&& pred) {
        size_t erased = 0;
        for (auto it = blocks.begin(); it != blocks.end();) {
            Block& block = *it->second;
            for (u64 i = 0; i < block.slots.size(); ++i) {
                u64& slot = block.slots[i];
                if (slot && pred((it->first << BlockBits) | i, slot - 1)) {
                    slot = 0;
                    --block.used;
                    ++erased;
                }
            }
            if (block.used == 0) {
                if (last_block == &block) {
                    last_block = nullptr;
                }
                it = blocks.erase(it);
            } else {
                ++it;
            }
        }
        used -= erased;
        return erased;
    }

    [[nodiscard]] size_t Size() const noexcept {
        return used;
    }

private:
    static constexpr u32 BlockBits = 12;
    static constexpr u64 BlockMask = (u64{1} << BlockBits) - 1;
    struct Block {
        std::array<u64, size_t{1} << BlockBits> slots{};
        u32 used = 0;
    };
    std::unordered_map<u64, std::unique_ptr<Block>> blocks;
    u64 last_key = 0;
    Block* last_block = nullptr; ///< blocks[last_key], or nullptr
    size_t used = 0;
};

} // namespace VideoCore
