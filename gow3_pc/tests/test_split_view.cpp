// Uncharted 3 splitscreen views (issue 31): which screen each frame shows and its camera (src/u3fix/split_view.cpp),
// the frame number a flip finds its screen by (gpu/shim/gow3_split_view.cpp) and each screen's part of the window,
// and each screen's player's emblem (src/u3fix/split_emblem.cpp), on a stand-in image. No game needed:
// ninja -C out/gpu split-view-test.
#include "gow3_split_view.h"
#include "u3fix/u3fix.h"
#include "u3fix/u3fix_hook.h"

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

namespace {

// image offsets (split_view.cpp)
constexpr uint64_t kLayout = 0x18c6280, kObjectBlur = kLayout + 0x1ba, kManagers = 0x1d52b80, kSlots = 0x16efe80;
constexpr uint64_t kNetGame = 0x17d5c61, kSplitSwitch = 0x17d7b06, kSecondState = 0x17f2fc0;
constexpr uint64_t kFrames = 0x1c0a4a0, kFrameSize = 0xa70, kFrameNumber = 0x16e7bb0;
constexpr uint64_t kRecords = 0x1ae6a00, kRecordSize = 0x90;
constexpr uint64_t kMainCamera = 0x16ea550, kRotation = 0x10;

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

// runs after records(): the last frame built there was one full view
void sticks() {
    unsigned char first[8], out[8];
    const uint64_t main_camera = reinterpret_cast<uint64_t>(image() + kMainCamera);
    auto frame = [&](unsigned char camera) {   // the game fills the main camera between the two calls
        u3fix::split_view_camera(image(), first, out, fake_camera);
        image()[kMainCamera + kRotation] = camera;
        u3fix::split_view_queued(image(), image() + kFrames);
    };
    auto rotation = [](unsigned pad) {
        return reinterpret_cast<const unsigned char *>(u3fix::split_view_stick_camera(pad))[kRotation];
    };
    frame(0xc0);   // one view: every pad's sticks are measured against the game's main camera
    for (unsigned pad = 0; pad < 4; ++pad) assert(u3fix::split_view_stick_camera(pad) == main_camera);
    put32(kLayout, 2);
    frame(0xc1);   // screen 0's frame: pad 0 has its own camera, pad 1 the game's until its first frame
    assert(u3fix::split_view_stick_camera(0) != main_camera && rotation(0) == 0xc1);
    assert(u3fix::split_view_stick_camera(1) == main_camera);
    frame(0xd1);   // screen 1's frame: the main camera is player 2's now, pad 0 keeps player 1's
    assert(rotation(0) == 0xc1 && u3fix::split_view_stick_camera(1) != main_camera && rotation(1) == 0xd1);
    assert(u3fix::split_view_stick_camera(0) % 16 == 0 && u3fix::split_view_stick_camera(1) % 16 == 0);
    frame(0xc2);
    assert(rotation(0) == 0xc2 && rotation(1) == 0xd1);
    assert(u3fix::split_view_stick_camera(2) == main_camera && u3fix::split_view_stick_camera(255) == main_camera);
    put32(kLayout, 1);
    frame(0xc3);   // one view again
    for (unsigned pad = 0; pad < 4; ++pad) assert(u3fix::split_view_stick_camera(pad) == main_camera);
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
    sticks();
    // each screen has its own heads-up display; one full view uses screen 0's
    assert(u3fix::split_view_hud(-1) == 0x1805fa0 && u3fix::split_view_hud(0) == 0x1805fa0 &&
           u3fix::split_view_hud(1) == 0x1806210);
}

void aspect() {
    constexpr uint64_t kAspect = 0x18c6b60;
    const auto read = [] { float a; std::memcpy(&a, image() + kAspect, 4); return a; };
    const auto write = [](float a) { std::memcpy(image() + kAspect, &a, 4); };
    const float display = 16.0f / 9.0f, wide = display * 21.0f / 16.0f;
    write(display);
    u3fix::split_view_aspect(image(), -1);
    assert(read() == display);   // one full view: the game's own
    u3fix::split_view_aspect(image(), 0);
    assert(read() == wide);      // 840 : 360
    u3fix::split_view_aspect(image(), 1);
    u3fix::split_view_aspect(image(), 0);
    assert(read() == wide);      // not widened twice
    write(4.0f / 3.0f);          // the game sets its value again in a splitscreen match
    u3fix::split_view_aspect(image(), 1);
    assert(read() == 4.0f / 3.0f * 21.0f / 16.0f);
    u3fix::split_view_aspect(image(), -1);
    assert(read() == 4.0f / 3.0f);   // one view again: the display's
    u3fix::split_view_aspect(image(), -1);
    assert(read() == 4.0f / 3.0f);
    u3fix::split_view_aspect(image(), 0);
    write(display);              // the game set its own while the wide one was written
    u3fix::split_view_aspect(image(), -1);
    assert(read() == display);   // left as the game set it
    // the part's shape and the camera's widening agree
    static_assert(Gow3SplitView::PartSize(3200, 1800) == std::pair<int, int>(2100, 900));
    static_assert(2100 * 1800 * 16 == 3200 * 900 * 21);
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

    static_assert(Gow3SplitView::PartSize(1920, 1080) == std::pair<int, int>(1260, 540));
    static_assert(Gow3SplitView::PartSize(1541, 867) == std::pair<int, int>(1011, 433));
}

// --- each screen's player's emblem (split_emblem.cpp)
constexpr uint64_t kCurrentHud = 0x1806480, kHudScreen = 0x1d0, kPlayers = 0x17cb3d0, kPlayerEmblems = 0x7e8;
constexpr unsigned kEdge = 16;
alignas(256) unsigned char g_pixels[2][2][kEdge * kEdge * 4];   // per player: the plain and the sprayed emblem, tiled
unsigned char g_display[2][0x270], g_player[2][0x9c0], g_emblem_record[2][2][80];
uint32_t g_descriptor[2][2][8];

// a GPU texture descriptor as the helper's emblems have it
void describe(uint32_t *descriptor, const unsigned char *pixels, unsigned edge, unsigned tiling = 13) {
    const uint64_t address = reinterpret_cast<uintptr_t>(pixels);
    descriptor[0] = static_cast<uint32_t>(address >> 8);
    descriptor[1] = 10u << 20 | static_cast<uint32_t>(address >> 40 & 0xff);
    descriptor[2] = (edge - 1) | (edge - 1) << 14;
    descriptor[3] = 0xf2e | tiling << 20 | 9u << 28;
}
void give_emblem(int player, int slot) {
    unsigned char *record = g_emblem_record[player][slot];
    describe(g_descriptor[player][slot], g_pixels[player][slot], kEdge);
    const uint32_t *texture = g_descriptor[player][slot];
    const int32_t edge = kEdge, form = 0x57;
    std::memcpy(record + 8, &texture, 8);
    record[0x10] = 1;
    std::memcpy(record + 0x14, &edge, 4);
    std::memcpy(record + 0x18, &edge, 4);
    std::memcpy(record + 0x1c, &form, 4);
    std::memcpy(g_player[player] + kPlayerEmblems + 8 * slot, &record, 8);
}
void texel(int player, int slot, unsigned x, unsigned y, unsigned char b, unsigned char g, unsigned char r, unsigned char a) {
    const unsigned char bgra[4] = {b, g, r, a};
    std::memcpy(g_pixels[player][slot] + u3fix::split_emblem_tiled_index(x, y, kEdge) * 4, bgra, 4);
}
void draw_display(int screen) {   // the game draws this screen's heads-up display and reaches the emblem's place
    const unsigned char *display = g_display[screen];
    std::memcpy(image() + kCurrentHud, &display, 8);
    u3fix::split_emblem_corner(image());
}

int g_emblem_told = 0, g_emblem_screen = -1, g_emblem_edge = -1;
std::vector<unsigned char> g_emblem_picture;
void emblem_sink(int screen, int edge, const unsigned char *rgba) {
    ++g_emblem_told;
    g_emblem_screen = screen;
    g_emblem_edge = edge;
    g_emblem_picture.assign(rgba, rgba + (rgba ? edge * edge * 4 : 0));
}

void emblems() {
    // where the GPU keeps a pixel: tiles of 8 x 8 in rows, x and y bits in turn inside a tile
    assert(u3fix::split_emblem_tiled_index(0, 0, 16) == 0 && u3fix::split_emblem_tiled_index(1, 0, 16) == 1);
    assert(u3fix::split_emblem_tiled_index(0, 1, 16) == 2 && u3fix::split_emblem_tiled_index(2, 0, 16) == 4);
    assert(u3fix::split_emblem_tiled_index(7, 7, 16) == 63 && u3fix::split_emblem_tiled_index(8, 0, 16) == 64);
    assert(u3fix::split_emblem_tiled_index(0, 8, 16) == 128 && u3fix::split_emblem_tiled_index(15, 15, 16) == 255);
    bool used[256] = {};
    for (unsigned y = 0; y < 16; y++)
        for (unsigned x = 0; x < 16; x++) {
            const unsigned at = u3fix::split_emblem_tiled_index(x, y, 16);
            assert(at < 256 && !used[at]);
            used[at] = true;
        }

    // a descriptor read from a running game: 128 x 128, its pixels at 0x115568c000
    const uint32_t live[8] = {0x115568c0, 0x00a00000, 0x001fc07f, 0x94d00f2e, 0x000fe000, 0, 0, 0};
    unsigned edge = 0;
    uint64_t pixels = 0;
    assert(u3fix::split_emblem_texture(live, &edge, &pixels) && edge == 128 && pixels == 0x115568c000ull);
    uint32_t other[8];
    std::memcpy(other, live, sizeof other);
    other[3] = (live[3] & ~(0x1fu << 20)) | 14u << 20;   // large tiles
    assert(!u3fix::split_emblem_texture(other, &edge, &pixels));
    std::memcpy(other, live, sizeof other);
    other[2] = 0x7f | 0x3fu << 14;   // 128 x 64
    assert(!u3fix::split_emblem_texture(other, &edge, &pixels));
    std::memcpy(other, live, sizeof other);
    other[1] = 9u << 20;   // another pixel form
    assert(!u3fix::split_emblem_texture(other, &edge, &pixels));
    std::memcpy(other, live, sizeof other);
    other[3] = (live[3] & ~0xfffu) | 0xfac;   // red first
    assert(!u3fix::split_emblem_texture(other, &edge, &pixels));

    // the picture: the plain emblem over the sprayed one, colours times alpha, the texture's first row at the bottom
    texel(0, 0, 1, 0, 10, 20, 30, 255);    // plain, opaque
    texel(0, 1, 2, 0, 0, 0, 200, 128);     // sprayed, half clear
    texel(0, 0, 3, 0, 0, 0, 100, 128);     // plain half clear over ...
    texel(0, 1, 3, 0, 0, 0, 200, 255);     // ... sprayed opaque
    texel(0, 1, 4, 15, 0, 255, 0, 255);    // sprayed, the texture's last row
    std::vector<unsigned char> out(kEdge * kEdge * 4, 0xee);
    u3fix::split_emblem_compose(g_pixels[0][0], g_pixels[0][1], kEdge, out.data());
    const auto at = [&](unsigned x, unsigned y) { return out.data() + (y * kEdge + x) * 4; };
    assert(at(1, 15)[0] == 30 && at(1, 15)[1] == 20 && at(1, 15)[2] == 10 && at(1, 15)[3] == 255);
    assert(at(2, 15)[0] == 100 && at(2, 15)[1] == 0 && at(2, 15)[2] == 0 && at(2, 15)[3] == 128);
    assert(at(3, 15)[0] == 150 && at(3, 15)[3] == 255);
    assert(at(4, 0)[0] == 0 && at(4, 0)[1] == 255 && at(4, 0)[3] == 255);
    assert(at(0, 0)[0] == 0 && at(0, 0)[3] == 0);   // clear where both are
    std::vector<unsigned char> plain_only(kEdge * kEdge * 4), sprayed_only(kEdge * kEdge * 4);
    u3fix::split_emblem_compose(g_pixels[0][0], nullptr, kEdge, plain_only.data());
    u3fix::split_emblem_compose(nullptr, g_pixels[0][1], kEdge, sprayed_only.data());
    assert(plain_only[(15 * kEdge + 1) * 4] == 30 && plain_only[(15 * kEdge + 2) * 4 + 3] == 0);
    assert(sprayed_only[(15 * kEdge + 2) * 4] == 100 && sprayed_only[(15 * kEdge + 1) * 4 + 3] == 0);

    // the game: a display per screen, a net player per screen, each player's two emblems
    u3fix::set_split_emblem_sink(emblem_sink);
    for (int screen = 0; screen < 2; screen++) {
        const int32_t index = screen;
        std::memcpy(g_display[screen] + kHudScreen, &index, 4);
    }
    const unsigned char *player0 = g_player[0], *player1 = g_player[1];
    u3fix::split_emblem_frame(0);
    draw_display(0);
    assert(g_emblem_told == 0);   // no net player yet
    std::memcpy(image() + kPlayers, &player0, 8);
    std::memcpy(image() + kPlayers + 8, &player1, 8);
    u3fix::split_emblem_frame(0);
    draw_display(0);
    assert(g_emblem_told == 0);   // the player has no emblem yet
    give_emblem(0, 0);
    give_emblem(0, 1);
    give_emblem(1, 1);
    u3fix::split_emblem_frame(0);
    draw_display(1);
    assert(g_emblem_told == 0);   // not the frame's screen
    draw_display(0);
    assert(g_emblem_told == 1 && g_emblem_screen == 0 && g_emblem_edge == int(kEdge) && g_emblem_picture == out);
    u3fix::split_emblem_frame(1);
    texel(1, 1, 5, 0, 7, 8, 9, 255);
    draw_display(1);
    assert(g_emblem_told == 2 && g_emblem_screen == 1 && g_emblem_picture[(15 * kEdge + 5) * 4] == 9);
    for (int frame = 0; frame < 6; frame++) {   // the same emblems: nothing new to tell
        u3fix::split_emblem_frame(frame & 1);
        draw_display(frame & 1);
    }
    assert(g_emblem_told == 2);
    // a changed picture in the same place is found when the emblem is read again
    texel(0, 0, 6, 0, 1, 2, 3, 255);
    for (int frame = 0; frame < 2 * 130 && g_emblem_told == 2; frame++) {
        u3fix::split_emblem_frame(frame & 1);
        draw_display(frame & 1);
    }
    assert(g_emblem_told == 3 && g_emblem_screen == 0 && g_emblem_picture[(15 * kEdge + 6) * 4] == 3);
    // a frame of screen 0 that does not reach the emblem's place: the next one takes the picture away
    u3fix::split_emblem_frame(0);
    u3fix::split_emblem_frame(1);
    draw_display(1);
    assert(g_emblem_told == 3);
    u3fix::split_emblem_frame(0);
    assert(g_emblem_told == 4 && g_emblem_screen == 0 && g_emblem_edge == 0);
    draw_display(0);
    assert(g_emblem_told == 5 && g_emblem_edge == int(kEdge));   // and it is back with the next draw
    // a texture the runtime does not know: that emblem is left out
    describe(g_descriptor[1][1], g_pixels[1][1], kEdge, 14);
    u3fix::split_emblem_frame(1);
    draw_display(1);
    u3fix::split_emblem_frame(1);
    assert(g_emblem_told == 6 && g_emblem_screen == 1 && g_emblem_edge == 0);
    // one full view: screen 0's picture goes as well
    u3fix::split_emblem_frame(-1);
    assert(g_emblem_told == 7 && g_emblem_screen == 0 && g_emblem_edge == 0);
    u3fix::split_emblem_frame(-1);
    assert(g_emblem_told == 7);
    u3fix::set_split_emblem_sink(nullptr);

    // the presenter's side: a screen's emblem by its number, one clear pixel for none
    unsigned serial = 0;
    int told_edge = -1;
    std::vector<unsigned char> told;
    assert(!Gow3SplitView::EmblemNews(0, &serial, &told_edge, &told));   // never told
    const unsigned char two[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    gow3gpu_split_emblem(0, 2, two);
    assert(Gow3SplitView::EmblemNews(0, &serial, &told_edge, &told) && told_edge == 2 && told.size() == 16 && told[15] == 16);
    assert(!Gow3SplitView::EmblemNews(0, &serial, &told_edge, &told));
    unsigned other_serial = 0;
    assert(!Gow3SplitView::EmblemNews(1, &other_serial, &told_edge, &told));
    gow3gpu_split_emblem(0, 0, nullptr);
    assert(Gow3SplitView::EmblemNews(0, &serial, &told_edge, &told) && told_edge == 1 && told == std::vector<unsigned char>(4, 0));
    gow3gpu_split_emblem(2, 2, two);   // no such screen
    assert(!Gow3SplitView::EmblemNews(2, &serial, &told_edge, &told));

    // PS3's place for it: the largest square in the free corner, centred
    static_assert(Gow3SplitView::EmblemSquare(0, 1280, 720) == Gow3SplitView::Square{880, 0, 360});
    static_assert(Gow3SplitView::EmblemSquare(1, 1280, 720) == Gow3SplitView::Square{40, 360, 360});
    static_assert(Gow3SplitView::EmblemSquare(0, 1920, 1080) == Gow3SplitView::Square{1320, 0, 540});
    static_assert(Gow3SplitView::EmblemSquare(1, 800, 1000) == Gow3SplitView::Square{0, 612, 275});
}

// the game's settings requests, as far as the hurt picture needs them: the requests for one address are written in
// the order of their priority, the first as it is and each later one mixed into what is there by its weight
struct SettingRequest {
    unsigned char *to;
    int priority;
    float weight, value;
};
void write_requests(std::vector<SettingRequest> requests) {
    std::stable_sort(requests.begin(), requests.end(), [](const SettingRequest &x, const SettingRequest &y) {
        return x.to != y.to ? x.to < y.to : x.priority < y.priority;
    });
    const unsigned char *last = nullptr;
    for (const SettingRequest &request : requests) {
        float now = request.value;
        if (request.to == last) {
            std::memcpy(&now, request.to, 4);
            now = (1.0f - request.weight) * now + request.weight * request.value;
        }
        std::memcpy(request.to, &now, 4);
        last = request.to;
    }
}

// a player's hurt picture: each screen's routine has its own copy of the render settings to ask for changes in and its
// own smoothed values; its requests are mixed in there by their weight, over the value the frame's settings had; and a
// frame takes what changed in its own screen's copy
void hurt_picture() {
    constexpr uint64_t kSettings = 0x1b3b4e0, kGrey = 0x898, kOther = 0x100, kSmoothed = 0x1bbb510;
    constexpr float kLevelGrey = 0.25f, kHurtGrey = 1.0f;   // the level's own black-and-white amount, the routine's
    unsigned char *settings = image() + kSettings;
    auto put = [](unsigned char *at, float value) { std::memcpy(at, &value, 4); };
    auto get = [](const unsigned char *at) {
        float value;
        std::memcpy(&value, at, 4);
        return value;
    };
    auto begin = [](int screen) { return reinterpret_cast<unsigned char *>(u3fix::split_effects_begin(image(), screen)); };
    auto address = [](const unsigned char *at) { return reinterpret_cast<uint64_t>(at); };
    // a screen's routine runs: it smooths its amount and, when its player is hurt, asks for the grey with the amount
    // as the weight; the runtime puts the request with the frame's value before it
    std::vector<SettingRequest> asked;
    auto routine = [&](int screen, float smoothed, float hurt) {
        unsigned char *own = begin(screen);
        put(image() + kSmoothed, smoothed);
        if (hurt > 0.0f) {
            asked.push_back({own + kGrey, 0x65, hurt, kHurtGrey});
            if (const unsigned char *base = u3fix::split_effects_base(screen, address(own + kGrey), 4))
                asked.push_back({own + kGrey, 0x40, 1.0f, get(base)});
        }
        u3fix::split_effects_end(image(), screen);
        return own;
    };
    // the game writes the frame's settings anew: the level's requests, then the routines'
    auto game_writes = [&](float other) {
        put(settings + kOther, other);
        std::vector<SettingRequest> requests = asked;
        requests.push_back({settings + kGrey, 0, 1.0f, kLevelGrey});
        requests.push_back({settings + kGrey, 11, 1.0f, kLevelGrey});
        write_requests(requests);
        asked.clear();
    };
    const auto mixed = [&](float hurt) { return (1.0f - hurt) * kLevelGrey + hurt * kHurtGrey; };
    // one full view: the routine's requests name the frame's settings, nothing is put before them, nothing is moved
    put(settings + kOther, 3.0f);
    put(settings + kGrey, kLevelGrey);
    u3fix::split_effects_frame(image(), -1);
    assert(begin(0) == settings && begin(1) == settings);
    assert(u3fix::split_effects_base(0, address(settings + kGrey), 4) == nullptr);
    u3fix::split_effects_end(image(), 0);
    // two views: each screen's routine gets a copy of its own, holding the frame's settings
    u3fix::split_effects_frame(image(), 0);
    unsigned char *own0 = routine(0, 0.25f, 0.0f);
    assert(own0 != settings && get(own0 + kOther) == 3.0f && get(own0 + kGrey) == kLevelGrey);
    unsigned char *own1 = routine(1, 0.75f, 0.0f);
    assert(own1 != settings && own1 != own0 && get(own1 + kOther) == 3.0f);
    assert(begin(2) == settings && begin(-1) == settings);   // no such screen: as the game does it
    // a request gets one before it only when it names a setting in its own screen's copy
    const unsigned char *base = u3fix::split_effects_base(0, address(own0 + kGrey), 4);
    assert(base && base != own0 + kGrey && base != settings + kGrey && get(base) == kLevelGrey);
    assert(u3fix::split_effects_base(1, address(own1 + kGrey), 4) == base);
    assert(u3fix::split_effects_base(0, address(own1 + kGrey), 4) == nullptr);
    assert(u3fix::split_effects_base(1, address(own0 + kGrey), 4) == nullptr);
    assert(u3fix::split_effects_base(0, address(settings + kGrey), 4) == nullptr);
    assert(u3fix::split_effects_base(2, address(own0 + kGrey), 4) == nullptr);
    assert(u3fix::split_effects_base(0, address(own0 + 0xc4c), 4) && !u3fix::split_effects_base(0, address(own0 + 0xc4d), 4));
    assert(!u3fix::split_effects_base(0, address(own0 + 0xc50), 4) && !u3fix::split_effects_base(0, address(own0) - 4, 4));
    // screen 0's player is a little hurt. Screen 1's frame: player 1's grey stays out of it
    routine(0, 0.25f, 0.5f);
    routine(1, 0.75f, 0.0f);
    game_writes(4.0f);
    u3fix::split_effects_frame(image(), 1);
    assert(get(settings + kGrey) == kLevelGrey && get(settings + kOther) == 4.0f);
    // the copies are the frame's settings again, and each routine finds its own smoothed amount
    assert(begin(0) == own0 && get(image() + kSmoothed) == 0.25f && get(own0 + kGrey) == kLevelGrey && get(own0 + kOther) == 4.0f);
    u3fix::split_effects_end(image(), 0);
    assert(begin(1) == own1 && get(image() + kSmoothed) == 0.75f);
    u3fix::split_effects_end(image(), 1);
    // screen 0's frame: player 1's grey is in it at the strength of how hurt they are (not at the routine's full
    // value), the rest is the game's
    routine(0, 0.25f, 0.5f);
    routine(1, 0.75f, 0.0f);
    game_writes(5.0f);
    u3fix::split_effects_frame(image(), 0);
    assert(get(settings + kGrey) == mixed(0.5f) && get(settings + kGrey) < kHurtGrey && get(settings + kOther) == 5.0f);
    routine(0, 0.25f, 0.125f);
    routine(1, 0.75f, 0.0f);
    game_writes(5.0f);
    u3fix::split_effects_frame(image(), 1);
    assert(get(settings + kGrey) == kLevelGrey);
    // more hurt, less hurt: the grey follows, in player 1's view only
    for (const float hurt : {0.125f, 0.75f, 1.0f}) {
        routine(0, 0.25f, hurt);
        routine(1, 0.75f, 0.0f);
        game_writes(5.0f);
        u3fix::split_effects_frame(image(), 0);
        assert(get(settings + kGrey) == mixed(hurt));
        routine(0, 0.25f, hurt);
        routine(1, 0.75f, 0.0f);
        game_writes(5.0f);
        u3fix::split_effects_frame(image(), 1);
        assert(get(settings + kGrey) == kLevelGrey);
    }
    // both hurt: each view at its own player's strength
    routine(0, 0.25f, 0.25f);
    routine(1, 0.75f, 0.75f);
    game_writes(5.0f);
    u3fix::split_effects_frame(image(), 1);
    assert(get(settings + kGrey) == mixed(0.75f));
    routine(0, 0.25f, 0.25f);
    routine(1, 0.75f, 0.75f);
    game_writes(5.0f);
    u3fix::split_effects_frame(image(), 0);
    assert(get(settings + kGrey) == mixed(0.25f));
    // the players are well again: the grey leaves their views
    routine(0, 0.25f, 0.0f);
    routine(1, 0.75f, 0.0f);
    game_writes(5.0f);
    u3fix::split_effects_frame(image(), 0);
    assert(get(settings + kGrey) == kLevelGrey);
    // one full view again: the game's own way, and the next splitscreen starts without kept amounts
    put(image() + kSmoothed, 0.5f);
    u3fix::split_effects_frame(image(), -1);
    assert(begin(0) == settings && get(image() + kSmoothed) == 0.5f);
    assert(u3fix::split_effects_base(0, address(own0 + kGrey), 4) == nullptr);
    u3fix::split_effects_frame(image(), 0);
    assert(begin(0) == own0 && get(image() + kSmoothed) == 0.5f);
    u3fix::split_effects_end(image(), 0);
    u3fix::split_effects_frame(image(), -1);
}

}  // namespace

// the heads-up display's parts (split_hud.cpp): a part's pictures and letters get one placement, found in the frame
// they are drawn in, whatever the frames before showed
struct HudCommand {   // a ring; the image names the one queued last
    HudCommand *after, *before;
    uint32_t kind;
    uint32_t pad2[3];
    float corners[4][16];
};
static_assert(offsetof(HudCommand, kind) == 0x10 && offsetof(HudCommand, corners) == 0x20);
constexpr uint64_t kHudQueue = 0x18c8778;

static void hud_parts() {
    static unsigned char letters[0x24 * 64], vertices[0x28], font[0x28];
    unsigned char *start = letters, *next = letters, *named = vertices;
    std::memcpy(vertices + 0x10, &start, 8);
    std::memcpy(font + 0x20, &named, 8);
    static HudCommand empty, commands[8];
    HudCommand *last = nullptr;
    unsigned used = 0;
    const auto queue = [&](uint32_t kind) -> HudCommand & {
        HudCommand &c = commands[used++];
        c = HudCommand{last->after, last, kind, {}, {}};
        last->after->before = &c;
        last->after = &c;
        last = &c;
        std::memcpy(image() + kHudQueue, &last, 8);
        return c;
    };
    const auto frame = [&](int screen) {
        u3fix::split_hud_frame(screen);
        empty.after = empty.before = last = &empty;   // the same memory again, as in the game
        std::memcpy(image() + kHudQueue, &last, 8);
        used = 0;
        next = letters;
        std::memcpy(vertices + 0x18, &next, 8);
    };
    const auto request = [&](uint64_t from) { u3fix::split_hud_draw(image(), nullptr, from); };
    const auto picture = [&](float x0, float y0, float x1, float y1) -> HudCommand & {
        HudCommand &c = queue(0x303a);
        const float at[4][2] = {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}};
        for (int i = 0; i < 4; i++) c.corners[i][0] = at[i][0], c.corners[i][1] = at[i][1];
        return c;
    };
    // a letter's four corners, layout units in, screen units stored, as the game does
    const auto letter = [&](float x, float y) {
        u3fix::split_hud_letter(font);
        unsigned char *at = next;
        for (int i = 0; i < 4; i++, next += 0x24) {
            const float v[2] = {(x + (i == 1 || i == 2 ? 10.f : 0.f)) / 640 - 1, 1 - (y + (i > 1 ? 10.f : 0.f)) / 360};
            std::memcpy(next, v, 8);
        }
        std::memcpy(vertices + 0x18, &next, 8);
        return at;
    };
    const auto near = [](float a, float b) { return a - b < 0.01f && b - a < 0.01f; };
    const auto letter_at = [&](const unsigned char *at, float x, float y) {
        float v[2];
        std::memcpy(v, at, 8);
        return near((v[0] + 1) * 640, x) && near((1 - v[1]) * 360, y);
    };
    const auto placed = [](float v, float anchor, float k) { return anchor + k * (v - anchor); };
    const u3fix::HudPlace corner = u3fix::split_hud_place(96, 54);
    const float kx = corner.kx, ky = corner.ky;
    assert(kx < 1 && ky > 1);

