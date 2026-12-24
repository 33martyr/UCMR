// Unit test of the short cuts for the buffer cache's notes of GPU writes
// (gpu/shadps4/video_core/buffer_cache/gpu_write_notes.h), driven the way BufferCache::GpuRangesAdd
// and GpuRangesSubtract drive them, against a model that takes no short cut: a range KeptSpans
// reports as held must be whole in the set, and a page PageNotes reports as noted must have that
// tick in the map. PageTicks (the page tick table) is checked against std::unordered_map.
#include <cstdio>
#include <cstdlib>
#include <random>
#include <unordered_map>
#include <utility>
#include <vector>

#include "video_core/buffer_cache/gpu_write_notes.h"

namespace {

int failures = 0;

void Check(bool ok, const char* what, int line) {
    if (!ok) {
        std::printf("FAIL line %d: %s\n", line, what);
        ++failures;
    }
}
#define CHECK(expr) Check((expr), #expr, __LINE__)

/// The set of GPU-written ranges, a flag per byte.
struct ModelSet {
    std::vector<bool> bytes;

    explicit ModelSet(u64 size) : bytes(size) {}
    void Add(u64 address, u64 size) {
        for (u64 i = address; i < address + size; ++i) {
            bytes[i] = true;
        }
    }
    void Subtract(u64 address, u64 size) {
        for (u64 i = address; i < address + size; ++i) {
            bytes[i] = false;
        }
    }
    [[nodiscard]] bool Contains(u64 address, u64 size) const {
        for (u64 i = address; i < address + size; ++i) {
            if (!bytes[i]) {
                return false;
            }
        }
        return true;
    }
    /// What RangeSet::Containing returns: the bounds of the interval holding `address`.
    [[nodiscard]] std::pair<u64, u64> Containing(u64 address) const {
        if (!bytes[address]) {
            return {0, 0};
        }
        u64 lo = address, hi = address + 1;
        while (lo > 0 && bytes[lo - 1]) {
            --lo;
        }
        while (hi < bytes.size() && bytes[hi]) {
            ++hi;
        }
        return {lo, hi};
    }
};

void TestKeptSpans(u32 seed, u64 space, u64 max_size, u32 subtract_one_in, bool grow) {
    std::mt19937_64 rng{seed};
    ModelSet set{space};
    VideoCore::KeptSpans spans;
    u64 held = 0;
    for (u32 step = 0; step < 200000; ++step) {
        const u64 size = 1 + rng() % max_size;
        const u64 address = rng() % (space - size);
        if (rng() % subtract_one_in == 0) {
            // GpuRangesSubtract
            set.Subtract(address, size);
            spans.Drop(address, address + size);
            continue;
        }
        // GpuRangesAdd
        if (spans.Holds(address, size)) {
            ++held;
            CHECK(set.Contains(address, size));
            continue;
        }
        set.Add(address, size);
        const auto [lo, hi] = set.Containing(address);
        CHECK(lo <= address && address + size <= hi);
        if (grow) {
            spans.Grow(lo, hi);
        } else {
            spans.Keep(lo, hi);
        }
    }
    CHECK(subtract_one_in < 50 || held > 1000); // the short cut is taken at all
}

void TestKeptSpansEdges() {
    VideoCore::KeptSpans spans;
    CHECK(!spans.Holds(0, 1));  // empty entries hold nothing
    CHECK(!spans.Holds(64, 16));
    spans.Keep(100, 200);
    CHECK(spans.Holds(100, 100));
    CHECK(spans.Holds(150, 50));
    CHECK(!spans.Holds(99, 2));   // starts before
    CHECK(!spans.Holds(150, 51)); // ends after
    spans.Drop(200, 300);         // touches the end only: nothing leaves the interval
    CHECK(spans.Holds(100, 100));
    spans.Drop(0, 100); // ends where it begins
    CHECK(spans.Holds(100, 100));
    spans.Drop(199, 200); // its last byte
    CHECK(!spans.Holds(100, 1));
    // More intervals than entries: the oldest go, none is ever wrong.
    for (u64 i = 0; i < 32; ++i) {
        spans.Keep(i * 1000, i * 1000 + 500);
    }
    CHECK(spans.Holds(31 * 1000, 500));
    CHECK(!spans.Holds(0, 500));
    // Growing intervals take one entry each and leave the others alone.
    VideoCore::KeptSpans growing;
    for (u64 i = 1; i <= 5; ++i) {
        growing.Grow(i * 100000, i * 100000 + 500);
    }
    for (u64 slice = 1; slice <= 100; ++slice) {
        for (const u64 array : {1000000, 2000000, 3000000}) {
            CHECK(!growing.Holds(array + (slice - 1) * 32, 32));
            growing.Grow(array, array + slice * 32);
            CHECK(growing.Holds(array + (slice - 1) * 32, 32) && growing.Holds(array, slice * 32));
        }
    }
    for (u64 i = 1; i <= 5; ++i) {
        CHECK(growing.Holds(i * 100000, 500));
    }
    CHECK(!growing.Holds(1000000, 101 * 32));
}

void TestPageNotes(u32 seed, u64 pages) {
    std::mt19937_64 rng{seed};
    std::unordered_map<u64, u64> map; // gpu_write_page_tick, with the short cut
    std::unordered_map<u64, u64> full; // the same without it
    VideoCore::PageNotes notes;
    u64 tick = 1, skipped = 0;
    bool fast = true;
    for (u32 step = 0; step < 400000; ++step) {
        if (rng() % 97 == 0) {
            tick += rng() % 3; // ticks never go back; some steps keep the tick
        }
        if (rng() % 5000 == 0) {
            fast = !fast; // GOW3_AB_TEST switches the short cut off and on in a running game
        }
        if (rng() % 20000 == 0) {
            // BufferCache::SweepTracking: entries leave the map, the notes are cleared.
            std::erase_if(map, [&](const auto& entry) { return entry.first % 3 == 0; });
            std::erase_if(full, [&](const auto& entry) { return entry.first % 3 == 0; });
            notes.Clear();
        }
        // Pages that share a slot of the table are mixed in.
        const u64 page = rng() % pages + (rng() % 4) * 4096;
        full[page] = tick;
        if (fast && notes.Noted(page, tick)) {
            ++skipped;
            const auto it = map.find(page);
            CHECK(it != map.end() && it->second == tick);
            continue;
        }
        map[page] = tick;
    }
    CHECK(skipped > 1000);
    CHECK(map == full);
}

/// PageTicks against std::unordered_map: sets, lookups and sweeps of random pages.
void TestPageTicks(u32 seed, u64 pages) {
    std::mt19937 rng(seed);
    VideoCore::PageTicks table;
    std::unordered_map<u64, u64> map;
    u64 tick = 1;
    for (int step = 0; step < 300000; ++step) {
        const u64 page = (0x1100000000ull >> 12) + rng() % pages;
        if (rng() % 8 == 0) {
            ++tick;
        }
        table.Set(page, tick);
        map[page] = tick;
        const u64 probe = (0x1100000000ull >> 12) + rng() % (pages * 2);
        const auto found = table.Find(probe);
        const auto it = map.find(probe);
        CHECK(found.has_value() == (it != map.end()));
        CHECK(!found || *found == it->second);
        if (step % 20000 == 19999) {
            const u64 below = tick - 50;
            const size_t erased = table.EraseIf([&](u64 p, u64 t) { return t < below && p % 3 != 0; });
            const size_t erased_map = std::erase_if(map, [&](const auto& e) { return e.second < below && e.first % 3 != 0; });
            CHECK(erased == erased_map);
        }
        CHECK(table.Size() == map.size());
    }
    for (const auto& [page, page_tick] : map) {
        const auto found = table.Find(page);
        CHECK(found && *found == page_tick);
    }
}

} // namespace

int main() {
    TestKeptSpansEdges();
    for (const bool grow : {false, true}) {
        TestKeptSpans(1, 4096, 64, 50, grow);    // dense: intervals join into a few large ones
        TestKeptSpans(2, 1 << 16, 256, 8, grow); // many subtracts
        TestKeptSpans(3, 1 << 14, 2048, 3, grow);
    }
    TestPageNotes(4, 64);
    TestPageNotes(5, 6000);
    TestPageTicks(6, 300);
    TestPageTicks(7, 200000);
    if (failures) {
        std::printf("%d checks failed\n", failures);
        return 1;
    }
    std::printf("gpu write notes: all checks passed\n");
    return 0;
}
