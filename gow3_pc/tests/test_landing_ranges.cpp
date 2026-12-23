// Unit test of the short cuts for a readback that lands (video_core/buffer_cache/landing_ranges.h),
// used the way BufferCache::CompleteReadbacks, BufferCache::GpuRangesSubtractAll,
// PendingReadback::NoteRewrite and BufferCache::LandGuarded use them. Each is compared with the plain
// way it replaces: a pass over the cached adds per range, every write recorded, and the readback guard
// line by line. The switches of Gow3Ab turn them off and on in a running game, so both ways are mixed
// at random too.
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <random>
#include <utility>
#include <vector>

#include "video_core/buffer_cache/gpu_write_notes.h"
#include "video_core/buffer_cache/landing_ranges.h"
#include "video_core/buffer_cache/range_set.h"
#include "video_core/buffer_cache/shared_page_fault.h"
#include "video_core/renderer_vulkan/vk_ring_reuse.h"

namespace {

using VideoCore::AddressRange;
using Ranges = std::vector<AddressRange>;

int failures = 0;

void Check(bool ok, const char* what, int line) {
    if (!ok && failures++ < 20) {
        std::printf("FAIL line %d: %s\n", line, what);
    }
}
#define CHECK(expr) Check((expr), #expr, __LINE__)

/// BufferCache::GpuAddCacheEntry.
struct Entry {
    VAddr address = 0;
    u64 size = 0;
    u64 tick = 0;
    bool operator==(const Entry&) const = default;
};

/// The pass BufferCache::GpuRangesSubtract makes for one range.
template <typename Entries>
void ClearFor(Entries& entries, VAddr address, u64 size) {
    const VAddr end = address + size;
    for (auto& entry : entries) {
        if (entry.size && entry.address < end && address < entry.address + entry.size) {
            entry = {};
        }
    }
}

bool OverlapsOne(const Ranges& ranges, VAddr lo, VAddr hi) {
    return std::any_of(ranges.begin(), ranges.end(), [&](const AddressRange& range) {
        return range.first < hi && lo < range.first + range.second;
    });
}

/// Random ranges below `space`: in order and apart (some touch), or as they come, some repeated.
Ranges RandomRanges(std::mt19937_64& rng, u64 space, bool in_order) {
    Ranges ranges;
    const size_t count = rng() % 40;
    if (in_order) {
        VAddr cursor = rng() % 64;
        for (size_t i = 0; i < count; ++i) {
            const u64 size = 1 + rng() % 48;
            if (cursor + size > space) {
                break;
            }
            ranges.emplace_back(cursor, size);
            cursor += size + (rng() % 3 == 0 ? 0 : rng() % 200);
        }
        return ranges;
    }
    for (size_t i = 0; i < count; ++i) {
        if (!ranges.empty() && rng() % 4 == 0) {
            ranges.push_back(ranges[rng() % ranges.size()]);
            continue;
        }
        const u64 size = 1 + rng() % 200;
        ranges.emplace_back(rng() % (space - size), size);
    }
    return ranges;
}

/// The pieces BufferCache::DownloadRangesAsync lists for `windows`. The tracker reports whole pages:
/// windows that share a page list the GPU-written ranges in it once each.
Ranges ListPieces(const VideoCore::RangeSet& written, const Ranges& windows, u64 page) {
    Ranges pieces;
    for (const auto& [address, size] : windows) {
        const VAddr lo = address / page * page;
        const VAddr hi = (address + size + page - 1) / page * page;
        written.ForEachInRange(lo, hi - lo,
                               [&](VAddr start, VAddr end) { pieces.emplace_back(start, end - start); });
    }
    return pieces;
}

/// PendingReadback::in_order.
Ranges Ordered(Ranges ranges) {
    VideoCore::PutInOrder(ranges);
    return ranges;
}

/// The bytes of the ranges as intervals that neither overlap nor touch.
Ranges Joined(const Ranges& ranges) {
    VideoCore::RangeSet set;
    for (const auto& [address, size] : ranges) {
        set.Add(address, size);
    }
    Ranges joined;
    set.ForEach([&](VAddr lo, VAddr hi) { joined.emplace_back(lo, hi - lo); });
    return joined;
}

void TestEdges() {
    CHECK(VideoCore::InOrder(Ranges{}));
    CHECK(VideoCore::InOrder(Ranges{{100, 1}}));
    CHECK(VideoCore::InOrder(Ranges{{100, 50}, {150, 10}, {200, 1}})); // the first two touch
    CHECK(!VideoCore::InOrder(Ranges{{100, 50}, {149, 10}}));          // one byte in both
    CHECK(!VideoCore::InOrder(Ranges{{200, 10}, {100, 10}}));
    CHECK(!VideoCore::InOrder(Ranges{{100, 10}, {100, 10}}));
    CHECK(!VideoCore::InOrder(Ranges{{100, 0}}));

    const Ranges ranges{{100, 50}, {200, 10}, {210, 10}, {300, 1}};
    CHECK(!VideoCore::OverlapsInOrder(Ranges{}, 0, 1000));
    CHECK(!VideoCore::OverlapsInOrder(ranges, 0, 100));   // ends where the first begins
    CHECK(VideoCore::OverlapsInOrder(ranges, 0, 101));    // its first byte
    CHECK(VideoCore::OverlapsInOrder(ranges, 149, 200));  // its last byte
    CHECK(!VideoCore::OverlapsInOrder(ranges, 150, 200)); // exactly between two
    CHECK(VideoCore::OverlapsInOrder(ranges, 209, 211));
    CHECK(!VideoCore::OverlapsInOrder(ranges, 220, 300));
    CHECK(VideoCore::OverlapsInOrder(ranges, 300, 301));
    CHECK(!VideoCore::OverlapsInOrder(ranges, 301, 400)); // begins where the last ends
    CHECK(VideoCore::OverlapsInOrder(ranges, 0, 1000));   // all of them
    CHECK(VideoCore::OverlapsInOrder(ranges, 120, 121));  // inside one

    Ranges mixed{{300, 10}, {100, 50}, {120, 5}, {500, 0}, {140, 30}, {100, 50}, {170, 5}};
    VideoCore::PutInOrder(mixed);
    CHECK(VideoCore::InOrder(mixed));
    CHECK((mixed == Ranges{{100, 70}, {170, 5}, {300, 10}}));

    // Two shader outputs of Uncharted 3 and their 256-byte windows, which do not touch but share a
    // page: the second window lists the end of the first output and its own once more.
    VideoCore::RangeSet written;
    written.Add(0x11002ee850, 2912);
    written.Add(0x11002efd30, 160);
    const Ranges pieces = ListPieces(written, {{0x11002ee800, 0xc00}, {0x11002efd00, 0x100}}, 4096);
    CHECK((pieces == Ranges{{0x11002ee850, 2912}, {0x11002efd30, 160}, {0x11002ef000, 0x3b0}, {0x11002efd30, 160}}));
    CHECK(!VideoCore::InOrder(pieces));
    const Ranges in_order = Ordered(pieces);
    CHECK((in_order == Ranges{{0x11002ee850, 2912}, {0x11002efd30, 160}}));
    CHECK(!VideoCore::OverlapsInOrder(in_order, 0x11002ef3b0, 0x11002efd30)); // all between the two
    CHECK(VideoCore::OverlapsInOrder(in_order, 0x11002ef3a0, 0x11002ef3b0));  // the end of the first

    // An unused entry stays as it is, like every entry that only touches a range.
    std::array<Entry, 4> entries{{{120, 0, 7}, {150, 50, 1}, {90, 10, 2}, {90, 11, 3}}};
    VideoCore::ClearOverlapping(entries, ranges);
    CHECK((entries == std::array<Entry, 4>{{{120, 0, 7}, {150, 50, 1}, {90, 10, 2}, {}}}));
    VideoCore::ClearOverlapping(entries, Ranges{});
    CHECK((entries[1] == Entry{150, 50, 1}));
}

/// One pass over the entries for all ranges against a pass per range.
void TestClearOverlapping(u64 seed) {
    std::mt19937_64 rng{seed};
    u64 cleared = 0, kept = 0;
    for (u32 step = 0; step < 20000; ++step) {
        const u64 space = 1 << 12;
        std::array<Entry, 64> entries{};
        for (auto& entry : entries) {
            if (rng() % 8 != 0) {
                const u64 size = rng() % 5 == 0 ? 1 + rng() % 1500 : 1 + rng() % 64;
                entry = {rng() % (space - size), size, 1 + rng() % 9};
            }
        }
        auto expected = entries;
        Ranges ranges = RandomRanges(rng, space, rng() % 2 == 0);
        for (const auto& [address, size] : ranges) {
            ClearFor(expected, address, size);
        }
        if (!VideoCore::InOrder(ranges)) {
            const Ranges before = ranges;
            VideoCore::PutInOrder(ranges);
            CHECK(VideoCore::InOrder(ranges));
            for (int probe = 0; probe < 20; ++probe) {
                const VAddr lo = rng() % space;
                const VAddr hi = lo + 1 + rng() % 100;
                CHECK(OverlapsOne(before, lo, hi) == OverlapsOne(ranges, lo, hi));
                CHECK(OverlapsOne(before, lo, hi) == VideoCore::OverlapsInOrder(ranges, lo, hi));
            }
        }
        const auto used = entries;
        VideoCore::ClearOverlapping(entries, ranges);
        CHECK(entries == expected);
        for (size_t i = 0; i < entries.size(); ++i) {
            if (used[i].size) {
                ++(entries[i].size ? kept : cleared);
            }
        }
    }
    CHECK(cleared > 10000 && kept > 10000);
}

/// The set of GPU-written ranges with its cache of recent adds and its kept intervals, as
/// BufferCache keeps them, next to a flag per byte.
struct WrittenRanges {
    static constexpr u64 Space = 1 << 14;
    VideoCore::RangeSet set;
    VideoCore::KeptSpans spans;
    std::array<Entry, 64> cache{};
    std::vector<bool> bytes = std::vector<bool>(Space);
    u64 cached = 0;

