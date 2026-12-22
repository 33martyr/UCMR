// SPDX-License-Identifier: GPL-2.0-or-later
// gow3 22 Dec 2026: what the graphics card is doing, for the performance log ("Perf card (5 s)"): its clocks against
// their maximum, load, power, temperature and what holds the clocks back. A frame that waits for the card looks the
// same in the log whether the picture is heavy or the card runs at a tenth of its clock; this line tells them apart.
#pragma once

#include <string>

namespace Gow3CardState {

struct Readings { // -1: the driver does not say
    int clock_mhz = -1, clock_max_mhz = -1, memory_mhz = -1, memory_max_mhz = -1;
    int load_percent = -1, power_w = -1, power_limit_w = -1, temperature_c = -1;
    long long reasons = -1; ///< NVML's clock event reasons, one bit each
};

/// The reasons in words, "" when nothing holds the clocks back (or the card is only idle).
std::string ReasonsText(long long reasons);
/// The line's text after "Perf card (5 s): ", "" without any clock reading.
std::string Text(const Readings& r);
/// Reads the NVIDIA card named like the Vulkan device through NVML, which comes with the driver on Windows and Linux.
/// Everything stays -1 on other cards and systems. Only for the log thread: it takes up to some milliseconds.
Readings Read(const std::string& vulkan_device);

} // namespace Gow3CardState
