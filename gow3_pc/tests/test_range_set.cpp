// Unit test of the buffer cache's range set (gpu/shadps4/video_core/buffer_cache/range_set.h):
// random adds and subtracts, every query checked against a flag per byte. The old set (Boost ICL)
// failed this with libc++ 22: Subtract left bytes in the set and ForEachInRange skipped intervals.
#include <cstdio>
#include <random>
#include <utility>
#include <vector>

#include "video_core/buffer_cache/range_set.h"

namespace {

int failures = 0;

void Check(bool ok, const char* what, int line) {
    if (!ok && failures++ < 20) {
        std::printf("FAIL line %d: %s\n", line, what);
    }
}
#define CHECK(expr) Check((expr), #expr, __LINE__)

constexpr VAddr base = 0x1100000000ull;
constexpr u64 space = 1 << 14;

/// The model's runs of set bytes inside [lo, hi), clipped.
std::vector<std::pair<VAddr, VAddr>> ModelRuns(const std::vector<bool>& bytes, VAddr lo, VAddr hi) {
    std::vector<std::pair<VAddr, VAddr>> runs;
    for (VAddr x = lo; x < hi; ++x) {
        if (!bytes[x - base]) {
            continue;
        }
        if (!runs.empty() && runs.back().second == x) {
            runs.back().second = x + 1;
        } else {
            runs.emplace_back(x, x + 1);
        }
    }
    return runs;
}

void Fixed() {
    VideoCore::RangeSet set;
    set.Add(100, 100);
    set.Subtract(130, 20);
    CHECK(set.Count() == 2);
    CHECK(set.Contains(100, 30) && !set.Contains(100, 31) && set.Contains(150, 50));
    CHECK(set.Containing(140) == std::make_pair(VAddr{0}, VAddr{0}));
    CHECK(set.Containing(160) == std::make_pair(VAddr{150}, VAddr{200}));
    set.Add(130, 20); // touching both sides: one interval again
    CHECK(set.Count() == 1 && set.Containing(100) == std::make_pair(VAddr{100}, VAddr{200}));
    // the case libc++ 22 broke: a subtract that overlaps two intervals
    VideoCore::RangeSet two;
    two.Add(2660, 3273 - 2660);
    two.Add(3685, 3943 - 3685);
    two.Subtract(3270, 3854 - 3270);
    CHECK(two.Containing(3700) == std::make_pair(VAddr{0}, VAddr{0}));
    CHECK(two.Containing(3900) == std::make_pair(VAddr{3854}, VAddr{3943}));
    CHECK(two.Containing(3000) == std::make_pair(VAddr{2660}, VAddr{3270}));
    // empty ranges
    CHECK(two.Contains(5000, 0));
    CHECK(!two.Intersects(3000, 0));
    two.Add(5000, 0);
    two.Subtract(3000, 0);
    CHECK(two.Count() == 2);
    // moved sets keep their ranges
    VideoCore::RangeSet moved = std::move(two);
    CHECK(moved.Count() == 2);
    // Add returns the interval the range is in now
    VideoCore::RangeSet grown;
    const auto interval = [](VAddr lo, VAddr hi) { return std::make_pair(lo, hi); };
    CHECK(grown.Add(500, 0) == interval(0, 0));
    CHECK(grown.Add(100, 50) == interval(100, 150));  // alone
    CHECK(grown.Add(150, 50) == interval(100, 200));  // after an interval
    CHECK(grown.Add(120, 10) == interval(100, 200));  // inside it
    CHECK(grown.Add(300, 100) == interval(300, 400)); // alone
    CHECK(grown.Add(250, 50) == interval(250, 400));  // before an interval
    CHECK(grown.Add(190, 70) == interval(100, 400));  // between two
    CHECK(grown.Add(600, 10) == interval(600, 610) && grown.Add(700, 10) == interval(700, 710));
    CHECK(grown.Add(500, 400) == interval(500, 900)); // around two
    CHECK(grown.Count() == 2);
}

void Random(u64 seed) {
    VideoCore::RangeSet set;
    std::vector<bool> bytes(space);
    std::mt19937_64 rng(seed);
    for (int step = 0; step < 20000; ++step) {
        const VAddr a = base + rng() % space;
        const VAddr e = std::min<VAddr>(a + 1 + rng() % 0x800, base + space);
        const bool add = rng() % 3 != 0;
        if (add) {
            const auto added = set.Add(a, e - a);
            CHECK(added == set.Containing(a)); // which is checked against the bytes below
            CHECK(added.first <= a && e <= added.second);
        } else {
            set.Subtract(a, e - a);
        }
        for (VAddr x = a; x < e; ++x) {
            bytes[x - base] = add;
        }

        // Containing: the whole run of set bytes around one address, or {0, 0}
        const VAddr p = base + rng() % space;
        const auto [lo, hi] = set.Containing(p);
        if (bytes[p - base]) {
            VAddr run_lo = p, run_hi = p + 1;
            while (run_lo > base && bytes[run_lo - 1 - base]) {
                --run_lo;
            }
            while (run_hi < base + space && bytes[run_hi - base]) {
                ++run_hi;
            }
            CHECK(lo == run_lo && hi == run_hi);
        } else {
            CHECK(lo == 0 && hi == 0);
        }

        // Contains, Intersects, ForEachInRange, ForEachNotInRange over a random range
        const VAddr q = base + rng() % space;
        const VAddr q_end = std::min<VAddr>(q + rng() % 0x400, base + space);
        const auto runs = ModelRuns(bytes, q, q_end);
        u64 set_bytes = 0;
        for (const auto& [r_lo, r_hi] : runs) {
            set_bytes += r_hi - r_lo;
        }
        CHECK(set.Contains(q, q_end - q) == (set_bytes == q_end - q));
        CHECK(set.Intersects(q, q_end - q) == (set_bytes != 0));
        std::vector<std::pair<VAddr, VAddr>> walked;
        set.ForEachInRange(q, q_end - q, [&](VAddr w_lo, VAddr w_hi) { walked.emplace_back(w_lo, w_hi); });
        CHECK(walked == runs);
        u64 gap_bytes = 0;
        bool gaps_clear = true;
        set.ForEachNotInRange(q, q_end - q, [&](VAddr g, u64 g_size) {
            gap_bytes += g_size;
            for (VAddr x = g; x < g + g_size; ++x) {
                gaps_clear &= !bytes[x - base];
            }
        });
        CHECK(gaps_clear && gap_bytes + set_bytes == q_end - q);
    }
    // ForEach and Count: the whole set, as disjoint runs that do not touch
    std::vector<std::pair<VAddr, VAddr>> all;
    set.ForEach([&](VAddr lo, VAddr hi) { all.emplace_back(lo, hi); });
    CHECK(all == ModelRuns(bytes, base, base + space));
    CHECK(set.Count() == all.size());
    set.Clear();
    CHECK(set.Count() == 0 && !set.Intersects(base, space));
}

} // namespace

int main() {
    Fixed();
    for (u64 seed = 1; seed <= 8; ++seed) {
        Random(seed);
    }
    if (failures) {
        std::printf("range set test: %d failures\n", failures);
        return 1;
    }
    std::printf("range set test: OK\n");
    return 0;
}