    constexpr uint64_t kPart = 0x1000, kMarker = 0xc29600, kTreasure = 0xc3ccff;
    for (int round = 0; round < 3; round++) {
        // a prompt at the bottom that was not there in the frame before: placed at once, its picture with its letters
        for (int screen = 0; screen < 2; screen++) {
            frame(screen);
            request(kPart);
            unsigned char *first = letter(500, 600);
            HudCommand &icon = picture(620, 590, 660, 620);
            unsigned char *last = letter(770, 600);
            request(0x2000);
            assert(letter_at(first, placed(500, 640, kx), placed(600, 666, ky)));
            assert(letter_at(last, placed(770, 640, kx), placed(600, 666, ky)));
            assert(near(icon.corners[0][0], placed(620, 640, kx)) && near(icon.corners[0][1], placed(590, 666, ky)));
        }
        // ... then empty, then something else at the top left
        frame(round % 2);
        request(kPart);
        request(0x2000);
        frame(round % 2);
        request(kPart);
        unsigned char *other = letter(100, 60);
        u3fix::split_hud_draw(image(), image(), 0);   // a draw ends the part too, and starts none
        unsigned char *loose = letter(100, 60);
        request(kPart);
        assert(letter_at(other, placed(100, 96, kx), placed(60, 54, ky)) && letter_at(loose, 100, 60));
    }
    // a part with a place of its own keeps its anchor whatever it shows
    frame(0);
    request(kTreasure);
    HudCommand &small = picture(100, 149, 164, 189);
    request(0x2000);
    assert(near(small.corners[0][1], placed(149, 54, ky)));
    frame(0);
    request(kTreasure);
    HudCommand &tall = picture(100, 74, 410, 578);
    request(0x2000);
    assert(near(tall.corners[0][1], placed(74, 54, ky)));
    // a marker stays on what it marks, at any place; two from one request are two parts
    frame(1);
    request(kMarker);
    HudCommand &one = picture(400, 230, 420, 250);
    request(kMarker);
    HudCommand &two = picture(1000, 500, 1020, 520);
    request(0x2000);
    assert(near((one.corners[0][0] + one.corners[2][0]) / 2, 410) && near((one.corners[0][1] + one.corners[2][1]) / 2, 240));
    assert(near((two.corners[0][0] + two.corners[2][0]) / 2, 1010) && near((two.corners[0][1] + two.corners[2][1]) / 2, 510));
    // a render thread draws through the same functions in the middle of a part: the part goes on
    frame(0);
    request(kPart);
    HudCommand &before = picture(100, 60, 200, 90);
    std::thread([&] {
        u3fix::split_hud_draw(image(), image(), 0);
        u3fix::split_hud_draw(image(), nullptr, 0x3000);
        static unsigned char others[0x28], other_font[0x28], *named_too = others;
        std::memcpy(other_font + 0x20, &named_too, 8);
        u3fix::split_hud_letter(other_font);
    }).join();
    HudCommand &after = picture(200, 60, 300, 90);
    request(0x2000);
    assert(near(before.corners[0][0], placed(100, 96, kx)) && near(after.corners[0][0], placed(200, 96, kx)));
    // a list of pictures with no position of its own says nothing about the part's place
    frame(0);
    request(kPart);
    queue(0x303f);
    unsigned char *score = letter(900, 600);
    request(0x2000);
    assert(letter_at(score, placed(900, 1184, kx), placed(600, 666, ky)));
    // a fade over the whole layout, and one full view: left as they are
    frame(0);
    request(kPart);
    HudCommand &fade = picture(0, 0, 1280, 720);
    request(0x2000);
    assert(fade.corners[0][0] == 0 && fade.corners[2][0] == 1280);
    frame(-1);
    request(kPart);
    HudCommand &full = picture(100, 60, 200, 90);
    request(0x2000);
    assert(full.corners[0][0] == 100 && full.corners[0][1] == 60);
}

int main() {
    which_screen();
    hurt_picture();
    cameras();
    frame_numbers();
    aspect();
    flips();
    emblems();
    hud_parts();
    std::printf("split view: ok\n");
    return 0;
}
