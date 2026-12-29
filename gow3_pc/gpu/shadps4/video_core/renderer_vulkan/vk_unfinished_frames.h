// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <array>
#include <cstdint>

namespace Vulkan {

/// Which frames of a new scene are not shown because many of their draws were left out while their
/// shaders were still being built in the background (shown, those objects are flat grey shapes).
/// The last finished picture stays up instead. A single new object in a running scene never holds
/// the picture: only a frame without a quarter of its draws starts it, and it ends with the first
/// complete frame, when no shader has been finished for a while (one that cannot be built), or
/// after MaxHoldMs.
class UnfinishedFrames {
public:
    static constexpr uint64_t MaxHoldMs = 4000;
    static constexpr uint64_t NoProgressMs = 1000;
    static constexpr uint64_t MinMissing = 16;

    /// Whether to leave out this frame: `missing` of its `draws` waited for their shaders. `built`
    /// changes with every shader or pipeline the background threads finish.
    bool Hold(uint64_t missing, uint64_t draws, uint64_t built, uint64_t now_ms) {
        const bool new_scene = missing >= MinMissing && missing * 4 >= draws;
        if (!new_scene) {
            gave_up = false;
        }
        if (!holding) {
            if (!new_scene || gave_up) {
                return false;
            }
            holding = true;
            start_ms = progress_ms = now_ms;
            last_built = built;
            held_frames = 0;
        } else if (built != last_built) {
            last_built = built;
            progress_ms = now_ms;
        }
        const bool too_long =
            now_ms - start_ms >= MaxHoldMs || now_ms - progress_ms >= NoProgressMs;
        if (missing == 0 || too_long) {
            holding = false;
            gave_up = missing != 0;
            return false;
        }
        ++held_frames;
        return true;
    }

    bool Holding() const {
        return holding;
    }
    /// Of the hold that is running, or of the last one.
    uint64_t HeldFrames() const {
        return held_frames;
    }
    uint64_t StartMs() const {
        return start_ms;
    }

private:
    bool holding{};
    bool gave_up{}; ///< shown unfinished: no new hold before a frame that is mostly complete
    uint64_t start_ms{}, progress_ms{}, last_built{}, held_frames{};
};

/// The grey of a colour's brightness. A game may start a scene with a glaring colour (Uncharted 3's ships with pure
/// red) that a finished picture covers everywhere. Greys stay exactly as they are.
inline std::array<float, 4> WithoutHue(std::array<float, 4> c) {
    if (c[0] != c[1] || c[1] != c[2]) {
        c[0] = c[1] = c[2] = 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];
    }
    return c;
}

} // namespace Vulkan
