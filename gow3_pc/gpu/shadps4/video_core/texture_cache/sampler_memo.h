// SPDX-License-Identifier: GPL-2.0-or-later
// gow3 9 Dec 2026: repeated sampler lookups answered without the hash and the lock.
// TextureCache::GetSampler runs once per sampler slot of every draw and dispatch on the draw
// recording thread: a hash of the descriptor, the sampler mutex, a map lookup and a touch of the
// entry's age. A frame uses a handful of different samplers, so nearly every call asks for one this
// thread asked for a moment ago.
//
// Each thread keeps a small table of its last answers. An answer is used again only while the
// collector's tick is the one it was stored at:
//   - the full lookup that produced it touched the sampler's age at that tick, and the collector
//     frees only samplers whose age is at least 16 ticks behind (those of tick 0 while fewer than
//     16 ticks have passed), and destroys them after the GPU has
//     passed the commands queued so far), so within the tick the handle is alive;
//   - the age the full lookup would write is that same tick, so skipping it changes nothing.
// Tick 0 is never answered: the collector's first run may free samplers of that same tick.
// Everything the full lookup's key holds is compared: the whole descriptor, depth or not, the extra
// LOD bias and the compare override (tests/test_sampler_memo.cpp). The border colour table is not
// part of that key either: the full lookup gives one sampler per descriptor whatever the table.
#pragma once

#include <array>
#include <cstring>

#include "common/types.h"

namespace VideoCore {

/// `Handle` is the sampler handle type (a Vulkan handle in the cache, a number in the test).
template <typename Handle, size_t Slots = 128>
class SamplerMemo {
public:
    struct Key {
        u64 raw0{}, raw1{}; ///< the descriptor's 16 bytes
        u32 bias_bits{};    ///< the extra LOD bias, bit for bit
        s32 compare_override{};
        bool is_depth{};
        const void* owner{}; ///< the cache asked
        u64 tick{};          ///< the collector's tick now

        bool operator==(const Key&) const = default;
    };

    /// The handle stored for exactly this key (tick included), or nullptr; never at tick 0.
    [[nodiscard]] const Handle* Find(const Key& key) const noexcept {
        const Entry& entry = entries[SlotOf(key)];
        return entry.used && key.tick != 0 && entry.key == key ? &entry.handle : nullptr;
    }

    void Store(const Key& key, const Handle& handle) noexcept {
        Entry& entry = entries[SlotOf(key)];
        entry.key = key;
        entry.handle = handle;
        entry.used = true;
    }

private:
    struct Entry {
        Key key{};
        Handle handle{};
        bool used{};
    };

    /// The slot depends on the descriptor and the flags only, so a newer tick replaces the entry.
    [[nodiscard]] static size_t SlotOf(const Key& key) noexcept {
        u64 mix = key.raw0 * 0x9e3779b97f4a7c15ULL;
        mix ^= (key.raw1 + key.bias_bits) * 0xc2b2ae3d27d4eb4fULL;
        mix ^= mix >> 29;
        mix += key.is_depth ? 0x51ed270b : 0;
        mix += static_cast<u32>(key.compare_override) * 0x2545f491ULL;
        return static_cast<size_t>((mix ^ (mix >> 17)) % Slots);
    }

    std::array<Entry, Slots> entries{};
};

} // namespace VideoCore
