// SPDX-License-Identifier: GPL-2.0-or-later
// gow3: the PS4's user address range, the one place the video core takes its bounds from.
#pragma once
#include <cstdint>

namespace Core {
/// The guest's memory is placed in [UserAddressBegin, UserAddressEnd) (AddressSpace::GetUsableRegions,
/// the runtime's USER_MIN / USER_MAX). Where in it the memory starts depends on the host: from
/// 0x10'0000'0000 on Windows and Linux, from 0x70'0000'0000 on macOS on Apple silicon, where the GPU's
/// own range sits below it.
inline constexpr uint64_t UserAddressBegin = 0x10'0000'0000ULL;
inline constexpr uint64_t UserAddressEnd = 0xfc'0000'0000ULL;
} // namespace Core
