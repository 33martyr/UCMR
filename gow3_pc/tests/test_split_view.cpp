// Uncharted 3 splitscreen views (issue 31): which screen each frame shows and its camera (src/u3fix/split_view.cpp),
// the frame number a flip finds its screen by (gpu/shim/gow3_split_view.cpp) and each screen's part of the window,
// on a stand-in image. No game needed: ninja -C out/gpu split-view-test.
#include "gow3_split_view.h"
#include "u3fix/u3fix.h"
#include "u3fix/u3fix_hook.h"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {

// image offsets (split_view.cpp)
constexpr uint64_t kLayout = 0x18c6280, kObjectBlur = kLayout + 0x1ba, kManagers = 0x1d52b80, kSlots = 0x16efe80;
constexpr uint64_t kNetGame = 0x17d5c61, kSplitSwitch = 0x17d7b06, kSecondState = 0x17f2fc0;
constexpr uint64_t kFrames = 0x1c0a4a0, kFrameSize = 0xa70, kFrameNumber = 0x16e7bb0;
constexpr uint64_t kRecords = 0x1ae6a00, kRecordSize = 0x90;

std::vector<unsigned char> g_image(0x1d70000);
unsigned char *image() { return g_image.data(); }
void put32(uint64_t at, int32_t v) { std::memcpy(image() + at, &v, 4); }

// a camera manager: a process with its id at +0x7c, behind a handle (a pointer to the process pointer, and the id)
unsigned char g_process[2][0x100];
unsigned char *g_handle[2] = {g_process[0], g_process[1]};
void manager(int screen, bool there) {
    const int32_t id = 0x72 + screen;
    std::memcpy(g_process[screen] + 0x7c, &id, 4);
    unsigned char **handle = there ? &g_handle[screen] : nullptr;
    std::memcpy(image() + kManagers + 0x10 * screen, &handle, 8);
    put32(kManagers + 0x10 * screen + 8, id);
}

unsigned char *g_camera_of = nullptr;   // the manager the stand-in camera function was given
unsigned char g_slot_seen = 0;          // the render camera slots' first byte at that moment
__attribute__((sysv_abi)) void fake_camera(unsigned char *manager_process, unsigned char *out) {
    (void)out;
    g_camera_of = manager_process;
    g_slot_seen = image()[kSlots];
}

long long g_named_frame = -1;
int g_named_screen = -2, g_named = 0;
void sink(long long frame, int screen) {
    g_named_frame = frame;
    g_named_screen = screen;
    ++g_named;
}

void which_screen() {
    int next = 0;
    manager(0, true);
    manager(1, true);
    put32(kLayout, 1);
    assert(u3fix::split_view_screen(image(), &next) == -1);   // one view, no net game
    image()[kNetGame] = 1;
    image()[kSplitSwitch] = 1;
    assert(u3fix::split_view_screen(image(), &next) == -1);   // a second player, but the layout is one view (lobby)
    put32(kLayout, 2);
    assert(u3fix::split_view_screen(image(), &next) == 0);
    assert(u3fix::split_view_screen(image(), &next) == 1);
    assert(u3fix::split_view_screen(image(), &next) == 0);
    manager(1, false);   // screen 1 has no camera manager: one view, and the next splitscreen frame is screen 0's
    assert(u3fix::split_view_screen(image(), &next) == -1 && next == 0);
    manager(1, true);
    g_process[1][0x7c] ^= 1;   // a handle whose process was reused by another: no manager
    assert(u3fix::split_view_screen(image(), &next) == -1);
    g_process[1][0x7c] ^= 1;
    image()[kSplitSwitch] = 0;
    assert(u3fix::split_view_screen(image(), &next) == -1);   // no second local player
    put32(kSecondState, 3);
    assert(u3fix::split_view_screen(image(), &next) == 0);    // the second player's state 3 counts as one
    put32(kLayout, 3);
    assert(u3fix::split_view_screen(image(), &next) == 1);    // the other splitscreen layout
    put32(kLayout, 2);
}

// the game's fill, standing in: both camera records get the frame's camera (one byte here)
unsigned char g_fill_with = 0;
__attribute__((sysv_abi)) void fake_fill(unsigned char *object) {
    object[0] = 1;
    image()[kRecords] = image()[kRecords + kRecordSize] = g_fill_with;
}

// runs at the end of cameras(): the last frame built there was one full view
void records() {
    unsigned char first[8], out[8], object[1] = {0};
    auto frame = [&](unsigned char camera) {
        u3fix::split_view_camera(image(), first, out, fake_camera);
        g_fill_with = camera;
        u3fix::split_view_records(image(), object, fake_fill);
    };
    frame(0x10);   // one view: both records are the frame's camera, as the game writes them
    assert(object[0] == 1 && image()[kRecords] == 0x10 && image()[kRecords + kRecordSize] == 0x10);
    put32(kLayout, 2);
    frame(0x20);   // screen 0's first splitscreen frame: nothing kept of screen 1 yet
    assert(image()[kRecords] == 0x20 && image()[kRecords + kRecordSize] == 0x20);
    frame(0x31);   // screen 1's frame: screen 0's record is its own last one
    assert(image()[kRecords] == 0x20 && image()[kRecords + kRecordSize] == 0x31);
    frame(0x22);   // screen 0's frame: screen 1's record is its own last one
    assert(image()[kRecords] == 0x22 && image()[kRecords + kRecordSize] == 0x31);
    put32(kLayout, 1);
    frame(0x40);   // one view again: as the game writes them
    assert(image()[kRecords] == 0x40 && image()[kRecords + kRecordSize] == 0x40);
    put32(kLayout, 2);
    frame(0x50);   // a new splitscreen: nothing is kept from the last one
    assert(image()[kRecords] == 0x50 && image()[kRecords + kRecordSize] == 0x50);
    put32(kLayout, 1);
    frame(0x60);
}

