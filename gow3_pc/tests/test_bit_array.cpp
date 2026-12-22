// Unit test of the range tests of Common::BitArray (gpu/shadps4/common/bit_array.h), which the page
// tracker answers "any page modified" and "every page GPU-modified" with: AllInRange and AnyInRange
// against a look at every bit.
#include <bit>
#include <cstdio>
#include <iterator>
#include <random>
#include <utility>

#include "common/bit_array.h"

namespace {

int failures = 0;

void Check(bool ok, const char* what, int line) {
    if (!ok && failures++ < 20) {
        std::printf("FAIL line %d: %s\n", line, what);
    }
}
#define CHECK(expr) Check((expr), #expr, __LINE__)

constexpr size_t Bits = 1024; // a region of the page tracker: 4 MiB in 4 KiB pages
using Array = Common::BitArray<Bits>;

void Compare(const Array& array, size_t start, size_t end) {
    bool all = true, any = false;
    for (size_t i = start; i < end; ++i) {
        all &= array.Get(i);
        any |= array.Get(i);
    }
    CHECK(array.AllInRange(start, end) == all);
    CHECK(array.AnyInRange(start, end) == any);
}

} // namespace

int main() {
    Array empty, full;
    full.Fill();
    // Every range at the ends of the words, and one clear bit at every place of a full array.
    for (size_t start = 0; start < 200; ++start) {
        for (size_t end = start + 1; end <= 200; ++end) {
            Compare(empty, start, end);
            Compare(full, start, end);
        }
        Compare(full, start, Bits);
    }
    for (size_t clear = 0; clear < Bits; ++clear) {
        Array array = full;
        array.Unset(clear);
        const std::pair<size_t, size_t> ranges[] = {{0, Bits},     {clear, clear + 1}, {0, clear + 1},
                                                    {clear, Bits}, {64, 128},          {63, 65}};
        for (const auto& [start, end] : ranges) {
            Compare(array, start, end);
        }
        if (clear) {
            Compare(array, 0, clear);
        }
        if (clear + 1 < Bits) {
            Compare(array, clear + 1, Bits);
        }
    }
    std::mt19937_64 rng{1};
    Array array;
    for (int step = 0; step < 200000; ++step) {
        const size_t start = rng() % Bits;
        const size_t end = start + 1 + rng() % (Bits - start);
        if (rng() % 4 == 0) {
            array.UnsetRange(start, start + 1 + rng() % (end - start));
        } else if (rng() % 4 == 0) {
            array.SetRange(start, end);
        }
        const size_t from = rng() % Bits;
        Compare(array, from, from + 1 + rng() % (Bits - from));
    }
    if (failures) {
        std::printf("bit array test: %d failures\n", failures);
        return 1;
    }
    std::printf("bit array test: all checks passed\n");
    return 0;
}
