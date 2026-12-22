// SPDX-License-Identifier: GPL-2.0-or-later
// The noted GPU writes' hints (video_core/renderer_vulkan/vk_first_touching.h), driven the way
// Rasterizer::NotePendingGpuWrite and PendingWriteOverlaps drive them: every look-up ends at the
// range a scan from the start of the list ends at. `bench`: the time of both.
#include <chrono>
#include <cstdio>
#include <random>
#include <string_view>
#include <vector>

#include "video_core/renderer_vulkan/vk_first_touching.h"

using namespace Vulkan;

namespace {

struct Range {
    VAddr begin, end;
};

u32 Scan(const std::vector<Range>& ranges, VAddr begin, VAddr end) {
    u32 i = 0;
    while (i < ranges.size() && !(begin <= ranges[i].end && ranges[i].begin <= end)) {
        ++i;
    }
    return i;
}

/// Some writers whose outputs grow one behind the other in areas of `area` bytes, and single
/// writes anywhere in between.
struct Writes {
    std::mt19937_64 rng;
    u64 area;
    u32 odd; ///< one write of this many is anywhere
    std::vector<VAddr> heads;

    Writes(u64 seed, u32 writers, u64 area_, u32 odd_)
        : rng{seed}, area{area_}, odd{odd_}, heads(writers) {
        for (u32 i = 0; i < writers; ++i) {
            heads[i] = i * area;
        }
    }
    Range Next() {
        const u64 size = 16 * (1 + rng() % 64);
        if (rng() % odd == 0) {
            const VAddr at = rng() % (heads.size() * area);
            return {at, at + size};
        }
        const u64 writer = rng() % heads.size();
        VAddr& head = heads[writer];
        if (head + size > (writer + 1) * area || rng() % 400 == 0) {
            head = writer * area; // the next frame
        }
        head += rng() % 8 ? 0 : 16; // some leave a gap: a range of its own
        const VAddr at = head;
        head += size;
        return {at, at + size};
    }
};

u64 Test(u64 seed, u32 writers, u64 area, u32 odd, u32 steps) {
    Writes writes{seed, writers, area, odd};
    std::vector<Range> ranges;
    FirstTouching hints;
    u64 wrong = 0;
    for (u32 step = 0; step < steps; ++step) {
        const auto [begin, end] = writes.Next();
        const u32 i = hints.Find(ranges, begin, end);
        wrong += i != Scan(ranges, begin, end);
        if (i < ranges.size()) {
            ranges[i] = {std::min(ranges[i].begin, begin), std::max(ranges[i].end, end)};
            hints.Grown(ranges, i);
        } else {
            ranges.push_back({begin, end});
        }
        if (writes.rng() % 256 == 0) { // those the recording thread is done with go
            const u64 keep = writes.rng() % 8;
            if (std::erase_if(ranges, [&](const Range& r) { return (r.begin / 16) % 8 != keep; })) {
                hints.Clear();
            }
        }
    }
    return wrong;
}

/// Three outputs per dispatch, each behind the one of the last dispatch, beside a hundred others.
void Bench() {
    constexpr u32 Notes = 300000;
    for (const bool hinted : {false, true}) {
        std::vector<Range> ranges;
        for (u64 i = 0; i < 100; ++i) {
            ranges.push_back({(1ull << 40) + i * 8192, (1ull << 40) + i * 8192 + 4096});
        }
        FirstTouching hints;
        u64 sum = 0;
        const auto start = std::chrono::steady_clock::now();
        for (u64 i = 0; i < Notes; ++i) {
            const VAddr begin = ((i % 3) << 34) + i / 3 * 4096, end = begin + 4096;
            const u32 at = hinted ? hints.Find(ranges, begin, end) : Scan(ranges, begin, end);
            sum += at;
            if (at == ranges.size()) {
                ranges.push_back({begin, end});
                continue;
            }
            ranges[at] = {std::min(ranges[at].begin, begin), std::max(ranges[at].end, end)};
            hints.Grown(ranges, at);
        }
        const auto time = std::chrono::steady_clock::now() - start;
        std::printf("%s: %.1f ns per noted write (%llu)\n", hinted ? "hints" : "scan",
                    double(std::chrono::duration_cast<std::chrono::nanoseconds>(time).count()) / Notes,
                    (unsigned long long)(sum & 1));
    }
}

} // namespace

int main(int argc, char** argv) {
    if (argc > 1 && std::string_view{argv[1]} == "bench") {
        Bench();
        return 0;
    }
    u64 wrong = 0;
    for (u64 seed = 0; seed < 40; ++seed) {
        wrong += Test(seed, 3, 1 << 20, 50, 20000);     // apart, few others
        wrong += Test(seed, 6, 1 << 14, 10, 20000);     // close together: they meet
        wrong += Test(seed, 2, 1 << 12, 3, 20000);      // mostly odd ones
        wrong += Test(seed, 12, 1 << 24, 1000, 20000);  // more of them than hints
    }
    if (wrong) {
        std::printf("first touching: %llu look-ups differ from the scan\n", (unsigned long long)wrong);
        return 1;
    }
    std::printf("first touching: all look-ups end where the scan ends\n");
    return 0;
}
