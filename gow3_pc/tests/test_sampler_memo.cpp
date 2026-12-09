// SPDX-License-Identifier: GPL-2.0-or-later
// The per-thread sampler memo (video_core/texture_cache/sampler_memo.h):
// - an answer is found again only for a key equal in every field, the collector tick included;
// - beside a model of the sampler cache (a map, ages touched by each full lookup, a collector that
//   frees samplers whose age is 16 ticks or more behind, as TextureCache::GarbageCollectSamplers
//   does, and hands out new handles), every memo
//   answer is the handle the full lookup gives at that moment, and that handle is alive;
// - a memo that ignored the tick would give out freed handles in the same run (control).
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <map>
#include <random>
#include <tuple>
#include "video_core/texture_cache/sampler_memo.h"

using Memo = VideoCore::SamplerMemo<u64>;

namespace {

void TestKeyFields() {
    Memo memo;
    int owner_a = 0, owner_b = 0;
    const Memo::Key key{0x1234, 0x5678, 0x3f000000, 0, false, &owner_a, 7};
    assert(!memo.Find(key));
    memo.Store(key, 42);
    assert(memo.Find(key) && *memo.Find(key) == 42);
    auto other = key;
    other.raw0 ^= 1;
    assert(!memo.Find(other));
    other = key;
    other.raw1 ^= 1ull << 63;
    assert(!memo.Find(other));
    other = key;
    other.bias_bits = 0;
    assert(!memo.Find(other));
    other = key;
    other.compare_override = 3;
    assert(!memo.Find(other));
    other = key;
    other.is_depth = true;
    assert(!memo.Find(other));
    other = key;
    other.owner = &owner_b;
    assert(!memo.Find(other));
    other = key;
    other.tick = 8; // the collector ran: the answer is not used again
    assert(!memo.Find(other));
    // Tick 0 is never answered (the collector's first run may free samplers of that tick).
    other = key;
    other.tick = 0;
    memo.Store(other, 44);
    assert(!memo.Find(other));
    other.tick = 8;
    // A new answer for the same sampler at a later tick replaces the old one.
    memo.Store(other, 43);
    assert(*memo.Find(other) == 43 && !memo.Find(key));
}

/// The cache as TextureCache keeps it: key -> (handle, age); freed handles are remembered.
struct Model {
    using Key = std::tuple<u64, u64, u32, s32, bool>;
    struct Sampler {
        u64 handle, age;
    };
    std::map<Key, Sampler> samplers;
    std::map<u64, bool> alive;
    u64 next_handle = 1, tick = 0;

    u64 Lookup(const Key& key) {
        auto [it, created] = samplers.try_emplace(key, Sampler{next_handle, tick});
        if (created) {
            alive[next_handle++] = true;
        }
        it->second.age = tick;
        return it->second.handle;
    }
    void Collect() {
        const u64 limit = tick - std::min<u64>(16, tick); // ages up to this one are freed
        for (auto it = samplers.begin(); it != samplers.end();) {
            if (it->second.age <= limit) {
                alive[it->second.handle] = false;
                it = samplers.erase(it);
            } else {
                ++it;
            }
        }
        ++tick;
    }
};

void TestBesideCache() {
    Model model;
    Memo memo, no_tick_memo; // the control forgets the tick
    std::mt19937_64 rng{2026};
    u64 hits = 0, lookups = 0, control_dead = 0;
    int owner = 0;
    for (u32 step = 0; step < 400000; ++step) {
        if (step % 97 == 96) {
            model.Collect();
        }
        // A few samplers used all the time, many used rarely (they age out and come back).
        const u64 which = rng() % 100 < 90 ? rng() % 6 : 6 + rng() % 3000;
        const bool is_depth = which % 5 == 0;
        const Model::Key cache_key{which * 0x9e3779b1ull, which ^ 0xabcdef, which % 3 ? 0 : 0x3f000000,
                                   is_depth ? s32(which % 2) : 0, is_depth};
        Memo::Key key{std::get<0>(cache_key), std::get<1>(cache_key), std::get<2>(cache_key),
                      std::get<3>(cache_key), is_depth, &owner, model.tick};
        ++lookups;
        if (const u64* known = memo.Find(key)) {
            ++hits;
            assert(model.alive[*known]);
            assert(*known == model.Lookup(cache_key));
        } else {
            memo.Store(key, model.Lookup(cache_key));
        }
        auto control_key = key;
        control_key.tick = 1; // always the same tick: as if the memo did not look at it
        if (const u64* known = no_tick_memo.Find(control_key)) {
            control_dead += !model.alive[*known];
        } else {
            no_tick_memo.Store(control_key, model.Lookup(cache_key));
        }
    }
    std::printf("sampler memo: %llu of %llu lookups from the memo; the control without the tick "
                "gave out %llu freed handles\n",
                static_cast<unsigned long long>(hits), static_cast<unsigned long long>(lookups),
                static_cast<unsigned long long>(control_dead));
    assert(hits > lookups / 2);
    assert(control_dead > 0);
}

} // namespace

int main() {
    TestKeyFields();
    TestBesideCache();
    std::puts("sampler memo: all tests passed");
    return 0;
}
