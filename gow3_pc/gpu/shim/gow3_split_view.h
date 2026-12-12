// Uncharted 3 splitscreen (GitHub #31): which local player's screen each of the game's frames shows.
//
// The PS4 game draws one view per frame. In splitscreen the runtime's Uncharted 3 fix (src/u3fix/split_view.cpp)
// makes the game draw the two players' views on alternate frames and names each frame's screen here, by the frame's
// number, when the game queues the frame's render job. The game flips a frame with its number as the flip's argument:
// the flip looks its screen up (video_out.cpp) and the presenter puts each screen's frames in that screen's part of
// the window (Presenter::ComposeSplit).
#pragma once

#include <utility>
#include <vector>

extern "C" void gow3gpu_split_view(long long frame, int screen);   // screen 0 or 1; -1: one full view
// The emblem of a screen's player (src/u3fix/split_emblem.cpp): edge x edge pixels of red, green, blue, alpha with the
// colours multiplied by alpha, top row first; edge 0: the screen shows none. PS3 draws it in the screen's free corner.
extern "C" void gow3gpu_split_emblem(int screen, int edge, const unsigned char *rgba);

namespace Gow3SplitView {
// the screen of the frame with this number (-1: one full view, or a frame nobody named)
int Of(long long frame);
// whether the game draws the two screens on alternate frames now (the frame named last has a screen). The frame
// before a frame is then the other player's view: nothing that blends frames may run (the temporal upscaler).
bool Active();
// the size of one screen's part of a width x height window, as on PS3: 21/32 of the width (840 of 1280) and half the
// height. Screen 0's part is at the top left, screen 1's at the bottom right. A part is 21/16 times as wide as the
// window's shape, so the game draws a split-screen view that much wider (src/u3fix/split_view.cpp).
constexpr std::pair<int, int> PartSize(int width, int height) {
    return {width * 21 / 32, height / 2};
}
// where a screen's emblem goes in the window, as on PS3: the largest square that fits the free corner beside the
// screen's part (to the right of screen 0's, to the left of screen 1's), centred in it
struct Square {
    int x, y, side;
    constexpr bool operator==(const Square&) const = default;
};
constexpr Square EmblemSquare(int screen, int width, int height) {
    const auto [part_w, part_h] = PartSize(width, height);
    const int corner_w = width - part_w, side = corner_w < part_h ? corner_w : part_h;
    return {(screen == 0 ? part_w : 0) + (corner_w - side) / 2, (screen == 0 ? 0 : height - part_h) + (part_h - side) / 2,
            side};
}
// A screen's emblem when it is not the one numbered *serial (0: none seen yet): true, with its pixels (as
// gow3gpu_split_emblem got them; one clear pixel when the screen shows none), its edge and its number in *serial.
bool EmblemNews(int screen, unsigned* serial, int* edge, std::vector<unsigned char>* rgba);
} // namespace Gow3SplitView
