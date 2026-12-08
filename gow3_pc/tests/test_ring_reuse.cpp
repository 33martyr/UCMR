// SPDX-License-Identifier: GPL-2.0-or-later
// Constant ring copies reused (video_core/renderer_vulkan/vk_ring_reuse.h, GitHub #191):
// - the table finds only an earlier copy of the same source whose bytes are still those of the
//   source, within the window;
// - a model of the ring (ConstantRing's allocation rule, GPU ticks completing in order, packets
//   reading their bindings when their tick completes) never lets a reused copy be overwritten
//   before every draw reading it is done; without the ring's reserve it would (control run);
// - a micro-benchmark of the copy step with realistic sizes (printed; `bench` runs longer).
#include <algorithm>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <deque>
#include <optional>
#include <random>
#include <string_view>
#include <vector>
#include "video_core/renderer_vulkan/vk_ring_reuse.h"

using namespace Vulkan;

namespace {

constexpr u64 Capacity = (32ull << 20) + RingReuse::Window; // as ConstantRing
constexpr u64 Alignment = 64;

u64 Hash(const u8* data, u64 size) {
    u64 h = 0x9e3779b97f4a7c15ull ^ size;
    u64 i = 0;
    for (; i + 8 <= size; i += 8) {
        u64 word;
        std::memcpy(&word, data + i, 8);
        h = (h ^ word) * 0x100000001b3ull;
        h ^= h >> 29;
    }
    for (; i < size; ++i) {
        h = (h ^ data[i]) * 0x100000001b3ull;
    }
    return h;
}

/// ConstantRing's allocation rule (vk_constant_ring.h) over plain memory; `retired` is set by the
/// model's GPU.
struct Ring {
    explicit Ring(u64 reserve_) : bytes(Capacity), reserve{reserve_} {}
    std::optional<u64> Allocate(u64 size) {
        const u64 at = RingPlace(position, size, Alignment, Capacity);
        if (RingRegionInUse(at + size, Capacity, retired, reserve)) {
            return std::nullopt;
        }
        position = at + size;
        return at % Capacity;
    }
    std::vector<u8> bytes;
    u64 reserve;
    u64 position = 0, retired = 0;
    RingReuse reuse;
};

void TestTable() {
    std::vector<u8> ring(Capacity);
    RingReuse reuse;
    std::vector<u8> source(256);
    for (u32 i = 0; i < source.size(); ++i) {
        source[i] = static_cast<u8>(i * 7);
    }
    const u64 key = RingReuse::Key(0x2'0000'1000, false);
    assert(!reuse.Find(key, 256, source.data(), 0, ring.data(), Capacity));
    // a copy at ring position 4096 (offset 4096)
    std::memcpy(ring.data() + 4096, source.data(), 256);
    reuse.Note(key, 256, 4096);
    assert(reuse.Find(key, 256, source.data(), 4096 + 256, ring.data(), Capacity) == 4096u);
    assert(reuse.reused == 1 && reuse.reused_bytes == 256);
    // another size, another key, the host buffer at the same number: not this copy
    assert(!reuse.Find(key, 128, source.data(), 4352, ring.data(), Capacity));
    assert(!reuse.Find(RingReuse::Key(0x2'0000'2000, false), 256, source.data(), 4352, ring.data(),
                       Capacity));
    assert(!reuse.Find(RingReuse::Key(0x2'0000'1000, true), 256, source.data(), 4352, ring.data(),
                       Capacity));
    // the source changed (last byte): copied again
    source[255] ^= 1;
    assert(!reuse.Find(key, 256, source.data(), 4352, ring.data(), Capacity));
    assert(reuse.changed == 1);
    source[255] ^= 1;
    // within the window, and just past it
    assert(reuse.Find(key, 256, source.data(), 4096 + RingReuse::Window, ring.data(), Capacity));
    assert(!reuse.Find(key, 256, source.data(), 4096 + RingReuse::Window + 1, ring.data(),
                       Capacity));
    // positions past a ring turn map to their offset
    const u64 turned = 3 * Capacity + 8192;
    std::memcpy(ring.data() + 8192, source.data(), 256);
    reuse.Note(key, 256, turned);
    assert(reuse.Find(key, 256, source.data(), turned + 256, ring.data(), Capacity) == 8192u);

    // the allocation rule: the reserve keeps Window bytes before what the GPU finished
    assert(!RingRegionInUse(Capacity, Capacity, 0, RingReuse::Window));
    assert(RingRegionInUse(Capacity + 1, Capacity, 0, 0));
    assert(!RingRegionInUse(Capacity + 100, Capacity, 100, 0));
    assert(RingRegionInUse(Capacity + 100, Capacity, 100, RingReuse::Window));
    assert(!RingRegionInUse(Capacity + 100, Capacity, 100 + RingReuse::Window, RingReuse::Window));
    assert(RingPlace(1, 64, 64, Capacity) == 64);
    assert(RingPlace(Capacity - 64, 128, 64, Capacity) == Capacity);
    assert(RingPlace(Capacity - 128, 128, 64, Capacity) == Capacity - 128);
}

struct Source {
    u64 key;
    u64 size;
    std::vector<u8> data;
};

struct SimResult {
    u64 copies = 0, reused = 0, full = 0, failed = 0, violations = 0, bindings = 0;
};

/// The model: packets of 3-6 constant copies; draws read a small set of shared ranges often
/// (60%) and the game rewrites a source now and then. Submissions close every 20-200 packets;
/// the GPU finishes the oldest closed submission now and then, and when the ring is full, so the
/// ring runs full most of the time. A packet's bindings are read when its submission completes
/// and must hold the bytes its source had when the packet was built.
SimResult Simulate(u64 reserve, u32 seed, u32 packets) {
    std::mt19937_64 rng(seed);
    Ring ring(reserve);
    static constexpr u64 Sizes[] = {64, 64, 256, 256, 256, 1024, 1024, 1024, 4096, 4096, 16384};
    // 40 shared ranges, and a stream of per-object ranges (each read by one draw, like constants
    // the game allocates per draw; one of them is the "fresh" source below).
    std::vector<Source> sources(41);
    for (u32 i = 0; i < sources.size(); ++i) {
        auto& s = sources[i];
        s.key = RingReuse::Key(0x2'0000'0000ull + i * 0x10000ull, false);
        s.size = Sizes[rng() % std::size(Sizes)];
        s.data.resize(16384);
        for (auto& b : s.data) {
            b = static_cast<u8>(rng());
        }
    }
    Source& fresh = sources.back();
    u64 fresh_address = 0x3'0000'0000ull;
    struct Binding {
        u64 offset, size, hash;
    };
    struct Packet {
        u64 tick;
        std::vector<Binding> bindings;
    };
    std::deque<Packet> in_flight;
    std::deque<std::pair<u64, u64>> closed; // submission tick, ring position at its end
    u64 tick = 1;
    u32 until_close = 20;
    SimResult result;
    const auto complete_one = [&] {
        if (closed.empty()) {
            return false;
        }
        const auto [done, end] = closed.front();
        closed.pop_front();
        while (!in_flight.empty() && in_flight.front().tick <= done) {
            for (const auto& b : in_flight.front().bindings) {
                result.violations += Hash(ring.bytes.data() + b.offset, b.size) != b.hash;
            }
            in_flight.pop_front();
        }
        ring.retired = end;
        return true;
    };
    for (u32 p = 0; p < packets; ++p) {
        if (rng() % 100 < 8) { // the game rewrote a shared range
            auto& s = sources[rng() % 40];
            s.data[rng() % s.size] ^= static_cast<u8>(1 + rng() % 255);
        }
        Packet packet{tick, {}};
        const u32 count = 3 + rng() % 4;
        for (u32 c = 0; c < count; ++c) {
            const bool shared = rng() % 100 < 60;
            if (!shared) { // a new per-object range (its bytes: changed from the last one)
                fresh.size = Sizes[rng() % std::size(Sizes)];
                fresh.key = RingReuse::Key(fresh_address, false);
                fresh_address += 0x4000;
                fresh.data[rng() % fresh.size] ^= static_cast<u8>(1 + rng() % 255);
            }
            const auto& s = shared ? sources[rng() % 40] : fresh;
            std::optional<u64> offset =
                ring.reuse.Find(s.key, s.size, s.data.data(), ring.position, ring.bytes.data(),
                                Capacity);
            if (offset) {
                ++result.reused;
            } else {
                offset = ring.Allocate(s.size);
                if (!offset && ++result.full && complete_one()) {
                    offset = ring.Allocate(s.size);
                }
                if (!offset) {
                    ++result.failed; // bound by stage B instead
                    continue;
                }
                std::memcpy(ring.bytes.data() + *offset, s.data.data(), s.size);
                ring.reuse.Note(s.key, s.size, ring.position - s.size);
                ++result.copies;
            }
            // exact: the binding holds the bytes a copy now would
            assert(std::memcmp(ring.bytes.data() + *offset, s.data.data(), s.size) == 0);
            packet.bindings.push_back({*offset, s.size, Hash(s.data.data(), s.size)});
            ++result.bindings;
        }
        in_flight.push_back(std::move(packet));
        if (--until_close == 0) {
            closed.emplace_back(tick++, ring.position);
            until_close = 20 + rng() % 181;
        }
        if (rng() % 1000 < 6) {
            complete_one();
        }
    }
    closed.emplace_back(tick, ring.position);
    while (complete_one()) {
    }
    assert(in_flight.empty());
    return result;
}

void TestModel() {
    for (u32 seed = 1; seed <= 3; ++seed) {
        const auto r = Simulate(RingReuse::Window, seed, 60000);
        std::printf("model seed %u: %llu bindings, %llu copied, %llu reused (%.0f%%), ring full "
                    "%llu times (%llu failed), %llu overwritten early\n",
                    seed, (unsigned long long)r.bindings, (unsigned long long)r.copies,
                    (unsigned long long)r.reused, 100.0 * r.reused / r.bindings,
                    (unsigned long long)r.full, (unsigned long long)r.failed,
                    (unsigned long long)r.violations);
        std::fflush(stdout);
        assert(r.violations == 0);
        assert(r.reused > r.bindings / 4);
        assert(r.full > 0); // the ring ran full: the reserve was tested
    }
    // Control: without the reserve the model does catch reused copies overwritten too early.
    const auto control = Simulate(0, 1, 60000);
    std::printf("control without the reserve: %llu overwritten early\n",
                (unsigned long long)control.violations);
    assert(control.violations > 0);
}

volatile u64 g_bench_sink; // keeps the benchmark's work

/// The copy step of CollectRingBindings for a stream of constant copies: before (allocate and
/// copy) and now (find an identical recent copy, else allocate, copy and note). `shared`: share
/// of copies from ranges many draws read (per-view constants, rewritten once a frame); the rest
/// are per-object ranges, a new guest range each time. `changing`: the shared ranges are
/// rewritten before every use (the worst case: every compare finds a change).
void Bench(u32 copies, double shared, bool changing) {
    std::mt19937_64 rng(7);
    static constexpr u64 Sizes[] = {64, 128, 256, 256, 512, 512, 1024, 1024, 2048, 4096};
    constexpr u64 GuestBytes = 128ull << 20;
    std::vector<u8> guest(GuestBytes);
    for (u64 i = 0; i < GuestBytes; i += 8) {
        const u64 v = rng();
        std::memcpy(guest.data() + i, &v, 8);
    }
    struct Copy {
        u64 address, size;
        bool is_shared;
    };
    std::vector<Copy> trace(copies);
    constexpr u32 NumShared = 48;
    u64 next = 64ull << 20; // per-object constants: the upper half, used in order
    std::vector<u64> shared_size(NumShared);
    for (auto& s : shared_size) {
        s = Sizes[rng() % std::size(Sizes)];
    }
    for (auto& c : trace) {
        if ((rng() % 1000) < shared * 1000) {
            const u32 i = rng() % NumShared;
            c = {i * 0x8000ull, shared_size[i], true};
        } else {
            const u64 size = Sizes[rng() % std::size(Sizes)];
            if (next + size > GuestBytes) {
                next = 64ull << 20;
            }
            c = {next, size, false};
            next = (next + size + 255) & ~255ull;
        }
    }
    constexpr u32 FrameCopies = 23000; // ~5,000 draws of ~4.6 copies
    const auto run = [&](bool reuse_on) {
        Ring ring(RingReuse::Window);
        const auto start = std::chrono::steady_clock::now();
        u64 sink = 0;
        for (u32 n = 0; n < copies; ++n) {
            const Copy& c = trace[n];
            if (n % FrameCopies == 0) { // a new frame: the game wrote its shared constants
                for (u32 i = 0; i < NumShared; ++i) {
                    guest[i * 0x8000ull + (n / FrameCopies) % 64] += 1;
                }
            }
            if (changing && c.is_shared) {
                guest[c.address + n % c.size] += 1;
            }
            const u8* bytes = guest.data() + c.address;
            const u64 key = RingReuse::Key(c.address, false);
            std::optional<u64> offset;
            if (reuse_on) {
                offset = ring.reuse.Find(key, c.size, bytes, ring.position, ring.bytes.data(),
                                         Capacity);
            }
            if (!offset) {
                ring.retired = ring.position; // a GPU that keeps up: the bench measures the copy
                offset = ring.Allocate(c.size);
                std::memcpy(ring.bytes.data() + *offset, bytes, c.size);
                if (reuse_on) {
                    ring.reuse.Note(key, c.size, ring.position - c.size);
                }
            }
            sink += *offset;
        }
        const double ns =
            std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start)
                .count();
        g_bench_sink = sink;
        return std::pair{ns / copies, ring.reuse.reused};
    };
    run(false); // warm up (page faults of the ring)
    double before = 1e30, after = 1e30;
    u64 reused = 0;
    for (int i = 0; i < 3; ++i) {
        before = std::min(before, run(false).first);
        const auto [ns, n] = run(true);
        after = std::min(after, ns);
        reused = n;
    }
    std::printf("bench %3.0f%% shared%s: %.1f ns per copy before, %.1f ns now (%.0f%% less), "
                "%.0f%% reused\n",
                shared * 100, changing ? " (changed before every use)" : "", before, after,
                100.0 * (before - after) / before, 100.0 * reused / copies);
}

} // namespace

int main(int argc, char** argv) {
    TestTable();
    TestModel();
    const bool long_bench = argc > 1 && std::string_view{argv[1]} == "bench";
    const u32 copies = long_bench ? 2'000'000 : 300'000;
    for (const double shared : {0.0, 0.25, 0.5, 0.75}) {
        Bench(copies, shared, false);
    }
    Bench(copies, 0.5, true);
    std::printf("ring-reuse-test: ok\n");
    return 0;
}
