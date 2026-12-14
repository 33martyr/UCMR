// Uncharted 3 1.02, 14 Dec 2026 (GitHub #31): in splitscreen a player's hurt picture (the colours drain to grey while
// they are shot or bleed out) shows in their own view only.
//
// Each screen has a routine (image 0xc1ccc0, once a frame per screen, the screen's number at +0x318 of its object)
// that turns how hurt the screen's player is into render settings: it smooths the amount in two values of its own
// (image 0x1bbb510 and 0x1bbb520, one pair for both screens) and asks the game's settings for a black-and-white
// amount, a contrast and a tint, each request naming the address of the setting it changes inside the one set of
// render settings the frame is drawn with (image 0x1b3b4e0; the routine takes that address from image 0x16e2fb8 in 35
// places). A request stays for a few frames, and once a frame the game writes every request's value to the address it
// names. PS3 draws both screens in one frame from those settings; here the two screens are drawn on alternate frames
// from the same settings, so both views turned grey when one player was hurt, and the two players' amounts were
// smoothed into each other.
//
// While the game shows two views, each screen's routine now runs with its own pair of smoothing values and with a
// copy of the render settings of its own as the place its requests name, so the game writes each player's values into
// that player's copy and not into the frame's settings. Before the game's requests are written, both copies hold the
// frame's settings as they were a frame earlier; after they are written (image 0x57261b, the last call of the camera
// step), every setting that changed in the copy of the frame's screen goes into the frame's settings. A setting that
// another request changes at the same time takes the routine's value as it is, where the game would blend the two.

#include "u3fix.h"
#include "u3fix_hook.h"

#include <climits>
#include <cstdio>
#include <cstring>

