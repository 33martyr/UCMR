// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <algorithm>
#include <chrono>

namespace Libraries::VideoOut {

/// How long the game's notice of a flip is held back, with a frame limit.
///
/// Below what the machine can draw, every finished frame waits for its slot under the limit, and
/// the input it was made with gets that much older. The game begins its next frame when it learns
/// of a flip: told later by the time the frames would only wait, it reads the controller later and
/// the same number of frames shows newer input.
///
/// The hold follows the spare time of the frames before. It leaves a quarter of a frame in
/// reserve, grows in steps while every frame of a while had more than that, and gives way at once
/// when a frame was nearly late, then waits longer before it grows again. A shorter hold shows in
/// the frames begun after it: the few already on their way shorten it again only when they are
/// really late.
class FlipNotice {
public:
    using Duration = std::chrono::nanoseconds;

    /// A frame was shown that was finished `early` before its slot (zero or less: not in time),
    /// with `period` between slots. Returns the hold for the notice of its flip.
    Duration Next(Duration early, Duration period) {
        const Duration reserve = period / 4;
        if (early < reserve / 2) {
            if (early <= Duration::zero() || frames >= FramesUnderWay - SettleFrames) {
                hold = std::max(hold - (reserve - early), Duration::zero());
                Observe(-SettleFrames);
            } else {
                ++frames;
            }
            return hold;
        }
        least = std::min(least, early);
        if (++frames >= WindowFrames) {
            hold = std::clamp(hold + (least - reserve) / 2, Duration::zero(), period * 3 / 4);
            Observe(0);
        }
        return hold;
    }

    /// No limit, a movie: the notice comes with the flip.
    void Reset() {
        hold = Duration::zero();
        Observe(0);
    }

private:
    static constexpr int WindowFrames = 30;
    static constexpr int SettleFrames = 90;
    static constexpr int FramesUnderWay = 4;

    void Observe(int from) {
        frames = from;
        least = Duration::max();
    }

    Duration hold{};
    Duration least = Duration::max(); ///< the least spare time of the frames observed
    int frames = 0;
};

} // namespace Libraries::VideoOut
