// The stub space near the guest image (src/near_reserve.cpp): ninja -C out/gpu near-reserve-test.
#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

#include "near_reserve.h"
#include "test_memory.h"

namespace {

constexpr uint64_t KiB = 1024;

void TestCursor() {
    std::atomic<uint64_t> used{0};
    const uint64_t size = 1024 * KiB;
    // requests are rounded up to 64 KiB and come out 64 KiB-aligned, one after the other
    assert(near_reserve_take_offset(used, size, 1) == 0);
    assert(near_reserve_take_offset(used, size, 64 * KiB) == 64 * KiB);
    assert(near_reserve_take_offset(used, size, 65 * KiB) == 128 * KiB);
    assert(used.load() == 256 * KiB);
    // too large: none, and the rest stays for a smaller one
    assert(near_reserve_take_offset(used, size, 800 * KiB) == kNearNone);
    assert(used.load() == 256 * KiB);
    assert(near_reserve_take_offset(used, size, 768 * KiB) == 256 * KiB);
    assert(near_reserve_take_offset(used, size, 1) == kNearNone);
    assert(near_reserve_take_offset(used, size, 0) == kNearNone);
    assert(used.load() == size);

    // threads taking pieces at once get disjoint pieces inside the range
    std::atomic<uint64_t> shared{0};
    const uint64_t range = 16 * 1024 * KiB;
    constexpr int kThreads = 8, kTries = 64;
    std::vector<std::vector<uint64_t>> taken(kThreads);
    std::vector<std::thread> threads;
    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([&, t] {
            for (int i = 0; i < kTries; ++i) {
                const uint64_t bytes = (t % 2 ? 64 : 100) * KiB;   // 64 KiB or 128 KiB pieces
                const uint64_t at = near_reserve_take_offset(shared, range, bytes);
                if (at != kNearNone) taken[t].push_back(at | (bytes > 64 * KiB ? 1 : 0));
            }
        });
    }
    for (auto &thread : threads) thread.join();
    std::vector<uint8_t> owner(range / (64 * KiB), 0);
    uint64_t total = 0;
    for (const auto &list : taken) {
        for (const uint64_t entry : list) {
            const uint64_t at = entry & ~uint64_t{1}, pieces = (entry & 1) ? 2 : 1;
            assert(at % (64 * KiB) == 0 && at + pieces * 64 * KiB <= range);
            for (uint64_t p = 0; p < pieces; ++p) {
                assert(!owner[at / (64 * KiB) + p]);
                owner[at / (64 * KiB) + p] = 1;
            }
            total += pieces * 64 * KiB;
        }
    }
    assert(total == shared.load() && total <= range);
}

void TestNearMemory() {
    const uint64_t image_size = 4 * 1024 * KiB;
    unsigned char *image = TestCodeMemory(image_size);
    assert(image);
    unsigned char *base = near_reserve_map(image, image_size, kNearReserveSize);
    assert(base);
    const int64_t from_start = static_cast<int64_t>(reinterpret_cast<uintptr_t>(base)) -
                               static_cast<int64_t>(reinterpret_cast<uintptr_t>(image));
    const int64_t from_end = static_cast<int64_t>(reinterpret_cast<uintptr_t>(base + kNearReserveSize)) -
                             static_cast<int64_t>(reinterpret_cast<uintptr_t>(image + image_size));
    // within +-1.5 GiB of the image, not overlapping it, 64 KiB-aligned
    assert(reinterpret_cast<uintptr_t>(base) % kNearPiece == 0);
    assert(from_start >= -static_cast<int64_t>(kNearReach) && from_end <= static_cast<int64_t>(kNearReach));
    const uintptr_t at = reinterpret_cast<uintptr_t>(base), start = reinterpret_cast<uintptr_t>(image);
    assert(at + kNearReserveSize <= start || at >= start + image_size);
    if (at > start) assert(at >= start + image_size + kNearPiece);   // the guard gap after the image

    std::atomic<uint64_t> used{0};
    const uint64_t rw = near_reserve_take_offset(used, kNearReserveSize, 4096);
    const uint64_t rwx = near_reserve_take_offset(used, kNearReserveSize, 4096);
    assert(rw != kNearNone && rwx != kNearNone && rw != rwx);
    assert(near_reserve_commit(base + rw, kNearPiece, false));
    assert(near_reserve_commit(base + rwx, kNearPiece, true));
    std::memset(base + rw, 0x5a, kNearPiece);
    assert(base[rw + kNearPiece - 1] == 0x5a);
    // mov eax, 42; ret
    static const unsigned char code[] = {0xb8, 0x2a, 0x00, 0x00, 0x00, 0xc3};
    std::memcpy(base + rwx, code, sizeof code);
    TestCodeChanged(base + rwx, sizeof code);
    using Function = int (*)();
    assert(reinterpret_cast<Function>(base + rwx)() == 42);
    TestCodeFree(image, image_size);
}

}  // namespace

int main() {
    TestCursor();
    TestNearMemory();
    // the runtime's reserve does nothing before it is made
    assert(near_reserve_take(4096, false) == nullptr);
    std::puts("near-reserve-test: all passed");
    return 0;
}
