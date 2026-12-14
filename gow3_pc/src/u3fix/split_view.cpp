// Uncharted 3 1.02, 12 Dec 2026 (GitHub #31): in splitscreen each local player gets a view.
//
// PS3 1.19 makes a list of views every frame: one, or two while the display layout is a splitscreen one. Each view has
// its own camera (the camera manager of its screen) and the frame's render loop draws the scene once per view, into a
// part of the screen: screen 0 at the top left, screen 1 at the bottom right. The PS4 build still makes a camera
// manager per screen (handles at image 0x1d52b80 and 0x1d52b90: the manager's process and its id) and moves both
// cameras with their players, but its frame has one view: the frame's camera is taken from screen 0's manager (image
// 0x571bbb .. 0x571c20) and the render job (image 0xc1a8d0) draws once. The second player played without a picture.
//
// While the game is in a splitscreen layout with a second local player, the frame's camera now comes from the two
// screens' managers on alternate frames. The game keeps its last 32 frames' render settings in a ring (image
// 0x1c0a4a0, 0xa70 bytes each, the frame's number picks the entry) and its submit thread flips each frame with the
// frame's number as the flip's argument, some time after the next frame's render job has started. So when the main
// thread queues a frame's render job (image 0xc1a106, the ring entry in r12), the runtime is told the frame's number
// and its screen (shim/gow3_split_view.h); the flip with that number takes the screen along, and the presenter puts
// each screen's frames in that screen's part of the window. Each view is drawn at half the frame rate.
//
// PS3 renders a splitscreen view 896 x 384 and shows it 840 x 360 on its 1280 x 720 display: 21/32 of the width,
// half the height, so a view is 21/16 times as wide as the display's shape, and the scene keeps its height and shows
// more to the sides. The presenter gives a screen's part that size and stretches the frame into it; while a
// screen's frame is built, the aspect the game's cameras use (image 0x18c6b60) is the display's times 21/16, so the
// stretched scene has its right shape. The heads-up display is drawn over the whole frame and would be stretched
// with it: PS3 gives each of its parts a viewport of its own (a uniform scale, anchored to the view's edges), a step
// the PS4 build no longer has; split_hud.cpp gives each part that placement.
//
// Two things compare a frame with the one before it, which is now the other player's. The "previous frame" camera of
// a screen is kept per screen (below). The game's object motion blur compares each object's place in the picture
// with its place in the last frame drawn: in a splitscreen frame the render job reads that switch (render settings
// +0x1ba, read at image 0xf7456c) as off.
//
// The game keeps a heads-up display per screen (image 0x1805fa0 and 0x1806210: ammunition, reticle, score, hints of
// that screen's player), but its frame names screen 0's in both places: where it brings the display up to date (image
// 0x570c29) and where it draws it (image 0x570da9). Both now take the display of the frame's screen, so each view
// shows its own player's.
//
// The game also keeps a camera record per screen for what depends on how far something is from a player's camera
// (image 0x1ae6a00, 0x90 bytes each: how loud a sound is, among others; a sound takes the nearer of the two). Its
// frame fills both from the frame's one camera (image 0xfeb710, called at 0x571c4a). In a splitscreen frame the
// other screen's record is put back to what that screen's last frame wrote, so the two records hold the two players'
// cameras as on PS3, and neither player's sounds follow the picture's turns.
//
// A player's sticks are turned into directions in the world by one routine per pad (image 0x10c72a0: which way "up"
// on the stick walks, among others). It measures them against the game's one main camera (image 0x16ea550: position,
// rotation, then what the picture is drawn with), which the frame's camera goes into, so with the two screens on
// alternate frames each player's stick was measured against their own view on one frame and the other player's on
// the next: both walked along the average of the two views' directions. Each screen's main camera is now kept as
// its last frame left it, and the routine's two places that take the main camera's address (image 0x10c7804 and
// 0x10c7998) take the kept camera of the pad's own screen instead.
//
// Each player's emblem beside their view: split_emblem.cpp. Each player's hurt picture in their own view:
// split_effects.cpp.
//
// Outside splitscreen nothing changes: screen 0's manager every frame, one full view, the game's own motion blur
// switch. Found by its bytes.
#include "u3fix.h"
#include "u3fix_hook.h"

