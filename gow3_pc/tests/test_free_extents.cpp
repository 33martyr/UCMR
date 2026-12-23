// Unit test of the free stretches behind Runtime::IsDispatchWriteHazard
// (gpu/shadps4/video_core/renderer_vulkan/vk_free_extents.h), driven the way the runtime drives them
// with two barrier trackers, against the plain look-up in the trackers: a range answered from a kept
// stretch must have no access the look-up counts, and BarrierTracker::FreeAround must give the
// look-up's answer and the bounds of the free stretch around the range.
#include <algorithm>
#include <cstdio>
#include <random>
#include <utility>
#include <vector>

#include "video_core/renderer_vulkan/vk_barrier_tracker.h"
#include "video_core/renderer_vulkan/vk_free_extents.h"

namespace {

using Vulkan::Access;
using Vulkan::AddressRange;

int failures = 0;

void Check(bool ok, const char* what, int line) {
    if (!ok && failures++ < 20) {
        std::printf("FAIL line %d: %s\n", line, what);
    }
}
#define CHECK(expr) Check((expr), #expr, __LINE__)

/// What Runtime does with its trackers (AccessBuffer, IsDispatchWriteHazard, NoteGameWait and the
/// barrier flushes).
struct Model {
    Vulkan::BarrierTracker barrier, dispatch;
    Vulkan::FreeExtents extents;
    bool window_closed = false;
    unsigned long long hits = 0, misses = 0;

