// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdlib>

namespace VideoCore {

/// gow3 8 Dec 2026: how long a texture must stay unused before the texture cache's collector may
/// evict it, in seconds, at each of its three levels (above the trigger mark, the pressure mark,
/// the critical mark). The collector used fixed tick counts (16, 80 and 160 submissions); on a
/// 4 GB GPU in the co-op Syria and Fort maps it then evicted 1,500-3,000 textures a minute and
/// the game loaded many of them again moments later. Seconds keep the age the same at any
/// frame rate and submission rate, and the critical level is now the shortest age, not the longest.
struct GcAges {
    double normal = 10.0;
    double pressured = 3.0;
    double critical = 1.0;
};

/// GOW3_GC_AGE_S="normal,pressured,critical" in seconds (e.g. "10,3,1"); a missing, negative or
/// unreadable field keeps its default.
inline GcAges ParseGcAges(const char* text) {
    GcAges ages;
    if (!text) {
        return ages;
    }
    double* fields[] = {&ages.normal, &ages.pressured, &ages.critical};
    const char* p = text;
    for (double* field : fields) {
        char* end = nullptr;
        const double value = std::strtod(p, &end);
        if (end != p && value >= 0.0) {
            *field = value;
        }
        while (*end && *end != ',') {
            ++end;
        }
        if (*end != ',') {
            break;
        }
        p = end + 1;
    }
    return ages;
}

/// Seconds as collector ticks at the measured tick rate (one tick per submission); at least 2.
inline uint64_t GcAgeTicks(double seconds, double ticks_per_second) {
    const double ticks = seconds * std::max(ticks_per_second, 1.0);
    return ticks < 2.0 ? 2 : static_cast<uint64_t>(ticks);
}

/// A texture registered again at an address the collector evicted from within this many seconds
/// counts as a reload (the eviction cost an upload and freed nothing for long).
inline constexpr double GcReloadWindowSeconds = 5.0;
/// A reloaded texture is skipped by the collector for this long, except at the critical level.
inline constexpr double GcKeepReloadedSeconds = 10.0;

/// Whether a texture evicted at tick `evicted` and registered at tick `now` is a reload.
inline bool GcIsReload(uint64_t evicted, uint64_t now, double ticks_per_second) {
    return now >= evicted && now - evicted <= GcAgeTicks(GcReloadWindowSeconds, ticks_per_second);
}

} // namespace VideoCore