    void Add(VAddr address, u64 size) { // GpuRangesAdd
        std::fill_n(bytes.begin() + address, size, true);
        auto& entry = cache[(address ^ (address >> 6) ^ size) % cache.size()];
        if (entry.address == address && entry.size == size) {
            ++cached;
            return;
        }
        entry = {address, size, 1};
        if (!spans.Holds(address, size)) {
            set.Add(address, size);
            const auto [lo, hi] = set.Containing(address);
            spans.Keep(lo, hi);
        }
    }
    void SubtractEach(const Ranges& ranges) { // GpuRangesSubtract for each
        for (const auto& [address, size] : ranges) {
            std::fill_n(bytes.begin() + address, size, false);
            set.Subtract(address, size);
            ClearFor(cache, address, size);
            spans.Drop(address, address + size);
        }
    }
    void SubtractAll(const Ranges& in_order) { // GpuRangesSubtractAll
        VideoCore::ClearOverlapping(cache, in_order);
        for (const auto& [address, size] : in_order) {
            std::fill_n(bytes.begin() + address, size, false);
            set.Subtract(address, size);
            spans.Drop(address, address + size);
        }
    }
    [[nodiscard]] bool SetIsRight() const {
        std::vector<bool> from_set(Space);
        set.ForEach([&](VAddr lo, VAddr hi) { std::fill(from_set.begin() + lo, from_set.begin() + hi, true); });
        return from_set == bytes;
    }
};

/// Adds and landings in any order, the landings each way at random: the set stays what the plain
/// flags say, so no cached add ever hides that its range left the set.
void TestLandings(u64 seed) {
    std::mt19937_64 rng{seed};
    WrittenRanges ranges;
    Ranges written;
    for (u32 step = 0; step < 30000; ++step) {
        if (written.empty() || rng() % 12 != 0) {
            // Often a range written before (the games write the same ones every frame).
            if (!written.empty() && rng() % 3 != 0) {
                const auto [address, size] = written[rng() % written.size()];
                ranges.Add(address, size);
                continue;
            }
            const u64 size = rng() % 6 == 0 ? 1 + rng() % 2000 : 1 + rng() % 96;
            written.emplace_back(rng() % (WrittenRanges::Space - size), size);
            if (written.size() > 60) {
                written.erase(written.begin());
            }
            ranges.Add(written.back().first, written.back().second);
            continue;
        }
        const Ranges landed = RandomRanges(rng, WrittenRanges::Space, rng() % 3 != 0);
        if (rng() % 2) {
            ranges.SubtractAll(Ordered(landed));
        } else {
            ranges.SubtractEach(landed);
        }
        CHECK(ranges.SetIsRight());
    }
    CHECK(ranges.SetIsRight());
    CHECK(ranges.cached > 1000);
}

/// The writes recorded for a pending readback with those between its pieces left out, against all
/// of them: every question the cache asks has the same answer (all of them lie inside a piece). The
/// pieces are those of windows in address order, many of which share a page, or come in any order.
void TestRewrites(u64 seed) {
    std::mt19937_64 rng{seed};
    u64 left_out = 0, left_out_shared = 0, recorded = 0;
    for (u32 round = 0; round < 1500; ++round) {
        const u64 space = 1 << 13;
        const bool windows = round % 4 != 0;
        Ranges pieces = RandomRanges(rng, space, windows);
        if (windows) {
            VideoCore::RangeSet written;
            for (const auto& [address, size] : pieces) {
                written.Add(address, size);
            }
            pieces = ListPieces(written, RandomRanges(rng, space, true), 512);
        }
        if (pieces.empty()) {
            continue;
        }
        const Ranges in_order = Ordered(pieces);
        CHECK(VideoCore::InOrder(in_order));
        VAddr span_lo = ~VAddr{0}, span_hi = 0;
        for (const auto& [address, size] : pieces) {
            span_lo = std::min(span_lo, address);
            span_hi = std::max(span_hi, address + size);
        }
        const bool shared = windows && !VideoCore::InOrder(pieces);
        VideoCore::RangeSet all, filtered;
        for (u32 write = 0; write < 1 + round % 60; ++write) {
            const u64 size = 1 + rng() % (rng() % 4 == 0 ? 600 : 60);
            const VAddr address = rng() % (space - size);
            const VAddr lo = std::max(address, span_lo);
            const VAddr hi = std::min(address + size, span_hi);
            if (lo >= hi) {
                continue;
            }
            all.Add(lo, hi - lo);
            const bool on = rng() % 8 != 0; // the switch, turned off now and then
            const bool between = !VideoCore::OverlapsInOrder(in_order, lo, hi);
            CHECK(between == !OverlapsOne(pieces, lo, hi));
            if (on && between) {
                ++left_out;
                left_out_shared += shared;
                continue;
            }
            ++recorded;
            filtered.Add(lo, hi - lo);
        }
        // CompleteReadbacks: the bytes that stop being GPU-written, piece by piece and in one pass.
        Ranges by_piece, one_pass;
        for (const auto& [address, size] : pieces) {
            all.ForEachNotInRange(address, size, [&](VAddr lo, size_t n) { by_piece.emplace_back(lo, n); });
        }
        for (const auto& [address, size] : in_order) {
            filtered.ForEachNotInRange(address, size,
                                       [&](VAddr lo, size_t n) { one_pass.emplace_back(lo, n); });
        }
        CHECK(VideoCore::InOrder(one_pass)); // as GpuRangesSubtractAll takes them
        CHECK(Joined(by_piece) == Joined(one_pass));
        for (const auto& [address, size] : pieces) {
            Ranges gaps_all, gaps_filtered; // the same with the one pass switched off
            all.ForEachNotInRange(address, size, [&](VAddr lo, size_t n) { gaps_all.emplace_back(lo, n); });
            filtered.ForEachNotInRange(address, size,
                                       [&](VAddr lo, size_t n) { gaps_filtered.emplace_back(lo, n); });
            CHECK(gaps_all == gaps_filtered);
            for (VAddr byte = address; byte < address + size; ++byte) { // WriteBackGpuData
                CHECK(all.Contains(byte, 1) == filtered.Contains(byte, 1));
            }
            const VAddr lo = address + rng() % size; // PendingReadbackTick
            const u64 n = 1 + rng() % (address + size - lo);
            CHECK(all.Contains(lo, n) == filtered.Contains(lo, n));
        }
    }
    CHECK(left_out > 1000 && left_out_shared > 1000 && recorded > 1000);
}

/// One run of a piece landing: guest memory, the readback's snapshot of it and its GPU bytes, and the
/// snapshot of a later readback of the same bytes.
struct Landing {
    static constexpr VAddr Line = 64;
    std::vector<u8> guest, before, gpu, later;