    void AccessBuffer(const AddressRange& range, bool write, bool game_dispatch) {
        if (range.range_end + 1 == range.range_start) {
            return; // 0 bytes
        }
        const bool unordered = game_dispatch && !window_closed;
        auto& tracker = unordered ? dispatch : barrier;
        const auto track = [&](Access access) {
            if (!unordered) {
                const u64 gap = std::min<u64>(Vulkan::BarrierTracker::MergeGap(), range.range_start);
                extents.Cut(range.resource, range.range_start - gap, range.range_end);
            }
            tracker.InsertRange(range, access);
        };
        if (write) {
            track(Access::Write);
        }
        track(Access::Read);
    }
    bool LookUp(const AddressRange& range) const {
        if (barrier.FindRange(range, Access::Write) || barrier.FindRange(range, Access::Read)) {
            return true;
        }
        return window_closed && (dispatch.FindRange(range, Access::Write) ||
                                 dispatch.FindRange(range, Access::Read));
    }
    bool Hazard(const AddressRange& range) {
        const bool truth = LookUp(range);
        if (extents.Holds(range.resource, range.range_start, range.range_end)) {
            ++hits;
            CHECK(!truth);
            return false;
        }
        ++misses;
        u64 lo = 0, hi = ~u64{0};
        const bool free = barrier.FreeAround(range, Access::Write, lo, hi) &&
                          barrier.FreeAround(range, Access::Read, lo, hi) &&
                          (!window_closed || (dispatch.FreeAround(range, Access::Write, lo, hi) &&
                                              dispatch.FreeAround(range, Access::Read, lo, hi)));
        CHECK(free == !truth);
        if (free) {
            // The whole stretch is free, and the byte next to it on either side is not.
            CHECK(lo <= range.range_start && range.range_end <= hi);
            CHECK(!LookUp({range.resource, lo, hi}));
            CHECK(lo == 0 || LookUp({range.resource, lo - 1, lo - 1}));
            CHECK(hi == ~u64{0} || LookUp({range.resource, hi + 1, hi + 1}));
            extents.Keep(range.resource, lo, hi, range.range_start);
        }
        return !free;
    }
    void GameWait() {
        if (!dispatch.Empty() && !window_closed) {
            window_closed = true;
            extents.Clear();
        }
    }
    void FlushBarriers() {
        barrier.Clear();
        dispatch.Clear();
        window_closed = false;
        extents.Clear();
    }
};

/// Accesses, look-ups, waits and barriers in any order over a few buffers. More buffers than the
/// tracker has trees per access type (32), so several of them share one.
void Random(u64 seed, u64 space, u64 max_size, u32 flush_one_in) {
    std::mt19937_64 rng{seed};
    Model model;
    std::vector<u64> buffers;
    for (int i = 0; i < 40; ++i) {
        buffers.push_back(0x10000 + u64(i) * 0x118);
    }
    for (int step = 0; step < 60000; ++step) {
        // Most of it in two buffers, as with the arena all guest buffers live in.
        const u64 resource = buffers[rng() % 4 ? rng() % 2 : rng() % buffers.size()];
        const u64 size = 1 + rng() % max_size;
        const u64 start = rng() % (space - size);
        const AddressRange range = {resource, start, start + size - 1};
        const u64 what = rng() % 100;
        if (rng() % flush_one_in == 0) {
            model.FlushBarriers();
        } else if (what < 55) {
            model.Hazard(range);
        } else if (what < 97) {
            if (rng() % 8 == 0) { // an access of 0 bytes first, where the real one starts
                model.AccessBuffer({resource, start, start - 1}, true, rng() % 2);
            }
            model.AccessBuffer(range, rng() % 2, rng() % 2);
        } else {
            model.GameWait();
        }
    }
    CHECK(model.hits > 1000); // the short cut is taken at all
}

/// Runs of crowd skinning dispatches: each writes its own slice of an array through views at +0, +12
/// and +20 and reads its input elsewhere; draws read other parts of the buffer in between.
void Crowd(bool window_closed) {
    std::mt19937_64 rng{7};
    Model model;
    constexpr u64 arena = 0x5000;
    constexpr u64 stride = 32;
    constexpr std::pair<u64, u64> views[] = {{0, 12}, {12, 8}, {20, 12}}; // offset, bytes
    for (int frame = 0; frame < 20; ++frame) {
        if (window_closed) {
            model.AccessBuffer({arena, 0x9000000, 0x9000FFF}, false, true);
            model.GameWait();
        }
        u64 outputs[2] = {0x100000 + rng() % 4096 * 16, 0x900000};
        for (int run = 0; run < 200; ++run) {
            const u64 records = 200 + rng() % 2000;
            for (u64& output : outputs) {
                for (const auto& [offset, extent] : views) {
                    const u64 at = output + offset;
                    CHECK(!model.Hazard({arena, at, at + (records - 1) * stride + extent - 1}));
                }
            }
            for (u64& output : outputs) {
                model.AccessBuffer({arena, output, output + records * stride - 1}, true, true);
                output += records * stride;
            }
            const u64 input = 0x4000000 + rng() % 0x100000;
            model.AccessBuffer({arena, input & ~u64{0xFFF}, input | 0xFFF}, false, true);
        }
        // Written again without a barrier: a hazard only once the game has waited.
        const AddressRange again = {arena, 0x900000, 0x9000FF};
        CHECK(model.Hazard(again) == window_closed);
        model.FlushBarriers();
        CHECK(!model.Hazard(again));
        model.FlushBarriers();
    }
    CHECK(model.hits > 20 * model.misses);
}

/// A write of 0 bytes before a real one at the same place: the real one is still found, by the
/// look-up and from the stretch around a write further up.
void EmptyAccess() {
    for (const u64 at : {u64{0}, u64{0x100000}}) {
        Model model;
        model.AccessBuffer({1, at, at - 1}, true, false);
        CHECK(!model.LookUp({1, 0, ~u64{0}}));
        model.AccessBuffer({1, at, at + 0xFF}, true, false);
        CHECK(!model.Hazard({1, at + 0x1000, at + 0x10FF}));
        CHECK(model.Hazard({1, at, at + 0xFF}));
        CHECK(model.Hazard({1, at + 0x80, at + 0x8F}));
    }
}

void Edges() {
    Vulkan::FreeExtents extents;
    CHECK(!extents.Holds(1, 0, 0)); // empty at first
    extents.Keep(1, 100, 199, 150);
    CHECK(extents.Holds(1, 100, 199) && extents.Holds(1, 150, 150));
    CHECK(!extents.Holds(1, 99, 100) && !extents.Holds(1, 199, 200) && !extents.Holds(2, 150, 150));
    extents.Cut(2, 0, 1000); // another buffer
    extents.Cut(1, 0, 99);   // next to it on either side
    extents.Cut(1, 200, 300);
    CHECK(extents.Holds(1, 100, 199));
    CHECK(extents.Holds(1, 110, 119)); // the last look-up: below what comes now
    extents.Cut(1, 140, 149);
    CHECK(extents.Holds(1, 100, 139) && !extents.Holds(1, 139, 140) && !extents.Holds(1, 150, 199));
    CHECK(extents.Holds(1, 120, 129));
    extents.Cut(1, 120, 129); // the slice just looked up: the run goes on above it
    CHECK(extents.Holds(1, 130, 139) && !extents.Holds(1, 100, 119) && !extents.Holds(1, 129, 130));
    extents.Cut(1, 135, 400); // its upper end
    CHECK(extents.Holds(1, 130, 134) && !extents.Holds(1, 130, 135));
    extents.Cut(1, 0, 131); // its lower end
    CHECK(extents.Holds(1, 132, 134) && !extents.Holds(1, 131, 134));
    extents.Cut(1, 132, 134); // all of it
    CHECK(!extents.Holds(1, 132, 134) && !extents.Holds(1, 133, 133));
    extents.Keep(1, 0, ~u64{0}, 500);
    extents.Cut(1, 0, 63);
    CHECK(!extents.Holds(1, 63, 64) && extents.Holds(1, 64, ~u64{0}));
    extents.Clear();
    CHECK(!extents.Holds(1, 64, 64));
}

} // namespace

int main() {
    Edges();
    EmptyAccess();
    for (u64 seed = 1; seed <= 6; ++seed) {
        Random(seed, 1 << 14, 0x200, 400);  // crowded: many merges of tracked ranges
        Random(seed, 1 << 20, 0x1000, 200); // sparse: many ranges, large stretches
        Random(seed, 1 << 12, 0x40, 60);
    }
    Crowd(false);
    Crowd(true);
    if (failures) {
        std::printf("free extents test: %d failures\n", failures);
        return 1;
    }
    std::printf("free extents test: all checks passed\n");
    return 0;
}
