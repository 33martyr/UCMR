// SPDX-License-Identifier: GPL-2.0-or-later
// gow3 14 Dec 2026: when the render pass merges for tile-based GPUs are on.

#pragma once

#include <atomic>
#include <cstdlib>

namespace Vulkan {

/// gow3: true when the Vulkan driver is MoltenVK. Instance sets it once, after it reads the
/// driver's properties and before the first draw.
inline std::atomic<bool> g_driver_is_moltenvk{false};

/// gow3: whether one of the render pass merges (GOW3_COLORLESS_JOIN, GOW3_MOTION_JOIN,
/// GOW3_TRIM_EMPTY_TARGETS, GOW3_KEEP_DEPTH_WRITABLE, GOW3_DEPTH_READ_SHARED,
/// GOW3_KEEP_CLEARED_PASS) is on. `=0` turns it off and `=1` on; unset, it is on only under
/// MoltenVK. On a tile-based GPU every pass break stores and reloads each attachment, so the
/// merges save memory traffic and frame time there; on the other drivers they were measured to
/// change neither, so those keep the plain path.
inline bool RenderPassMergeEnabled(const char* variable) {
    const char* env = std::getenv(variable);
    if (env && env[0] == '0') {
        return false;
    }
    if (env && env[0] == '1') {
        return true;
    }
    return g_driver_is_moltenvk.load(std::memory_order_relaxed);
}

} // namespace Vulkan
