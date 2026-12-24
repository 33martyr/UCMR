// SPDX-License-Identifier: GPL-2.0-or-later
// FlipNotice: how long the game's notice of a flip is held back under a frame limit. A small model of the
// game stands in for the rest: a frame begins when the game hears of a flip and is finished `work` later.

#include "core/libraries/videoout/flip_notice.h"

#include <cassert>
#include <cstdio>
#include <functional>

using Libraries::VideoOut::FlipNotice;
using namespace std::chrono_literals;
using Ns = std::chrono::nanoseconds;

namespace {
constexpr Ns Period = 10ms;

struct Outcome {
    Ns hold{};     ///< the last hold
    Ns most{};     ///< the longest one
    int late = 0;  ///< frames not finished at their slot
};

/// `frames` flips; frame i needs work(i) from its beginning, two slots before its own.
Outcome Play(FlipNotice& notice, int frames, const std::function<Ns(int)>& work) {
    Outcome out;
    Ns holds[2]{}; // of the notices the next two frames began with
    for (int i = 0; i < frames; ++i) {
        const Ns early = 2 * Period - holds[0] - work(i);
        out.late += early < 0ns;
        holds[0] = holds[1];
        holds[1] = out.hold = notice.Next(early, Period);
        out.most = std::max(out.most, out.hold);
        assert(out.hold >= 0ns && out.hold <= Period * 3 / 4);
    }
    return out;
}
} // namespace

int main() {
    // Steady frames with 6 ms to spare: held back until the reserve is left, none late.
    FlipNotice steady;
    const Outcome calm = Play(steady, 600, [](int) { return Ns{14ms}; });
    assert(calm.late == 0);
    assert(calm.hold > 3ms && calm.hold <= 3500us);

    // Frames that vary by 2 ms: the reserve takes it up.
    FlipNotice varying;
    const Outcome uneven = Play(varying, 600, [](int i) { return Ns{13ms} + (i * 7 % 5) * 500us; });
    assert(uneven.late == 0);
    assert(uneven.hold > 2ms);

    // One frame that is nearly late costs part of the hold, not all of it.
    const Outcome hiccup = Play(varying, 10, [](int i) { return i == 3 ? Ns{17ms} : Ns{14ms}; });
    assert(hiccup.hold > 0ns && hiccup.hold < uneven.hold);

    // No time to spare: never held back.
    FlipNotice busy;
    assert(Play(busy, 600, [](int) { return Ns{18500us}; }).most == 0ns);

    // The scene gets heavier: the hold is gone after a few frames, and comes back when it is light again.
    const Outcome heavy = Play(steady, 20, [](int) { return Ns{19ms}; });
    assert(heavy.late <= 3);
    assert(heavy.hold == 0ns);
    assert(Play(steady, 60, [](int) { return Ns{14ms}; }).hold == 0ns);
    assert(Play(steady, 600, [](int) { return Ns{14ms}; }).hold > 3ms);

    steady.Reset();
    assert(steady.Next(6ms, Period) == 0ns);

    std::puts("flip notice: ok");
    return 0;
}
