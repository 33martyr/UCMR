// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <cstdint>
#include <span>

namespace Vulkan {

/// Guest addresses a shader reads through computed pointers ("pointers" DMA sync mode): every
/// dword pair of `data` (a V# base or a raw 48-bit pointer) that falls in the direct memory range
/// [0x10'0000'0000, 0x30'0000'0000). The 4 KiB page base of each one not in `bases` yet is
/// appended, in the order found, so calling this for several shader stages of one draw leaves one
/// list with every window once.
template <typename Bases>
void AddDmaWindowBases(std::span<const uint32_t> data, Bases& bases) {
    for (size_t i = 0; i + 1 < data.size(); ++i) {
        const uint64_t address = data[i] | (uint64_t(data[i + 1] & 0xFFFF) << 32);
        if (address < 0x10'0000'0000ULL || address >= 0x30'0000'0000ULL) {
            continue;
        }
        const uint64_t base = address & ~uint64_t(0xFFF);
        if (std::ranges::find(bases, base) == bases.end()) {
            bases.push_back(base);
        }
    }
}

} // namespace Vulkan
