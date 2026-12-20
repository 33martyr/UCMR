// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

#include <xxhash.h>

namespace Vulkan {

/// gow3 19 Dec 2026: the driver's pipeline cache as it is stored between sessions: its data with a
/// checksum behind it. A driver checks the header of such data only, so a file damaged further in is
/// caught here. One larger than MaxDriverCacheBytes is refused, too: shaders a later version of the
/// project replaced stay in it for good, and starting afresh is how they leave.
inline constexpr std::size_t MaxDriverCacheBytes = 128u << 20;

inline void SealDriverCache(std::vector<std::uint8_t>& data) {
    const std::uint64_t sum = XXH3_64bits(data.data(), data.size());
    data.resize(data.size() + sizeof(sum));
    std::memcpy(data.data() + data.size() - sizeof(sum), &sum, sizeof(sum));
}

/// Takes the checksum off; false (and no data) when it does not fit or the data is too large.
[[nodiscard]] inline bool OpenDriverCache(std::vector<std::uint8_t>& data) {
    std::uint64_t sum{};
    if (data.size() > sizeof(sum) && data.size() - sizeof(sum) <= MaxDriverCacheBytes) {
        const std::size_t size = data.size() - sizeof(sum);
        std::memcpy(&sum, data.data() + size, sizeof(sum));
        data.resize(size);
        if (XXH3_64bits(data.data(), size) == sum) {
            return true;
        }
    }
    data.clear();
    return false;
}

} // namespace Vulkan