void cameras() {
    unsigned char first[8], out[8];
    image()[kObjectBlur] = 1;
    put32(kLayout, 1);
    u3fix::split_view_camera(image(), first, out, fake_camera);
    assert(g_camera_of == first && u3fix::split_view_object_blur());   // one view: the game's camera and blur switch
    image()[kObjectBlur] = 0;
    u3fix::split_view_camera(image(), first, out, fake_camera);
    assert(!u3fix::split_view_object_blur());
    image()[kObjectBlur] = 1;
    // splitscreen: the screens take turns, each with its manager, object motion blur off
    put32(kLayout, 2);
    image()[kSlots] = 0xa0;
    u3fix::split_view_camera(image(), first, out, fake_camera);
    assert(g_camera_of == first && !u3fix::split_view_object_blur());
    image()[kSlots] = 0xa1;   // the game puts screen 0's camera into the slots
    u3fix::split_view_camera(image(), first, out, fake_camera);
    assert(g_camera_of == g_process[1]);
    image()[kSlots] = 0xb1;   // screen 1's camera
    // each screen starts its frame with the slots as its own last frame left them
    u3fix::split_view_camera(image(), first, out, fake_camera);
    assert(g_camera_of == first && g_slot_seen == 0xa1);
    image()[kSlots] = 0xa2;
    u3fix::split_view_camera(image(), first, out, fake_camera);
    assert(g_camera_of == g_process[1] && g_slot_seen == 0xb1);
    image()[kSlots] = 0xb2;
    // back to one view after a screen 1 frame: screen 0's slots again, the game's blur switch again
    put32(kLayout, 1);
    u3fix::split_view_camera(image(), first, out, fake_camera);
    assert(g_camera_of == first && g_slot_seen == 0xa2 && u3fix::split_view_object_blur());
    records();
    // each screen has its own heads-up display; one full view uses screen 0's
    assert(u3fix::split_view_hud(-1) == 0x1805fa0 && u3fix::split_view_hud(0) == 0x1805fa0 &&
           u3fix::split_view_hud(1) == 0x1806210);
}

void frame_numbers() {
    assert(u3fix::split_view_frame_number(3991, 3991 & 31) == 3991);
    assert(u3fix::split_view_frame_number(3991, 3992 & 31) == 3992);
    assert(u3fix::split_view_frame_number(3991, 3990 & 31) == 3990);
    assert(u3fix::split_view_frame_number(32, 31) == 31 && u3fix::split_view_frame_number(31, 0) == 32);
    assert(u3fix::split_view_frame_number(0, 0) == 0);

    // queueing a frame's render job names the frame: its number from the counter and its ring entry, its screen
    unsigned char first[8], out[8];
    u3fix::set_split_view_sink(sink);
    put32(kLayout, 2);
    for (long long number = 4000; number < 4004; ++number) {
        std::memcpy(image() + kFrameNumber, &number, 8);
        u3fix::split_view_camera(image(), first, out, fake_camera);
        u3fix::split_view_queued(image(), image() + kFrames + kFrameSize * (number & 31));
        assert(g_named_frame == number && g_named_screen == (number & 1));
    }
    const int named = g_named;
    u3fix::split_view_queued(image(), image() + kFrames + 8);                 // not the start of a ring entry
    u3fix::split_view_queued(image(), image() + kFrames + kFrameSize * 32);   // past the ring
    u3fix::split_view_queued(image(), image() + kFrames - kFrameSize);        // before it
    assert(g_named == named);
    put32(kLayout, 1);
    const long long number = 4004;
    std::memcpy(image() + kFrameNumber, &number, 8);
    u3fix::split_view_camera(image(), first, out, fake_camera);
    u3fix::split_view_queued(image(), image() + kFrames + kFrameSize * (number & 31));
    assert(g_named_frame == 4004 && g_named_screen == -1);
}

void flips() {
    assert(Gow3SplitView::Of(0) == -1 && Gow3SplitView::Of(77) == -1);   // nobody named them
    assert(!Gow3SplitView::Active());
    gow3gpu_split_view(100, 0);
    gow3gpu_split_view(101, 1);
    assert(Gow3SplitView::Active());   // the two screens take turns
    gow3gpu_split_view(102, -1);
    assert(!Gow3SplitView::Active());  // one full view again
    assert(Gow3SplitView::Of(100) == 0 && Gow3SplitView::Of(101) == 1 && Gow3SplitView::Of(102) == -1);
    assert(Gow3SplitView::Of(100 + 32) == -1 && Gow3SplitView::Of(100 - 32) == -1);   // another frame, same place
    gow3gpu_split_view(133, 0);
    assert(Gow3SplitView::Of(101) == -1 && Gow3SplitView::Of(133) == 0);   // the newer frame took the place
    gow3gpu_split_view(134, 7);
    assert(Gow3SplitView::Of(134) == -1);   // not a screen

    static_assert(Gow3SplitView::PartSize(1920, 1080) == std::pair<int, int>(960, 540));
    static_assert(Gow3SplitView::PartSize(1541, 867) == std::pair<int, int>(770, 433));
}

}  // namespace

int main() {
    which_screen();
    cameras();
    frame_numbers();
    flips();
    std::printf("split view: ok\n");
    return 0;
}
