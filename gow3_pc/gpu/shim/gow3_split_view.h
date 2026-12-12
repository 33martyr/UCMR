// Uncharted 3 splitscreen (GitHub #31): which local player's screen each of the game's frames shows.
//
// The PS4 game draws one view per frame. In splitscreen the runtime's Uncharted 3 fix (src/u3fix/split_view.cpp)
// makes the game draw the two players' views on alternate frames and names each frame's screen here, by the frame's
// number, when the game queues the frame's render job. The game flips a frame with its number as the flip's argument:
// the flip looks its screen up (video_out.cpp) and the presenter puts each screen's frames in that screen's part of
// the window (Presenter::ComposeSplit).
#pragma once

#include <utility>

extern "C" void gow3gpu_split_view(long long frame, int screen);   // screen 0 or 1; -1: one full view

namespace Gow3SplitView {
// the screen of the frame with this number (-1: one full view, or a frame nobody named)
int Of(long long frame);
// whether the game draws the two screens on alternate frames now (the frame named last has a screen). The frame
// before a frame is then the other player's view: nothing that blends frames may run (the temporal upscaler).
bool Active();
// the size of one screen's part of a width x height window: half of each, so a 16:9 view keeps its shape. Screen 0's
// part is at the top left, screen 1's at the bottom right.
constexpr std::pair<int, int> PartSize(int width, int height) {
    return {width / 2, height / 2};
}
} // namespace Gow3SplitView