    /// BufferCache::UpdateLaterSnapshots.
    void UpdateLater(const std::vector<u8>& pre) {
        for (size_t i = 0; i < later.size(); ++i) {
            if (later[i] == pre[i]) {
                later[i] = guest[i];
            }
        }
    }
    void ByLine(VAddr lo) {
        const std::vector<u8> pre = guest;
        for (size_t at = 0; at < guest.size();) {
            const size_t next = std::min<size_t>(((lo + at) / Line + 1) * Line - lo, guest.size());
            if (!VideoCore::GameChangedLine(&pre[at], &before[at], &gpu[at], next - at)) {
                std::copy(gpu.begin() + at, gpu.begin() + next, guest.begin() + at);
            }
            at = next;
        }
        UpdateLater(pre);
    }
    /// False when a byte differs: the line by line way follows.
    [[nodiscard]] bool InPlace() {
        if (!Vulkan::BytesEqual(guest.data(), before.data(), guest.size())) {
            return false;
        }
        guest = gpu;
        UpdateLater(before);
        return true;
    }
};

void TestLandInPlace(u64 seed) {
    std::mt19937_64 rng{seed};
    u32 in_place = 0;
    for (u32 step = 0; step < 50000; ++step) {
        const size_t size = 1 + rng() % 400;
        Landing by_line;
        for (auto* bytes : {&by_line.before, &by_line.gpu, &by_line.later}) {
            bytes->resize(size);
            std::generate(bytes->begin(), bytes->end(), [&] { return u8(rng() % 3); });
        }
        by_line.guest = by_line.before;
        // The later snapshot holds the same bytes, or the game's in between.
        for (size_t i = 0; i < size; ++i) {
            if (rng() % 16 != 0) {
                by_line.later[i] = by_line.before[i];
            }
        }
        // The game wrote a few bytes since, or none.
        for (u64 writes = rng() % 3; writes; --writes) {
            by_line.guest[rng() % size] = u8(rng() % 3);
        }
        Landing now = by_line;
        const VAddr lo = rng() % 200;
        by_line.ByLine(lo);
        if (now.InPlace()) {
            ++in_place;
        } else {
            now.ByLine(lo);
        }
        CHECK(now.guest == by_line.guest);
        CHECK(now.later == by_line.later);
    }
    CHECK(in_place > 10000 && in_place < 45000);
}

} // namespace

int main() {
    TestEdges();
    TestClearOverlapping(1);
    TestLandings(2);
    TestLandings(3);
    TestRewrites(4);
    TestLandInPlace(5);
    if (failures) {
        std::printf("%d checks failed\n", failures);
        return 1;
    }
    std::printf("landing ranges: all checks passed\n");
    return 0;
}
