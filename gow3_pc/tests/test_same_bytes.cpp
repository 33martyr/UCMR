// Unit test of the in-place comparisons made for every draw (gpu/shadps4/common/same_bytes.h):
// SameBytes against std::memcmp for many sizes and unaligned starts, with every single byte of the
// range flipped once and the bytes around it changed; LastInputs against a model that keeps a copy
// of the inputs of the call before.
#include <array>
#include <cstdio>
#include <cstring>
#include <limits>
#include <random>
#include <utility>

#include "common/same_bytes.h"

namespace {

int failures = 0;

void Check(bool ok, const char* what, int line) {
    if (!ok) {
        std::printf("FAIL line %d: %s\n", line, what);
        ++failures;
    }
}
#define CHECK(expr) Check((expr), #expr, __LINE__)

template <size_t Size>
void TestSize(std::mt19937& random) {
    constexpr size_t margin = 16;
    std::array<u8, Size + 2 * margin> a{}, b{};
    for (int round = 0; round < 8; ++round) {
        const size_t at_a = margin - random() % 8, at_b = margin - random() % 8;
        u8* const x = a.data() + at_a;
        u8* const y = b.data() + at_b;
        for (u8& byte : a) {
            byte = static_cast<u8>(random());
        }
        for (u8& byte : b) {
            byte = static_cast<u8>(random()); // the bytes around the range differ
        }
        CHECK(Common::SameBytes<Size>(x, y) == (std::memcmp(x, y, Size) == 0));
        std::memcpy(y, x, Size);
        CHECK(Common::SameBytes<Size>(x, y));
        for (size_t i = 0; i < Size; ++i) {
            const u8 bit = static_cast<u8>(1u << (random() % 8));
            y[i] ^= bit;
            CHECK(!Common::SameBytes<Size>(x, y));
            y[i] ^= bit;
        }
        // The same bit flipped in two words must not cancel out.
        if (Size > 8) {
            y[0] ^= 1;
            y[8] ^= 1;
            CHECK(!Common::SameBytes<Size>(x, y));
        }
    }
}

template <size_t... Sizes>
void TestSizes(std::mt19937& random, std::index_sequence<Sizes...>) {
    (TestSize<Sizes + 1>(random), ...);
}

/// Inputs of different kinds, as a draw's: floats, a bit field, small integers, a flag.
struct Rect {
    float x, y, width, height;
};
struct Control {
    u32 test : 1;
    u32 write : 1;
    u32 func : 3;
    u32 : 27;
};
struct Inputs {
    std::array<Rect, 16> rects{};
    Control control{};
    u16 index = 0;
    u8 kind = 0;
    bool flag = false;
    u64 address = 0;
};

bool SameInputs(const Inputs& a, const Inputs& b) {
    return std::memcmp(&a.rects, &b.rects, sizeof(a.rects)) == 0 &&
           std::memcmp(&a.control, &b.control, sizeof(a.control)) == 0 && a.index == b.index &&
           a.kind == b.kind && a.flag == b.flag && a.address == b.address;
}

void TestLastInputs(u32 seed, u32 steps) {
    std::mt19937 random{seed};
    Common::LastInputs<288> last;
    Inputs inputs, before;
    bool known = false; // whether `before` holds the inputs of the call before
    u32 repeats = 0, changes = 0;
    for (u32 step = 0; step < steps; ++step) {
        switch (random() % 12) {
        case 0:
            inputs.rects[random() % 16].width = static_cast<float>(random() % 3);
            break;
        case 1:
            inputs.control.func = random() % 8;
            break;
        case 2:
            inputs.index = static_cast<u16>(random() % 4);
            break;
        case 3:
            inputs.kind = static_cast<u8>(random() % 4);
            break;
        case 4:
            inputs.flag = !inputs.flag;
            break;
        case 5:
            inputs.address ^= 1ull << (random() % 64);
            break;
        case 6:
            last.Forget();
            known = false;
            break;
        default: // the same inputs again
            break;
        }
        const bool repeat = last.Repeat(inputs.rects, inputs.control, inputs.index, inputs.kind,
                                        inputs.flag, inputs.address);
        CHECK(repeat == (known && SameInputs(inputs, before)));
        ++(repeat ? repeats : changes);
        before = inputs;
        known = true;
    }
    CHECK(repeats > steps / 4 && changes > steps / 8); // both answers were asked for
}

void TestLastInputsEdges() {
    Common::LastInputs<8> last;
    // Bytes count, not values: a NaN equals itself, 0 and -0 differ.
    const float nan = std::numeric_limits<float>::quiet_NaN();
    CHECK(!last.Repeat(nan));
    CHECK(last.Repeat(nan));
    CHECK(!last.Repeat(0.0f));
    CHECK(!last.Repeat(-0.0f));
    CHECK(last.Repeat(-0.0f));
    // A call with new inputs replaces the ones kept, also those that were equal.
    CHECK(!last.Repeat(1u, 2u));
    CHECK(!last.Repeat(1u, 3u));
    CHECK(last.Repeat(1u, 3u));
    CHECK(!last.Repeat(1u, 2u));
    last.Forget();
    CHECK(!last.Repeat(1u, 2u));
    CHECK(last.Repeat(1u, 2u));
    // Nothing kept yet is not the same as zeros.
    Common::LastInputs<8> fresh;
    CHECK(!fresh.Repeat(0ull));
    CHECK(fresh.Repeat(0ull));
}

} // namespace

int main() {
    std::mt19937 random{1};
    TestSizes(random, std::make_index_sequence<80>{});
    TestSize<255>(random);
    TestSize<256>(random);
    TestSize<296>(random); // Vulkan::RenderState
    TestSize<384>(random); // the viewport registers
    TestLastInputs(2, 200000);
    TestLastInputsEdges();
    if (failures) {
        std::printf("%d checks failed\n", failures);
        return 1;
    }
    std::printf("same bytes: all checks passed\n");
    return 0;
}
