// SPDX-License-Identifier: GPL-2.0-or-later
// gow3 8 Dec 2026 (GitHub #191): constant ring copies reused. Busy scenes (Uncharted 1, the ruins
// of the first puzzle: ~5,000 draws a frame) copy ~4.6 constant buffers per draw into the
// constant ring (vk_constant_ring.h) on the GPU command thread, which limits the frame rate there;
// many draws read the same guest range (per-view and per-pass constants). A copy whose source
// still holds exactly the bytes of a recent copy of the same range binds that copy instead.
//
// Exact: the earlier copy is compared byte for byte with the guest bytes the new copy would take,
// at the moment it would take them, so the GPU reads the same bytes either way. The ring keeps
// those bytes until every draw reading them is done: a copy is reused only within Window bytes of
// ring allocations after it, and the ring keeps Window bytes more than the GPU has finished with
// (RingRegionInUse). Why that suffices: a draw reusing the copy at ring position p is built at
// position q <= p + Window. An allocation may overwrite p only once the GPU has finished every
// packet up to a position past p + Window >= q; packets built before that draw end at or before
// q, so a packet built with or after it is done, and the draw with it (tests/test_ring_reuse.cpp
// checks this with a model of the ring).
#pragma once

#include <array>
#include <cstring>
#include <optional>

#include "common/types.h"

namespace Vulkan {

/// The monotonic ring position of an allocation of `size` bytes at `alignment` after `position`:
/// aligned, and at the ring start when it would not fit before the end.
[[nodiscard]] constexpr u64 RingPlace(u64 position, u64 size, u64 alignment,
                                      u64 capacity) noexcept {
    u64 at = (position + alignment - 1) & ~(alignment - 1);
    if (at % capacity + size > capacity) {
        at += capacity - at % capacity;
    }
    return at;
}

/// Whether an allocation ending at monotonic ring position `end` would overwrite bytes the GPU may
/// still read: the GPU is done with everything before `retired`, and `reserve` bytes before that
/// are kept for reused copies (RingReuse::Window; 0 without reuse).
[[nodiscard]] constexpr bool RingRegionInUse(u64 end, u64 capacity, u64 retired,
                                             u64 reserve) noexcept {
    return end > capacity && end - capacity + reserve > retired;
}

/// memcmp(a, b, size) == 0, 64 bytes a step (Windows' memcmp, which also orders the bytes, took
/// twice as long for constant buffers of 64 B - 4 KiB).
[[nodiscard]] inline bool BytesEqual(const u8* a, const u8* b, u64 size) noexcept {
    u64 i = 0;
    for (; i + 64 <= size; i += 64) {
        u64 x[8], y[8];
        std::memcpy(x, a + i, 64);
        std::memcpy(y, b + i, 64);
        u64 diff = 0;
        for (u32 w = 0; w < 8; ++w) {
            diff |= x[w] ^ y[w];
        }
        if (diff) {
            return false;
        }
    }
    for (; i + 8 <= size; i += 8) {
        u64 x, y;
        std::memcpy(&x, a + i, 8);
        std::memcpy(&y, b + i, 8);
        if (x != y) {
            return false;
        }
    }
    for (; i < size; ++i) {
        if (a[i] != b[i]) {
            return false;
        }
    }
    return true;
}

/// Stage A only (no locks): recent ring copies by source, in a small direct-mapped table.
class RingReuse {
public:
    /// Ring bytes after a copy within which it is reused (and kept by the ring's reserve).
    static constexpr u64 Window = 2ull << 20;
    static constexpr u32 NumEntries = 2048;

    /// Key of a guest range (its address) or of a host buffer (`host`: flattened user data).
    [[nodiscard]] static constexpr u64 Key(u64 address, bool host) noexcept {
        return (address << 1) | (host ? 1 : 0);
    }

    /// The ring offset of an earlier copy of `size` bytes from `key` that equal `bytes`, when it
    /// lies within Window of the ring position `position` (monotonic). `ring` and `capacity`: the
    /// ring's mapped bytes.
    [[nodiscard]] std::optional<u64> Find(u64 key, u64 size, const void* bytes, u64 position,
                                          const u8* ring, u64 capacity) noexcept {
        const Entry& entry = entries[Slot(key, size)];
        if (entry.key != key || entry.size != size || entry.position + Window < position) {
            return std::nullopt;
        }
        const u64 offset = entry.position % capacity;
        if (!BytesEqual(ring + offset, static_cast<const u8*>(bytes), size)) {
            ++changed;
            return std::nullopt;
        }
        ++reused;
        reused_bytes += size;
        return offset;
    }

    /// A copy of `size` bytes from `key` now at monotonic ring position `position`.
    void Note(u64 key, u64 size, u64 position) noexcept {
        entries[Slot(key, size)] = {key, position, size};
    }

    /// Statistics (stage A writes, the frame stats read them now and then).
    u64 reused = 0, reused_bytes = 0, changed = 0;

private:
    struct Entry {
        u64 key = 0;
        u64 position = 0;
        u64 size = 0; ///< 0: empty (ring copies are never empty)
    };

    [[nodiscard]] static u32 Slot(u64 key, u64 size) noexcept {
        const u64 h = (key ^ (size << 40)) * 0x9e3779b97f4a7c15ull;
        return static_cast<u32>(h >> 53) & (NumEntries - 1);
    }

    std::array<Entry, NumEntries> entries{};
};

} // namespace Vulkan
