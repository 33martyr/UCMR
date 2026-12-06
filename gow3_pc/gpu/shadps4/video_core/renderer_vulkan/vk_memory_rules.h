// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <span>

namespace Vulkan {

/// The texture cache's pressure mark: 85% of the driver's current budget.
inline uint64_t MemoryPressureMark(uint64_t budget) {
    return budget / 100 * 85;
}

/// Whether the driver's usage is at or above the pressure mark. A budget of 0 (no
/// VK_EXT_memory_budget reading) is no pressure.
inline bool UnderMemoryPressure(uint64_t usage, uint64_t budget) {
    return budget != 0 && usage >= MemoryPressureMark(budget);
}

/// Whether the spare image block keeper may open a new block: not under memory pressure.
inline bool SpareBlockAllowed(uint64_t usage, uint64_t budget) {
    return !UnderMemoryPressure(usage, budget);
}

/// GOW3_ARENA_KEEP_FREE_MB (null when unset) in bytes: a number of MiB (at most 2^30); "off" in
/// any case: UINT64_MAX (all kept, the old behaviour); unset, empty or not a number: 64 MiB.
inline uint64_t ArenaKeepFreeBytes(const char* setting) {
    constexpr uint64_t Default = uint64_t{64} << 20;
    if (!setting) {
        return Default;
    }
    const auto lower = [](char c) { return std::tolower(static_cast<unsigned char>(c)); };
    if (lower(setting[0]) == 'o' && lower(setting[1]) == 'f' && lower(setting[2]) == 'f' &&
        setting[3] == '\0') {
        return UINT64_MAX;
    }
    char* end = nullptr;
    const unsigned long long mib = std::strtoull(setting, &end, 10);
    if (end == setting) {
        return Default;
    }
    return std::min<uint64_t>(mib, uint64_t{1} << 30) << 20;
}

/// How many bytes of free arena runs stay for reuse: the setting under memory pressure, else at
/// least what the arenas may still grow by before their limit (so the allocated total is only
/// capped at the limit, and growth up to it needs no new driver allocation).
inline uint64_t ArenaKeepBytes(uint64_t setting, bool under_pressure, uint64_t limit,
                               uint64_t in_use) {
    if (under_pressure) {
        return setting;
    }
    return std::max(setting, limit - std::min(limit, in_use));
}

/// One driver allocation of the buffer arenas (sparse binding), as the give-back rule sees it.
struct ArenaMemoryEntry {
    uint64_t bound_blocks = 0; ///< blocks bound to an arena range (in use)
    uint64_t free_blocks = 0;  ///< blocks in free runs (unbind submitted)
    bool handing_out = false;  ///< the reserve's current chunk: more of it is handed out
    bool free = false;         ///< out: the allocation goes back to the driver
};

/// Chooses which arena allocations go back to the driver. Only one with nothing bound and not the
/// reserve's current chunk can go; they go, the most free blocks first, while the free runs
/// together hold more than `keep_blocks` (so at most that much stays for reuse, unless the rest
/// belongs to allocations still partly in use).
inline void ChooseArenaMemoryToFree(std::span<ArenaMemoryEntry> entries, uint64_t total_free_blocks,
                                    uint64_t keep_blocks) {
    for (ArenaMemoryEntry& entry : entries) {
        entry.free = false;
    }
    while (total_free_blocks > keep_blocks) {
        ArenaMemoryEntry* best = nullptr;
        for (ArenaMemoryEntry& entry : entries) {
            if (!entry.free && !entry.bound_blocks && !entry.handing_out && entry.free_blocks &&
                (!best || entry.free_blocks > best->free_blocks)) {
                best = &entry;
            }
        }
        if (!best) {
            break;
        }
        best->free = true;
        total_free_blocks -= std::min(total_free_blocks, best->free_blocks);
    }
}

} // namespace Vulkan