#include <climits>
#include <cstdio>
#include <cstring>
#include <initializer_list>

namespace u3fix {

namespace {

constexpr uint64_t kLayout = 0x18c6280;       // int32: the display layout in use (2 and 3: splitscreen)
constexpr uint64_t kManagers = 0x1d52b80;     // per screen 0x10 bytes: the camera manager's process handle, its id
constexpr uint64_t kManagerIdAt = 0x7c;       // a live process holds its id here
// the two render camera slots, 0x270 bytes each: the frame's camera goes into them later in the frame, after the
// slots' contents moved to the "previous frame" slots behind them (motion blur compares the two)
constexpr uint64_t kSlots = 0x16efe80, kSlotsSize = 2 * 0x270;
constexpr uint64_t kNetGame = 0x17d5c61, kSplitSwitch = 0x17d7b06, kSecondState = 0x17f2fc0;   // as split_pad.cpp
constexpr uint64_t kFrames = 0x1c0a4a0, kFrameSize = 0xa70, kFrameCount = 32;   // the ring of frame settings
constexpr uint64_t kFrameNumber = 0x16e7bb0;   // int64: the game's frame counter

// lea rsi,[the view object]; add rsi,0x18; call (the frame's camera, from the manager in rdi); lea r14,[the display]
constexpr unsigned char kCameraSite[] = {0x48, 0x8d, 0x35, 0x34, 0xed, 0x4d, 0x01, 0x48, 0x83, 0xc6, 0x18, 0xe8,
                                         0x8b, 0x80, 0xaa, 0x00, 0x4c, 0x8d, 0x35, 0x54, 0x46, 0x35, 0x01};
constexpr uint64_t kCameraSiteAt = 0x571c15, kCameraCall = 11, kCamera = 0x1019cb0;
// lea rax,[the render job]; mov [rsp+0xc0],rax; mov [rsp+0xc8],r12 (r12: the frame's ring entry)
constexpr unsigned char kQueueSite[] = {0x48, 0x8d, 0x05, 0xc3, 0x07, 0x00, 0x00, 0x48, 0x89, 0x84, 0x24, 0xc0,
                                        0x00, 0x00, 0x00, 0x4c, 0x89, 0xa4, 0x24, 0xc8, 0x00, 0x00, 0x00};
constexpr uint64_t kQueueSiteAt = 0xc1a106, kJob = 0xc1a8d0;
constexpr unsigned kLeaLength = 7;
// the render settings block starts with the display layout; its object motion blur switch, and where the render job
// reads it: lea rax,[the settings]; cmp byte [rax+0x1ba],0
constexpr uint64_t kObjectBlur = kLayout + 0x1ba;
constexpr unsigned char kBlurSite[] = {0x48, 0x8d, 0x05, 0x14, 0x1d, 0x95, 0x00, 0x80, 0xb8, 0xba, 0x01, 0x00, 0x00, 0x00};
constexpr uint64_t kBlurSiteAt = 0xf74565;
constexpr unsigned kBlurCompare = 7;   // the cmp, after the 7 byte lea
// the frame's two uses of screen 0's heads-up display (the displays lie 0x270 apart):
// lea r12,[the display]; mov rax,[r12]; mov rdi,r12; call [rax+0x20] (bring it up to date)
constexpr unsigned char kHudUpdateSite[] = {0x4c, 0x8d, 0x25, 0x70, 0x53, 0x29, 0x01, 0x49, 0x8b,
                                            0x04, 0x24, 0x4c, 0x89, 0xe7, 0xff, 0x50, 0x20};
// lea rdi,[the display]; xor esi,esi; mov rdx,r14; call (draw it)
constexpr unsigned char kHudDrawSite[] = {0x48, 0x8d, 0x3d, 0xf0, 0x51, 0x29, 0x01, 0x31, 0xf6,
                                          0x4c, 0x89, 0xf2, 0xe8, 0x56, 0x6c, 0xc4, 0x00};
constexpr uint64_t kHudUpdateSiteAt = 0x570c29, kHudDrawSiteAt = 0x570da9, kHud = 0x1805fa0, kHudSize = 0x270;
// mov [rdi+0x7e3],al (is the layout a splitscreen one); call (fill the camera records); lea rax,[...]
constexpr unsigned char kRecordSite[] = {0x88, 0x87, 0xe3, 0x07, 0x00, 0x00, 0xe8, 0xc1, 0x9a,
                                         0xa7, 0x00, 0x48, 0x8d, 0x05, 0x52, 0xd2, 0x47, 0x01};
constexpr uint64_t kRecordSiteAt = 0x571c44, kRecordCall = 6, kRecordFill = 0xfeb710;
constexpr uint64_t kRecords = 0x1ae6a00, kRecordSize = 0x90;   // one camera record per screen
constexpr uint64_t kMainCamera = 0x16ea550, kMainCameraSize = 0x2b0;   // the game's one main camera
// the pad routine's two places that take the main camera's address (r14: the pad's record, its player's screen at +4):
// lea rax,[the main camera]; vmovaps xmm0,[rax+0x10] (the rotation)
constexpr unsigned char kStickSiteA[] = {0x48, 0x8d, 0x05, 0x45, 0x2d, 0x62, 0x00, 0xc5, 0xf8, 0x28, 0x40, 0x10};
// lea rcx,[the main camera]; vmovaps xmm0,[rcx]; vmovaps [r14+0x20],xmm0 (the position)
constexpr unsigned char kStickSiteB[] = {0x48, 0x8d, 0x0d, 0xb1, 0x2b, 0x62, 0x00, 0xc5, 0xf8,
                                         0x28, 0x01, 0xc4, 0xc1, 0x78, 0x29, 0x46, 0x20};
constexpr uint64_t kStickSiteAAt = 0x10c7804, kStickSiteBAt = 0x10c7998;
constexpr unsigned kPadNumbers = 256;   // the stubs index by the low byte of the record's screen number

unsigned char *g_image = nullptr;
SplitViewCamera g_camera = nullptr;
void (*g_sink)(long long, int) = nullptr;
// what the render job reads as the object motion blur switch: the game's own, off in a splitscreen frame (written by
// the main thread once a frame, read by the render job's thread)
volatile unsigned char g_object_blur = 1;
// the heads-up display the frame brings up to date and draws: its address in the game (main thread only)
uint64_t g_hud = 0;
SplitViewRecords g_record_fill = nullptr;
unsigned char g_records[2][kRecordSize];   // each screen's camera record as its last frame wrote it
bool g_records_kept[2] = {false, false};
// each screen's main camera as its last frame left it (the game reads it 16 bytes at a time, aligned), and per pad
// number the address of the camera its sticks are measured against: the game's own, or a screen's kept one. Written
// by the main thread while it builds a frame, read by the game's pad routine afterwards.
alignas(16) unsigned char g_player_camera[2][kMainCameraSize];
uint64_t g_stick_camera[kPadNumbers];

// all on the game's main thread
// float: width / height of what a camera shows. The game's camera set-ups divide the horizontal scale by it, so a
// larger value shows more to the sides at the same height.
constexpr uint64_t kAspect = 0x18c6b60;
// a screen's part of the window is 21/32 of the width and half the height (shim/gow3_split_view.h, PartSize)
constexpr float kViewWider = 21.0f / 16.0f;
float g_aspect_display = 0, g_aspect_wide = 0;   // the game's own aspect and the one written (0: none written)

int g_next = 0;          // the screen of the next splitscreen frame
int g_built = -1;        // the screen of the frame being built (-1: one full view)
bool g_split_told = false;
int g_slots_of = -1;                      // the screen whose cameras the render camera slots hold
unsigned char g_slots[2][kSlotsSize];     // each screen's slots as its last frame left them
bool g_slots_kept[2] = {false, false};

int32_t read32(const unsigned char *p) { int32_t v; std::memcpy(&v, p, 4); return v; }

// the camera manager of a screen, nullptr while it has none (the game's own check of a process handle)
unsigned char *manager(const unsigned char *image, int screen) {
    unsigned char **handle;
    std::memcpy(&handle, image + kManagers + 0x10 * screen, 8);
    const int32_t id = read32(image + kManagers + 0x10 * screen + 8);
    if (!handle || !id) return nullptr;
    unsigned char *process = *handle;
    return process && read32(process + kManagerIdAt) == id ? process : nullptr;
}

}  // namespace

bool split_view_object_blur() { return g_object_blur != 0; }

uint64_t split_view_hud(int screen) { return kHud + (screen == 1 ? kHudSize : 0); }

void split_view_records(unsigned char *image, unsigned char *object, SplitViewRecords fill) {
    fill(object);   // both records from the frame's camera
    if (g_built < 0) {
        g_records_kept[0] = g_records_kept[1] = false;
        return;
    }
    const int other = g_built ^ 1;
    std::memcpy(g_records[g_built], image + kRecords + kRecordSize * g_built, kRecordSize);
    g_records_kept[g_built] = true;
    if (g_records_kept[other]) std::memcpy(image + kRecords + kRecordSize * other, g_records[other], kRecordSize);
}

void set_split_view_sink(void (*sink)(long long frame, int screen)) { g_sink = sink; }

int split_view_screen(const unsigned char *image, int *next) {
    const int32_t layout = read32(image + kLayout);
    const bool second = image[kNetGame] && (image[kSplitSwitch] || read32(image + kSecondState) == 3);
    if ((layout != 2 && layout != 3) || !second || !manager(image, 0) || !manager(image, 1)) {
        *next = 0;
        return -1;
    }
    const int screen = *next & 1;
    *next = screen ^ 1;
    return screen;
}

void split_view_aspect(unsigned char *image, int screen) {
    float now;
    std::memcpy(&now, image + kAspect, 4);
    if (screen >= 0) {
        if (now == g_aspect_wide) return;
        g_aspect_display = now;   // the game's own value: the display's shape
        g_aspect_wide = now * kViewWider;
        std::memcpy(image + kAspect, &g_aspect_wide, 4);
    } else if (g_aspect_wide != 0) {
        if (now == g_aspect_wide) std::memcpy(image + kAspect, &g_aspect_display, 4);
        g_aspect_wide = 0;
    }
}

void split_view_camera(unsigned char *image, unsigned char *first, unsigned char *out, SplitViewCamera camera) {
    g_built = split_view_screen(image, &g_next);
    if ((g_built >= 0) != g_split_told) {
        g_split_told = g_built >= 0;
        std::printf(g_split_told ? "Uncharted 3: splitscreen: the two screens are drawn on alternate frames\n"
                                 : "Uncharted 3: splitscreen: one view again\n");
        std::fflush(stdout);
    }
    g_object_blur = g_built >= 0 ? 0 : image[kObjectBlur];
    g_hud = reinterpret_cast<uint64_t>(image + split_view_hud(g_built));
    split_emblem_frame(g_built);
    split_view_aspect(image, g_built);
    split_hud_frame(g_built);
    // the "previous frame" camera of a screen is that screen's last one, not the other screen's: the slots are put
    // back to what this screen's last frame left in them before the game moves them on
    if (g_built < 0) {
        if (g_slots_of == 1 && g_slots_kept[0]) std::memcpy(image + kSlots, g_slots[0], kSlotsSize);   // screen 0's again
        g_slots_of = -1;
        g_slots_kept[0] = g_slots_kept[1] = false;
    } else {
        if (g_slots_of >= 0) {
            std::memcpy(g_slots[g_slots_of], image + kSlots, kSlotsSize);
            g_slots_kept[g_slots_of] = true;
        }
        if (g_slots_kept[g_built]) std::memcpy(image + kSlots, g_slots[g_built], kSlotsSize);
        g_slots_of = g_built;
    }
    camera(g_built == 1 ? manager(image, 1) : first, out);
}

uint64_t split_view_stick_camera(unsigned pad) { return g_stick_camera[pad % kPadNumbers]; }

int split_view_built() { return g_built; }

long long split_view_frame_number(long long counter, unsigned entry) {
    // the number nearest the counter that picks this ring entry (the frame being built is the counter's or next to it)
    const long long count = kFrameCount;
    const long long ahead = (static_cast<long long>(entry) - counter) & (count - 1);   // 0 .. 31
    return counter + (ahead < count / 2 ? ahead : ahead - count);
}

void split_view_queued(const unsigned char *image, const unsigned char *frame) {
    // the game has filled the main camera from this frame's camera by now, and reads the pads after this: pad
    // [screen] is that screen's player's
    if (g_built < 0) {
        for (uint64_t &pad : g_stick_camera) pad = reinterpret_cast<uint64_t>(image + kMainCamera);
    } else {
        std::memcpy(g_player_camera[g_built], image + kMainCamera, kMainCameraSize);
        g_stick_camera[g_built] = reinterpret_cast<uint64_t>(g_player_camera[g_built]);
    }
    const uint64_t at = static_cast<uint64_t>(frame - (image + kFrames));
    if (frame < image + kFrames || at % kFrameSize || at / kFrameSize >= kFrameCount) return;   // not a ring entry
    long long counter;
    std::memcpy(&counter, image + kFrameNumber, 8);
    const long long number = split_view_frame_number(counter, static_cast<unsigned>(at / kFrameSize));
    if (g_sink) g_sink(number, g_built);
}

namespace {

__attribute__((sysv_abi)) void frame_camera(unsigned char *first, unsigned char *out) {
    split_view_camera(g_image, first, out, g_camera);
}
__attribute__((sysv_abi)) void frame_queued(const unsigned char *frame) { split_view_queued(g_image, frame); }
__attribute__((sysv_abi)) void frame_records(unsigned char *object) {
    split_view_records(g_image, object, g_record_fill);
}

}  // namespace

namespace {

// "lea register,[screen 0's display]" becomes "register = the frame's display": mov register,&g_hud; mov register,
// [register]; back to the instruction after the lea
bool hud_stub(unsigned char *image, uint64_t size, uint64_t at, std::initializer_list<unsigned char> load,
              std::initializer_list<unsigned char> follow) {
    unsigned char *stub = stub_page_near(image, size);
    if (!stub) return false;
    unsigned n = 0;
    const uint64_t variable = reinterpret_cast<uint64_t>(&g_hud);
    const uint64_t back = reinterpret_cast<uint64_t>(image + at + kLeaLength);
    for (unsigned char b : load) stub[n++] = b;
    std::memcpy(stub + n, &variable, 8);
    n += 8;
    for (unsigned char b : follow) stub[n++] = b;
    for (unsigned char b : {0xff, 0x25, 0x00, 0x00, 0x00, 0x00}) stub[n++] = b;
    std::memcpy(stub + n, &back, 8);
    return finish_stub(stub) && jump_to(image, at, kLeaLength, stub);
}

// each screen's camera record holds its own player's camera; left alone when the game's bytes are not the expected ones
void install_records(unsigned char *image, uint64_t size) {
    if (size <= kRecords + 2 * kRecordSize ||
        find_unique(image, size, kRecordSite, sizeof kRecordSite) != kRecordSiteAt) {
        bytes_differ("splitscreen: a camera record per screen");
        return;
    }
    unsigned char *stub = stub_page_near(image, size);
    if (!stub) return;
    const unsigned char jump[] = {0xff, 0x25, 0, 0, 0, 0};
    const uint64_t target = reinterpret_cast<uint64_t>(&frame_records);
    std::memcpy(stub, jump, sizeof jump);
    std::memcpy(stub + sizeof jump, &target, 8);
    const int64_t delta = static_cast<int64_t>(reinterpret_cast<uintptr_t>(stub)) -
                          static_cast<int64_t>(reinterpret_cast<uintptr_t>(image + kRecordSiteAt + kRecordCall + 5));
    if (!finish_stub(stub) || delta < INT32_MIN || delta > INT32_MAX) return;
    g_record_fill = reinterpret_cast<SplitViewRecords>(image + kRecordFill);
    const int32_t rel = static_cast<int32_t>(delta);
    std::memcpy(image + kRecordSiteAt + kRecordCall + 1, &rel, 4);
    std::printf("Uncharted 3: splitscreen: each screen's camera record holds its player's camera (%#llx)\n",
                static_cast<unsigned long long>(kRecordSiteAt + kRecordCall));
    std::fflush(stdout);
}

// each view shows its own player's heads-up display; left alone when the game's bytes are not the expected ones
void install_hud(unsigned char *image, uint64_t size) {
    if (size <= kHud + 2 * kHudSize ||
        find_unique(image, size, kHudUpdateSite, sizeof kHudUpdateSite) != kHudUpdateSiteAt ||
        find_unique(image, size, kHudDrawSite, sizeof kHudDrawSite) != kHudDrawSiteAt) {
        bytes_differ("splitscreen: a heads-up display per view");
        return;
    }
    g_hud = reinterpret_cast<uint64_t>(image + kHud);
    const bool done = hud_stub(image, size, kHudUpdateSiteAt, {0x49, 0xbc}, {0x4d, 0x8b, 0x24, 0x24}) &&   // r12
                      hud_stub(image, size, kHudDrawSiteAt, {0x48, 0xbf}, {0x48, 0x8b, 0x3f});             // rdi
    std::printf(done ? "Uncharted 3: splitscreen: each view shows its player's heads-up display (%#llx, %#llx)\n"
                     : "Uncharted 3: splitscreen: no room for the heads-up display change (%#llx, %#llx)\n",
                static_cast<unsigned long long>(kHudUpdateSiteAt), static_cast<unsigned long long>(kHudDrawSiteAt));
    std::fflush(stdout);
}

// "lea register,[the main camera]" in the pad routine becomes "register = the camera of this pad's screen" (r14: the
// pad's record). Nothing but the register changes, the flags included:
// rax: movzx eax,byte [r14+4]; push rcx; mov rcx,the table; mov rax,[rcx+rax*8]; pop rcx
// rcx: push rax; movzx eax,byte [r14+4]; mov rcx,the table; mov rcx,[rcx+rax*8]; pop rax
// then back to the instruction after the lea
bool stick_stub(unsigned char *image, uint64_t size, uint64_t at, bool into_rcx) {
    unsigned char *stub = stub_page_near(image, size);
    if (!stub) return false;
    unsigned n = 0;
    const uint64_t table = reinterpret_cast<uint64_t>(g_stick_camera);
    const uint64_t back = reinterpret_cast<uint64_t>(image + at + kLeaLength);
    if (into_rcx) stub[n++] = 0x50;
    for (unsigned char b : {0x41, 0x0f, 0xb6, 0x46, 0x04}) stub[n++] = b;
    if (!into_rcx) stub[n++] = 0x51;
    for (unsigned char b : {0x48, 0xb9}) stub[n++] = b;
    std::memcpy(stub + n, &table, 8);
    n += 8;
    for (unsigned char b : {0x48, 0x8b, into_rcx ? 0x0c : 0x04, 0xc1, into_rcx ? 0x58 : 0x59}) stub[n++] = b;
    for (unsigned char b : {0xff, 0x25, 0x00, 0x00, 0x00, 0x00}) stub[n++] = b;
    std::memcpy(stub + n, &back, 8);
    return finish_stub(stub) && jump_to(image, at, kLeaLength, stub);
}

// each player's sticks are measured against their own view; left alone when the game's bytes are not the expected ones
void install_sticks(unsigned char *image, uint64_t size) {
    if (size <= kMainCamera + kMainCameraSize ||
        find_unique(image, size, kStickSiteA, sizeof kStickSiteA) != kStickSiteAAt ||
        find_unique(image, size, kStickSiteB, sizeof kStickSiteB) != kStickSiteBAt) {
        bytes_differ("splitscreen: each player's sticks against their own view");
        return;
    }
    for (uint64_t &pad : g_stick_camera) pad = reinterpret_cast<uint64_t>(image + kMainCamera);
    const bool done = stick_stub(image, size, kStickSiteAAt, false) && stick_stub(image, size, kStickSiteBAt, true);
    std::printf(done ? "Uncharted 3: splitscreen: each player's sticks are measured against their own view (%#llx, %#llx)\n"
                     : "Uncharted 3: splitscreen: no room for the stick change (%#llx, %#llx)\n",
                static_cast<unsigned long long>(kStickSiteAAt), static_cast<unsigned long long>(kStickSiteBAt));
    std::fflush(stdout);
}

}  // namespace

bool install_split_view(unsigned char *image, uint64_t size) {
    if (!image || size <= kManagers + 0x20 || switched_off("UNCHARTED_U3_SPLIT_VIEW")) return false;
    if (find_unique(image, size, kCameraSite, sizeof kCameraSite) != kCameraSiteAt ||
        find_unique(image, size, kQueueSite, sizeof kQueueSite) != kQueueSiteAt ||
        find_unique(image, size, kBlurSite, sizeof kBlurSite) != kBlurSiteAt)
        return false;
    // queueing the render job: tell the runtime the frame's number and screen (r12: the ring entry), then load the
    // job's address as the lea did
    unsigned char load[10] = {0x48, 0xb8};   // mov rax, the render job
    const uint64_t job_address = reinterpret_cast<uint64_t>(image + kJob);
    std::memcpy(load + 2, &job_address, 8);
    const unsigned char *queue = call_stub(image, size, {0x4c, 0x89, 0xe7} /* mov rdi,r12 */,
                                           reinterpret_cast<uint64_t>(&frame_queued), load, sizeof load,
                                           kQueueSiteAt + kLeaLength);
    // the frame's camera: jmp [rip]; the host function's address (it returns to the call's next instruction)
    unsigned char *camera = stub_page_near(image, size);
    // the object motion blur switch: push rax; mov rax, the runtime's byte; cmp byte [rax],0; pop rax; jmp [rip] back
    unsigned char *blur = stub_page_near(image, size);
    if (!queue || !camera || !blur) return false;
    {
        unsigned n = 0;
        const unsigned char *byte = const_cast<const unsigned char *>(&g_object_blur);
        const uint64_t byte_address = reinterpret_cast<uint64_t>(byte);
        const uint64_t back = reinterpret_cast<uint64_t>(image + kBlurSiteAt + sizeof kBlurSite);
        for (unsigned char b : {0x50, 0x48, 0xb8}) blur[n++] = b;
        std::memcpy(blur + n, &byte_address, 8);
        n += 8;
        for (unsigned char b : {0x80, 0x38, 0x00, 0x58, 0xff, 0x25, 0x00, 0x00, 0x00, 0x00}) blur[n++] = b;
        std::memcpy(blur + n, &back, 8);
        if (!finish_stub(blur)) return false;
    }
    const unsigned char jump[] = {0xff, 0x25, 0, 0, 0, 0};
    const uint64_t target = reinterpret_cast<uint64_t>(&frame_camera);
    std::memcpy(camera, jump, sizeof jump);
    std::memcpy(camera + sizeof jump, &target, 8);
    if (!finish_stub(camera)) return false;
    const int64_t delta = static_cast<int64_t>(reinterpret_cast<uintptr_t>(camera)) -
                          static_cast<int64_t>(reinterpret_cast<uintptr_t>(image + kCameraSiteAt + kCameraCall + 5));
    if (delta < INT32_MIN || delta > INT32_MAX) return false;
    g_image = image;
    g_camera = reinterpret_cast<SplitViewCamera>(image + kCamera);
    if (!jump_to(image, kQueueSiteAt, kLeaLength, queue) ||
        !jump_to(image, kBlurSiteAt + sizeof kBlurSite - kBlurCompare, kBlurCompare, blur))
        return false;
    const int32_t rel = static_cast<int32_t>(delta);
    std::memcpy(image + kCameraSiteAt + kCameraCall + 1, &rel, 4);
    std::printf("Uncharted 3: splitscreen: each local player gets a view (%#llx, %#llx, %#llx)\n",
                static_cast<unsigned long long>(kCameraSiteAt + kCameraCall),
                static_cast<unsigned long long>(kQueueSiteAt), static_cast<unsigned long long>(kBlurSiteAt));
    std::fflush(stdout);
    install_hud(image, size);
    install_records(image, size);
    install_sticks(image, size);
    install_split_effects(image, size);
    install_split_emblem(image, size);
    install_split_hud(image, size);
    return true;
}

}  // namespace u3fix
