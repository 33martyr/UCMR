// SPDX-License-Identifier: GPL-2.0-or-later
// gow3 22 Dec 2026: comparing small objects of a fixed size in place, for tests made on every draw.
// The compiler turns a memcmp of more than a few words into a call of the C library, which looks for
// the first difference. The 60 to 500 bytes compared here are nearly always equal: reading them all
// with vector registers takes less time than the call.
#pragma once

#include <array>
#include <cstddef>
#include <cstring>
#include <type_traits>

#include "common/types.h"

namespace Common {

/// std::memcmp(a, b, Size) == 0. No early exit, so that the loop can run on vector registers.
template <size_t Size>
[[nodiscard]] inline bool SameBytes(const void* a, const void* b) noexcept {
    const auto* x = static_cast<const u8*>(a);
    const auto* y = static_cast<const u8*>(b);
    u64 differ = 0;
    size_t at = 0;
    for (; at + sizeof(u64) <= Size; at += sizeof(u64)) {
        u64 p, q;
        std::memcpy(&p, x + at, sizeof(p));
        std::memcpy(&q, y + at, sizeof(q));
        differ |= p ^ q;
    }
    if (at + sizeof(u32) <= Size) {
        u32 p, q;
        std::memcpy(&p, x + at, sizeof(p));
        std::memcpy(&q, y + at, sizeof(q));
        differ |= p ^ q;
        at += sizeof(u32);
    }
    for (; at < Size; ++at) {
        differ |= u64(x[at] ^ y[at]);
    }
    return differ == 0;
}

/// The inputs of the last time some work was done, for work whose result depends on nothing else:
/// when they are the same again, byte for byte, its result stands and it can be left out. One object
/// serves one place in the code, which always passes the same types.
template <size_t Capacity>
class LastInputs {
public:
    /// True: these are the inputs of the call before. False: they were not, but are remembered now
    /// (the caller does the work).
    template <typename... Parts>
    [[nodiscard]] bool Repeat(const Parts&... parts) noexcept {
        static_assert((std::is_trivially_copyable_v<Parts> && ...));
        constexpr size_t total = (sizeof(Parts) + ...);
        static_assert(total <= Capacity);
        size_t at = 0;
        const auto same = [&]<typename Part>(const Part& part) {
            const u8* const kept = bytes.data() + at;
            at += sizeof(Part);
            return SameBytes<sizeof(Part)>(kept, &part);
        };
        if (size == total && (same(parts) && ...)) {
            return true;
        }
        at = 0;
        ((std::memcpy(bytes.data() + at, &parts, sizeof(Parts)), at += sizeof(Parts)), ...);
        size = total;
        return false;
    }

    /// The next call is no repeat, whatever its inputs.
    void Forget() noexcept {
        size = 0;
    }

private:
    size_t size = 0; ///< bytes remembered, 0: nothing
    std::array<u8, Capacity> bytes{};
};

} // namespace Common
