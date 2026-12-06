// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <string_view>

namespace Vulkan {

/// "auto" turns low video memory mode on at this largest device-local heap size or below.
inline constexpr uint64_t LowVideoMemoryAutoLimit = uint64_t{4608} << 20;

/// Whether low video memory mode is on for the GOW3_LOW_VRAM setting (null when unset) and the
/// largest DEVICE_LOCAL heap: "1" turns it on; "auto" turns it on for any GPU whose largest
/// device-local heap is at most 4.5 GiB, integrated or discrete (small carve-out APUs get it,
/// big unified-memory heaps do not); anything else leaves it off.
inline bool LowVideoMemoryWanted(const char* setting, uint64_t largest_local) {
    if (!setting) {
        return false;
    }
    if (setting[0] == '1') {
        return true;
    }
    return std::string_view{setting} == "auto" && largest_local <= LowVideoMemoryAutoLimit;
}

} // namespace Vulkan
