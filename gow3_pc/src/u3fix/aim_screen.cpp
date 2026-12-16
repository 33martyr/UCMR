// Uncharted 2 and 3, 15 Dec 2026: in multiplayer, aim assist measures its cone around the sight in PS3 screen pixels.
//
// Aim assist weighs each character near the sight by how far it is from the sight on screen, in pixels of the render:
// the weight projects the character with the render size the game keeps (a block with the width at +8 and the height
// at +0xc), takes its distance from the sight's screen position (which the caller projected the same way) with a
// distance function, and compares that distance with the preset's cone. The presets give the cone in pixels of the
// screen they were made for. Multiplayer takes PS3's presets (the import, dctools/dcconv.cpp aim_settings_convert),
// made for PS3 multiplayer's 720 lines; measured in 1080 render lines the cone was two thirds of PS3's as an angle, in
// 2160 lines one third, so aim assist caught and held fewer targets. In net games the weight's call of the distance
// function now goes through distance(): it calls the game's function, then scales the distance by 720 / render height,
// so a pixel is the same angle as on PS3 at any resolution.
// Outside net games (the campaign, with the remaster's own presets) the distance is the game's.
// Uncharted 2's runtime installs this only for multiplayer (u2mp), where it applies always.
//
// The device rule (owner, 8 Dec 2026): aim assist is the game's own with a controller and does not exist with the
// mouse and keyboard. Uncharted 3 skips it at its "aim assist off" option (aim_assist.cpp). In Uncharted 2 multiplayer
// (one local player) the distance is put past the cone while the player aims with the mouse and keyboard
// (gpu/shim/gow3_aim_device.h): every character then weighs nothing, so aim assist has no target and lets go as it does
// when none is near the sight.
//
// Found by their bytes (the same in both games): the weight's projection, whose lea names the size block, and the call
// of the distance function after it; all or nothing. UNCHARTED_AIM_PS3_SCREEN=0 leaves the game alone.
#include "u3fix.h"
#include "u3fix_hook.h"

#include "../../gpu/shim/gow3_aim_device.h"
#include "../../gpu/shim/gow3_netgame.h"

#include <cfloat>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace u3fix {

namespace {

// after the lea of the size block (lea rax,[rip+block]): the projection, then mov ecx,[rax+8]; mov eax,[rax+0xc] and
// the conversion of the width
constexpr unsigned char kProjection[] = {0xc4, 0xe3, 0x79, 0x04, 0xc1, 0xff, 0xc5, 0xf8, 0x53, 0xe0, 0xc5, 0xf8, 0x59,
                                         0xc4, 0x8b, 0x48, 0x08, 0x8b, 0x40, 0x0c, 0xc4, 0xe1, 0xfa, 0x2a, 0xd9};
constexpr unsigned char kLea[] = {0x48, 0x8d, 0x05};   // lea rax,[rip+disp32]
constexpr unsigned kLeaLength = 7;
// the distance call: mov dword [rbp-0x54],0; lea rdi,[rbp-0x38] (the result); lea rsi,[rbp-0x50]; lea rdx,[rbp-0x68]; call
constexpr unsigned char kCall[] = {0xc7, 0x45, 0xac, 0x00, 0x00, 0x00, 0x00, 0x48, 0x8d, 0x7d, 0xc8,
                                   0x48, 0x8d, 0x75, 0xb0, 0x48, 0x8d, 0x55, 0x98, 0xe8};
constexpr unsigned kCallAt = sizeof kCall - 1;
constexpr uint64_t kCallWithin = 0x200;   // the call follows the projection within this many bytes
constexpr float kPs3Lines = 720.0f;
constexpr unsigned kDistance = 2;   // the result's distance, a float at +8

using Distance = void(__attribute__((sysv_abi)) *)(float *result, const float *a, const float *b);
Distance g_distance = nullptr;
const unsigned char *g_size = nullptr;   // the game's size block
bool g_always = false;   // Uncharted 2 multiplayer: every game is a net game, and the device rule is applied here

__attribute__((sysv_abi)) void distance(float *result, const float *a, const float *b) {
    g_distance(result, a, b);
    if (!g_always && !Gow3NetGame::Active()) return;
    if (g_always && Gow3AimDevice::Get(0)) {   // the mouse and keyboard: past every cone
        result[kDistance] = FLT_MAX;
        return;
    }
    int32_t height;
    std::memcpy(&height, g_size + 12, 4);
    if (height > 0) result[kDistance] *= kPs3Lines / static_cast<float>(height);
}

}  // namespace

bool install_aim_screen(unsigned char *image, uint64_t size, const char *game, bool always) {
    const uint64_t projection = find_unique(image, size, kProjection, sizeof kProjection);
    const uint64_t pattern = find_unique(image, size, kCall, sizeof kCall);
    if (projection == kNotFound || pattern == kNotFound) return false;
    const uint64_t call = pattern + kCallAt;
    int32_t to_size, to_distance;
    std::memcpy(&to_size, image + projection - 4, 4);
    std::memcpy(&to_distance, image + call + 1, 4);
    const uint64_t block = projection + static_cast<int64_t>(to_size);   // the lea ends where the pattern starts
    const uint64_t target = call + 5 + static_cast<int64_t>(to_distance);
    if (projection < kLeaLength || std::memcmp(image + projection - kLeaLength, kLea, sizeof kLea) || call < projection ||
        call - projection > kCallWithin || block + 16 > size || target >= size) {
        std::printf("%s: aim assist screen: the game's bytes differ from the expected ones, left alone\n", game);
        std::fflush(stdout);
        return false;
    }
    const char *off = std::getenv("UNCHARTED_AIM_PS3_SCREEN");
    if (off && std::strcmp(off, "0") == 0) {
        std::printf("%s: UNCHARTED_AIM_PS3_SCREEN=0: aim assist measures in render pixels\n", game);
        std::fflush(stdout);
        return false;
    }
    unsigned char *stub = stub_page_near(image, size);
    if (!stub) return false;
    // the call goes to the stub: mov rax,distance; jmp rax (the call pushed its return address)
    const uint64_t handler = reinterpret_cast<uint64_t>(&distance);
    stub[0] = 0x48;
    stub[1] = 0xb8;
    std::memcpy(stub + 2, &handler, 8);
    stub[10] = 0xff;
    stub[11] = 0xe0;
    const int64_t delta = static_cast<int64_t>(reinterpret_cast<uintptr_t>(stub)) -
                          static_cast<int64_t>(reinterpret_cast<uintptr_t>(image + call + 5));
    if (delta < INT32_MIN || delta > INT32_MAX || !finish_stub(stub)) return false;
    g_distance = reinterpret_cast<Distance>(image + target);
    g_size = image + block;
    g_always = always;
    const int32_t rel = static_cast<int32_t>(delta);
    std::memcpy(image + call + 1, &rel, 4);
    std::printf("%s: aim assist measures its cone in PS3 screen pixels (720 lines)%s (%#llx)\n", game,
                always ? ", none with the mouse and keyboard" : " in net games", static_cast<unsigned long long>(call));
    std::fflush(stdout);
    return true;
}

}  // namespace u3fix
