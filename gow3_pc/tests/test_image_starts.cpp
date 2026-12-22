// Unit test of the notes of where images start
// (gpu/shadps4/video_core/texture_cache/image_starts.h), driven the way
// TextureCache::InvalidateMemoryFromGPU drives them, against the list of images itself: when the
// notes say that no image starts at an address, none may.
#include <cstdio>
#include <random>
#include <vector>

#include "video_core/texture_cache/image_starts.h"

namespace {

int failures = 0;

void Check(bool ok, const char* what, int line) {
    if (!ok && failures++ < 20) {
        std::printf("FAIL line %d: %s\n", line, what);
    }
}
#define CHECK(expr) Check((expr), #expr, __LINE__)

constexpr u32 PageBits = VideoCore::ImageStarts::PageBits;

struct Cache {
    VideoCore::ImageStarts starts;
    std::vector<u64> images; ///< start addresses
    u64 generation = 0;
    unsigned long long hits = 0, misses = 0, notes = 0;

    void Register(u64 start) {
        ++generation;
        images.push_back(start);
    }
    void Unregister(size_t index) {
        ++generation;
        images.erase(images.begin() + static_cast<std::ptrdiff_t>(index));
    }
    void InvalidateMemoryFromGPU(u64 address) {
        bool starts_here = false;
        for (const u64 start : images) {
            starts_here |= start == address;
        }
        if (starts.NoneAt(address, generation)) {
            ++hits;
            CHECK(!starts_here);
            return;
        }
        ++misses;
        if (starts.Noted(address, generation)) {
            return; // an image may start here: only the walk over the images
        }
        ++notes;
        starts.Begin(address, generation);
        for (const u64 start : images) {
            if (start >> PageBits == address >> PageBits) {
                starts.Add(start);
            }
        }
        CHECK(starts.Noted(address, generation));
        CHECK(starts.NoneAt(address, generation) ? !starts_here : true);
    }
};

/// Images come and go between writes to a few pages; `sharing` pages share each slot of the notes.
void Random(u64 seed, u32 change_one_in, u32 pages, u32 sharing) {
    std::mt19937_64 rng{seed};
    Cache cache;
    const auto address = [&] {
        // Pages 256 apart fall into the same slot.
        const u64 page = rng() % pages + (rng() % sharing) * 256;
        return 0x1100000000ull + (page << PageBits) + (rng() % 64) * 256;
    };
    for (int step = 0; step < 200000; ++step) {
        if (rng() % change_one_in == 0) {
            if (cache.images.size() > 40 || (!cache.images.empty() && rng() % 2)) {
                cache.Unregister(rng() % cache.images.size());
            } else {
                cache.Register(address());
            }
            continue;
        }
        cache.InvalidateMemoryFromGPU(address());
    }
    CHECK(cache.hits > 1000); // the short cut is taken at all
    if (change_one_in >= 1000 && sharing == 1) {
        CHECK(cache.hits > cache.misses);
    }
    if (sharing == 1) {
        // Each page has its own slot: noted once per generation at most.
        CHECK(cache.notes <= (cache.generation + 1) * pages);
    }
}

/// A page full of images that is written again and again: noted by the first write, never again,
/// also where the write is at an image or shares a bit with one.
void Settles() {
    Cache cache;
    for (u64 i = 0; i < 40; ++i) {
        cache.Register(0x1100000000ull + i * 0x5000);
    }
    for (int round = 0; round < 3; ++round) {
        for (u64 address = 0x1100000000ull; address < 0x1100100000ull; address += 0x800) {
            cache.InvalidateMemoryFromGPU(address);
        }
    }
    CHECK(cache.notes == 1);
    CHECK(cache.hits > 0 && cache.misses > 3 * 40);
    cache.Register(0x1100000800ull);
    cache.InvalidateMemoryFromGPU(0x1100000800ull);
    cache.InvalidateMemoryFromGPU(0x1100000800ull);
    CHECK(cache.notes == 2);
}

void Edges() {
    VideoCore::ImageStarts starts;
    CHECK(!starts.NoneAt(0, 0)); // nothing noted yet, not even with the first generation
    CHECK(!starts.NoneAt(0x1234567, 0));
    CHECK(!starts.Noted(0, 0) && !starts.Noted(0x1234567, 0));
    starts.Begin(0x100000, 5);
    CHECK(starts.Noted(0x100000, 5) && starts.Noted(0x1FFFFF, 5) && !starts.Noted(0x100000, 6));
    CHECK(!starts.Noted(0x200000, 5) && !starts.Noted(0x100000 + (u64{256} << PageBits), 5));
    CHECK(starts.NoneAt(0x100000, 5) && starts.NoneAt(0x1FFFFF, 5));
    CHECK(!starts.NoneAt(0x100000, 6)); // an image was registered since
    CHECK(!starts.NoneAt(0x0FFFFF, 5) && !starts.NoneAt(0x200000, 5)); // other pages
    CHECK(!starts.NoneAt(0x100000 + (u64{256} << PageBits), 5));       // the same slot, another page
    starts.Add(0x140000);
    CHECK(!starts.NoneAt(0x140000, 5) && starts.Noted(0x140000, 5));
    starts.Begin(0x100000, 6);
    starts.Add(0x140000 + (u64{256} << PageBits)); // not in the noted page
    CHECK(starts.NoneAt(0x140000, 6));
}

} // namespace

int main() {
    Edges();
    Settles();
    for (u64 seed = 1; seed <= 4; ++seed) {
        Random(seed, 5, 3, 3);
        Random(seed, 200, 3, 3);
        Random(seed, 1000, 40, 1);
    }
    if (failures) {
        std::printf("image starts test: %d failures\n", failures);
        return 1;
    }
    std::printf("image starts test: all checks passed\n");
    return 0;
}
