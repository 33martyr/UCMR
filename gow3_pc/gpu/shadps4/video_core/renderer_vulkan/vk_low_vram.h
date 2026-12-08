// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <string_view>

namespace Vulkan {

/// "auto" turns low video memory mode on at this largest device-local heap size or below.
inline constexpr uint64_t LowVideoMemoryAutoLimit = uint64_t{4608} << 20;

/// Whether low video memory mode is on for the GOW3_LOW_VRAM setting (null when unset), the
/// largest DEVICE_LOCAL heap and the kind of GPU: "1" turns it on; "auto", and no setting at all,
/// turn it on for a discrete GPU whose largest device-local heap is at most 4.5 GiB; anything
/// else leaves it off.
/// 8 Dec 2026: auto is the default. A 4 GB card (RTX 3050 Laptop, ~3.3 GiB budget beside the
/// desktop's own use) went over its budget in Uncharted 3 multiplayer with the full reserves
/// (3.5 GiB, 20-30 FPS: what does not fit is moved to system memory) and stayed at 60 with the
/// small ones. Integrated GPUs are left out of auto: their memory is the system's anyway, and
/// their drivers allocate slowly, which is what the reserves are for (Radeon 780M hitches).
inline bool LowVideoMemoryWanted(const char* setting, uint64_t largest_local, bool integrated) {
    if (setting && setting[0] == '1') {
        return true;
    }
    if (setting && setting[0] && std::string_view{setting} != "auto") {
        return false;
    }
    return !integrated && largest_local <= LowVideoMemoryAutoLimit;
}

} // namespace Vulkan