namespace u3fix {

namespace {

constexpr uint64_t kSettings = 0x1b3b4e0, kSettingsSize = 0xc50;   // the render settings a frame is drawn with
constexpr uint64_t kSettingsSlot = 0x16e2fb8;                      // where the game keeps their address
constexpr uint64_t kSmoothed = 0x1bbb510, kSmoothedSize = 0x20;    // the routine's two smoothed values and their flags
constexpr uint64_t kScreenOf = 0x318;                              // the screen's number in the routine's object
// the routine's first instructions: push rbp; mov rbp,rsp; push r15 (moved to the stub), then the rest of its entry
constexpr unsigned char kEffects[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54,
                                      0x53, 0x48, 0x83, 0xec, 0x78, 0x41, 0x89, 0xf6, 0xc5, 0xfa, 0x11, 0x45,
                                      0x84, 0x49, 0x89, 0xff, 0x4c, 0x8d, 0x25, 0x45, 0xa4, 0xac, 0x00};
constexpr uint64_t kEffectsAt = 0xc1ccc0, kEffectsLength = 0x240d;
constexpr unsigned kEffectsMoved = 6, kSlotUses = 35;
// add rsi,[the settings' address]: the form of every use of it in the routine
constexpr unsigned char kSlotUse[] = {0x48, 0x03, 0x35};
// xor edi,edi; mov rsi,rbx; call (keep the frame's camera); call; mov rax,[r15]
constexpr unsigned char kFrameSite[] = {0x31, 0xff, 0x48, 0x89, 0xde, 0xe8, 0xa0, 0xe1, 0xc4,
                                        0x00, 0xe8, 0x5b, 0x14, 0xba, 0x00, 0x49, 0x8b, 0x07};
constexpr uint64_t kFrameSiteAt = 0x572616, kFrameCall = 5, kKeepCamera = 0x11c07c0;

// every register an argument can arrive in is handed on as it came
using Effects = void(__attribute__((sysv_abi)) *)(unsigned char *object, uint64_t, uint64_t, uint64_t, uint64_t,
                                                  uint64_t, double, double, double, double);
using KeepCamera = void(__attribute__((sysv_abi)) *)(uint64_t, uint64_t);

unsigned char *g_image = nullptr;
Effects g_effects = nullptr;         // the game's routine, past the jump at its entry
KeepCamera g_keep_camera = nullptr;
unsigned char *g_slot = nullptr;     // what the routine reads as the settings' address (8 bytes near the image)
// main thread only: the frame's settings as the game last wrote them, each screen's copy, each screen's smoothed values
unsigned char g_last[kSettingsSize];
unsigned char g_own[2][kSettingsSize];
unsigned char g_smoothed[2][kSmoothedSize];
bool g_smoothed_kept[2] = {false, false};
bool g_two_views = false;

}  // namespace

void split_effects_frame(unsigned char *image, int screen) {
    unsigned char *settings = image + kSettings;
    g_two_views = screen == 0 || screen == 1;
    if (!g_two_views) g_smoothed_kept[0] = g_smoothed_kept[1] = false;
    for (uint64_t at = 0; at + 4 <= kSettingsSize; at += 4) {
        const bool changed = g_two_views && std::memcmp(g_own[screen] + at, g_last + at, 4) != 0;
        std::memcpy(g_last + at, settings + at, 4);
        if (changed) std::memcpy(settings + at, g_own[screen] + at, 4);
    }
    std::memcpy(g_own[0], g_last, kSettingsSize);
    std::memcpy(g_own[1], g_last, kSettingsSize);
}

uint64_t split_effects_begin(unsigned char *image, int screen) {
    if (!g_two_views || (screen != 0 && screen != 1)) return reinterpret_cast<uint64_t>(image + kSettings);
    if (g_smoothed_kept[screen]) std::memcpy(image + kSmoothed, g_smoothed[screen], kSmoothedSize);
    return reinterpret_cast<uint64_t>(g_own[screen]);
}

void split_effects_end(unsigned char *image, int screen) {
    if (!g_two_views || (screen != 0 && screen != 1)) return;
    std::memcpy(g_smoothed[screen], image + kSmoothed, kSmoothedSize);
    g_smoothed_kept[screen] = true;
}

namespace {

__attribute__((sysv_abi)) void effects(unsigned char *object, uint64_t a, uint64_t b, uint64_t c, uint64_t d,
                                       uint64_t e, double x, double y, double z, double w) {
    int screen;
    std::memcpy(&screen, object + kScreenOf, 4);
    const uint64_t own = split_effects_begin(g_image, screen);
    std::memcpy(g_slot, &own, 8);
    g_effects(object, a, b, c, d, e, x, y, z, w);
    const uint64_t settings = reinterpret_cast<uint64_t>(g_image + kSettings);
    std::memcpy(g_slot, &settings, 8);
    split_effects_end(g_image, screen);
}

__attribute__((sysv_abi)) void frame_settings(uint64_t slot, uint64_t camera) {
    split_effects_frame(g_image, split_view_built());
    g_keep_camera(slot, camera);
}

// the places in the routine that hold the distance to the settings' address (each an add rsi,[rip + distance])
unsigned slot_uses(const unsigned char *image, uint64_t uses[kSlotUses]) {
    unsigned count = 0;
    for (uint64_t at = kEffectsAt; at + 7 <= kEffectsAt + kEffectsLength; ++at) {
        if (std::memcmp(image + at, kSlotUse, sizeof kSlotUse) != 0) continue;
        int32_t distance;
        std::memcpy(&distance, image + at + 3, 4);
        if (at + 7 + static_cast<int64_t>(distance) != kSettingsSlot) continue;
        if (count < kSlotUses) uses[count] = at + 3;
        ++count;
    }
    return count;
}

int32_t distance_between(const unsigned char *to, const unsigned char *from, bool *fits) {
    const int64_t distance = static_cast<int64_t>(reinterpret_cast<uintptr_t>(to)) -
                             static_cast<int64_t>(reinterpret_cast<uintptr_t>(from));
    if (distance < INT32_MIN || distance > INT32_MAX) *fits = false;
    return static_cast<int32_t>(distance);
}

}  // namespace

void install_split_effects(unsigned char *image, uint64_t size) {
    uint64_t uses[kSlotUses];
    if (size <= kSmoothed + kSmoothedSize || size <= kSettings + kSettingsSize ||
        find_unique(image, size, kEffects, sizeof kEffects) != kEffectsAt ||
        find_unique(image, size, kFrameSite, sizeof kFrameSite) != kFrameSiteAt ||
        slot_uses(image, uses) != kSlotUses) {
        bytes_differ("splitscreen: each player's hurt picture in their own view");
        return;
    }
    unsigned char *data = stub_page_near(image, size);   // stays a data page: the address the routine reads
    unsigned char *stub = stub_page_near(image, size);
    if (!data || !stub) return;
    bool fits = true;
    int32_t use_distance[kSlotUses];
    for (unsigned i = 0; i < kSlotUses; ++i) use_distance[i] = distance_between(data, image + uses[i] + 4, &fits);
    // the stub: jmp [the runtime's routine]; then the game's routine past its entry: the moved instructions and
    // jmp [the rest of it]; then jmp [the runtime's step after the game's requests are written]
    const unsigned char jump[] = {0xff, 0x25, 0, 0, 0, 0};
    const uint64_t to_effects = reinterpret_cast<uint64_t>(&effects);
    const uint64_t rest = reinterpret_cast<uint64_t>(image + kEffectsAt + kEffectsMoved);
    const uint64_t to_frame = reinterpret_cast<uint64_t>(&frame_settings);
    unsigned n = 0;
    std::memcpy(stub + n, jump, sizeof jump);
    std::memcpy(stub + n + sizeof jump, &to_effects, 8);
    n += 16;
    unsigned char *original = stub + n;
    std::memcpy(stub + n, kEffects, kEffectsMoved);
    n += kEffectsMoved;
    std::memcpy(stub + n, jump, sizeof jump);
    std::memcpy(stub + n + sizeof jump, &rest, 8);
    n += 16;
    unsigned char *frame = stub + n;
    std::memcpy(stub + n, jump, sizeof jump);
    std::memcpy(stub + n + sizeof jump, &to_frame, 8);
    const int32_t frame_distance = distance_between(frame, image + kFrameSiteAt + kFrameCall + 5, &fits);
    if (!fits || !finish_stub(stub)) return;
    g_image = image;
    g_slot = data;
    const uint64_t settings = reinterpret_cast<uint64_t>(image + kSettings);
    std::memcpy(g_slot, &settings, 8);
    std::memcpy(g_last, image + kSettings, kSettingsSize);
    std::memcpy(g_own[0], g_last, kSettingsSize);
    std::memcpy(g_own[1], g_last, kSettingsSize);
    g_effects = reinterpret_cast<Effects>(original);
    g_keep_camera = reinterpret_cast<KeepCamera>(image + kKeepCamera);
    for (unsigned i = 0; i < kSlotUses; ++i) std::memcpy(image + uses[i], &use_distance[i], 4);
    std::memcpy(image + kFrameSiteAt + kFrameCall + 1, &frame_distance, 4);
    const bool done = jump_to(image, kEffectsAt, kEffectsMoved, stub);
    std::printf(done ? "Uncharted 3: splitscreen: each player's hurt picture shows in their own view (%#llx, %#llx)\n"
                     : "Uncharted 3: splitscreen: no room for the hurt picture change (%#llx, %#llx)\n",
                static_cast<unsigned long long>(kEffectsAt), static_cast<unsigned long long>(kFrameSiteAt + kFrameCall));
    std::fflush(stdout);
}

}  // namespace u3fix
