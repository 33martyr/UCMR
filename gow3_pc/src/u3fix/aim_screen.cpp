// Uncharted 2 and 3, 15 Dec 2026 (all of the aim code since 21 Dec 2026): in multiplayer, aim assist measures the
// screen in PS3 pixels.
//
// Aim assist works on screen positions in pixels of the render: the aim update projects the sight and the characters
// with the render size the game keeps (a block with the width at +8 and the height at +0xc), picks the character
// nearest the sight, slows the turn and pulls the view while the sight is within the preset's radii of it, and its
// tracker and weight project the same way. The presets give those radii in pixels of the screen they were made for.
// Multiplayer takes PS3's presets (the import, dctools/dcconv.cpp aim_settings_convert), made for PS3 multiplayer's 720
// lines; measured in 1080 render lines every radius was two thirds of PS3's as an angle, in 2160 lines one third, so
// moving the sight across an enemy did not slow it as on PS3 (owner, 21 Dec 2026). Until then only the weight's
// distance was scaled, and only in Uncharted 3: Uncharted 2's own install found the call already taken and changed
// nothing.
//
// Now each place in the aim code that names the size block (seven in each game: two in the update's sight projections,
// its pick and its slow-down, one in the tracker, two in the weight) names a copy instead. refresh() writes the copy
// before each use: in net games 720 lines high and as wide as the render's shape gives at that height, so every
// position, distance and radius is in PS3 pixels and a pixel is the same angle as on PS3 at any resolution; outside
// net games (the campaign, with the remaster's own presets) the game's own size. Nothing else reads the copy: the
// positions stay inside those functions. Uncharted 2's runtime installs this only for multiplayer (u2mp), where it
// applies always.
//
// The device rule (owner, 8 Dec 2026): aim assist is the game's own with a controller and does not exist with the
// mouse and keyboard. Uncharted 3 skips it at its "aim assist off" option (aim_assist.cpp). In Uncharted 2 multiplayer
// (one local player) the weight's distance is put past the cone while the player aims with the mouse and keyboard
// (gpu/shim/gow3_aim_device.h): every character then weighs nothing, so aim assist has no target and lets go as it does
// when none is near the sight.
//
// Found by their bytes: the weight's projection, whose lea names the size block, the call of the distance function
// after it, and the seven lea instructions that name the block, each by the instructions after it (one set for each
// game); all or nothing. UNCHARTED_AIM_PS3_SCREEN=0 leaves the game alone.
#include "u3fix.h"
#include "u3fix_hook.h"

#include "../../gpu/shim/gow3_aim_device.h"
#include "../../gpu/shim/gow3_netgame.h"

#include <cfloat>
#include <cmath>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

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
constexpr int32_t kPs3Lines = 720;
constexpr unsigned kBlockBytes = 16;
constexpr unsigned kDistance = 2;   // the result's distance, a float at +8

// The places in the aim code that name the size block (lea r64,[rip+block]), each by the instructions after the lea.
// Uncharted 3, then Uncharted 2; the weight's two and the pick are the same in both.
using Bytes = std::vector<unsigned char>;
const Bytes kWeightOne = {0xc4, 0xe3, 0x79, 0x04, 0xc7, 0xff, 0xc5, 0xf8, 0x53, 0xd0, 0xc5, 0xf8, 0x59, 0xc2, 0x8b,
                          0x48, 0x08, 0x8b, 0x40, 0x0c};
const Bytes kWeightTwo = {0xc4, 0xe3, 0x79, 0x04, 0xc1, 0xff, 0xc5, 0xf8, 0x53, 0xe0, 0xc5, 0xf8, 0x59, 0xc4, 0x8b,
                          0x48, 0x08, 0x8b, 0x40, 0x0c};
const Bytes kPick = {0x8b, 0x41, 0x08, 0x8b, 0x49, 0x0c, 0xc4, 0xe1, 0xfa, 0x2a, 0xd8, 0xc5, 0xfa, 0x10, 0x25};
const std::vector<Bytes> kSites[] = {
    {
        // the update: the sight's projections, the pick, the slow-down; the tracker; the weight
        {0xc4, 0xe3, 0x79, 0x04, 0xc7, 0xff, 0xc5, 0xf8, 0x53, 0xc8, 0xc5, 0xf8, 0x59, 0xc1, 0x8b, 0x51, 0x08, 0x8b, 0x49,
         0x0c},
        {0x8b, 0x72, 0x08, 0x8b, 0x52, 0x0c, 0x84, 0xc9, 0x0f, 0x84},
        kPick,
        {0x48, 0x8b, 0x8b, 0xd8, 0x02, 0x00, 0x00, 0x48, 0x85, 0xc9, 0x74},
        {0x8b, 0x48, 0x08, 0x8b, 0x40, 0x0c, 0x45, 0x0f, 0xb7, 0x96, 0xd0, 0x02, 0x00, 0x00},
        kWeightOne,
        kWeightTwo,
    },
    {
        {0xc4, 0xe3, 0x79, 0x04, 0xc2, 0xff, 0xc5, 0xf8, 0x53, 0xc8, 0xc5, 0xf8, 0x59, 0xc1, 0x8b, 0x48, 0x08, 0x8b, 0x40,
         0x0c},
        {0x8b, 0x4a, 0x0c, 0x84, 0xc0, 0x0f, 0x84},
        kPick,
        {0x0f, 0x82, 0x84, 0x00, 0x00, 0x00, 0xc4, 0xe3, 0x79, 0x04, 0xe0, 0xff},
        {0x8b, 0x48, 0x08, 0x8b, 0x50, 0x0c, 0x41, 0x0f, 0xb7, 0x85, 0xd0, 0x02, 0x00, 0x00},
        kWeightOne,
        kWeightTwo,
    },
};

using Distance = void(__attribute__((sysv_abi)) *)(float *result, const float *a, const float *b);
Distance g_distance = nullptr;
const unsigned char *g_block = nullptr;   // the game's size block
unsigned char g_copy[kBlockBytes];        // what the aim code reads instead
bool g_always = false;   // Uncharted 2 multiplayer: every game is a net game, and the device rule is applied here

// before each place reads the block: the copy, in PS3 pixels in net games
__attribute__((sysv_abi)) void refresh() {
    unsigned char block[kBlockBytes];
    std::memcpy(block, g_block, kBlockBytes);
    int32_t width, height;
    std::memcpy(&width, block + 8, 4);
    std::memcpy(&height, block + 12, 4);
    if ((g_always || Gow3NetGame::Active()) && height > 0) {
        width = static_cast<int32_t>(std::lround(static_cast<double>(width) * kPs3Lines / height));
        std::memcpy(block + 8, &width, 4);
        std::memcpy(block + 12, &kPs3Lines, 4);
    }
    std::memcpy(g_copy, block, kBlockBytes);
}

__attribute__((sysv_abi)) void distance(float *result, const float *a, const float *b) {
    g_distance(result, a, b);
    if (g_always && Gow3AimDevice::Get(0)) result[kDistance] = FLT_MAX;   // the mouse and keyboard: past every cone
}

// every lea r64,[rip+disp32] in the image that names the block
std::vector<uint64_t> block_leas(const unsigned char *image, uint64_t size, uint64_t block) {
    std::vector<uint64_t> found;
    for (uint64_t at = 0; at + kLeaLength <= size; at++) {
        if ((image[at] != 0x48 && image[at] != 0x4c) || image[at + 1] != 0x8d || (image[at + 2] & 0xc7) != 0x05) continue;
        int32_t disp;
        std::memcpy(&disp, image + at + 3, 4);
        if (at + kLeaLength + static_cast<int64_t>(disp) == block) found.push_back(at);
    }
    return found;
}

// the lea of each site of one game's set, or empty when any site is missing or not unique
std::vector<uint64_t> aim_sites(const unsigned char *image, uint64_t size, const std::vector<uint64_t> &leas,
                                const std::vector<Bytes> &sites) {
    std::vector<uint64_t> found;
    for (const Bytes &after : sites) {
        uint64_t only = kNotFound;
        unsigned count = 0;
        for (uint64_t at : leas)
            if (at + kLeaLength + after.size() <= size &&
                std::memcmp(image + at + kLeaLength, after.data(), after.size()) == 0) {
                only = at;
                count++;
            }
        if (count != 1) return {};
        found.push_back(only);
    }
    return found;
}

}  // namespace

bool install_aim_screen(unsigned char *image, uint64_t size, const char *game, bool always) {
    // Uncharted 2's executable has the same bytes, so the Uncharted 3 fixes (net games only) hook it first; Uncharted 2
    // multiplayer's own install then only makes it apply always (Uncharted 2 names no net-game flag)
    if (g_distance) {
        if (!always) return true;
        g_always = true;
        std::printf("%s: aim assist measures the screen in PS3 pixels (720 lines), none with the mouse and keyboard\n",
                    game);
        std::fflush(stdout);
        return true;
    }
    const uint64_t projection = find_unique(image, size, kProjection, sizeof kProjection);
    const uint64_t pattern = find_unique(image, size, kCall, sizeof kCall);
    if (projection == kNotFound || pattern == kNotFound) return false;
    const uint64_t call = pattern + kCallAt;
    int32_t to_size, to_distance;
    std::memcpy(&to_size, image + projection - 4, 4);
    std::memcpy(&to_distance, image + call + 1, 4);
    const uint64_t block = projection + static_cast<int64_t>(to_size);   // the lea ends where the pattern starts
    const uint64_t target = call + 5 + static_cast<int64_t>(to_distance);
    std::vector<uint64_t> sites;
    if (projection >= kLeaLength && block + kBlockBytes <= size) {
        const std::vector<uint64_t> leas = block_leas(image, size, block);
        for (const std::vector<Bytes> &set : kSites)
            if (sites.empty()) sites = aim_sites(image, size, leas, set);
    }
    if (projection < kLeaLength || std::memcmp(image + projection - kLeaLength, kLea, sizeof kLea) || call < projection ||
        call - projection > kCallWithin || block + kBlockBytes > size || target >= size || sites.empty()) {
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
    // each site: a stub that refreshes the copy, then puts its address in the lea's register (mov r64,imm64); the flags
    // are kept, since the code after one of the leas tests flags set before it
    std::vector<unsigned char *> stubs;
    const uint64_t copy = reinterpret_cast<uint64_t>(g_copy);
    for (uint64_t at : sites) {
        const unsigned reg = ((image[at + 2] >> 3) & 7) | (image[at] == 0x4c ? 8 : 0);
        unsigned char tail[10] = {static_cast<unsigned char>(reg >= 8 ? 0x49 : 0x48),
                                  static_cast<unsigned char>(0xb8 + (reg & 7))};
        std::memcpy(tail + 2, &copy, 8);
        unsigned char *stub = call_stub(image, size, {}, reinterpret_cast<uint64_t>(&refresh), tail, sizeof tail,
                                        at + kLeaLength, true);
        if (!stub) return false;
        stubs.push_back(stub);
    }
    // the distance call goes to a stub: mov rax,distance; jmp rax (the call pushed its return address)
    unsigned char *stub = stub_page_near(image, size);
    if (!stub) return false;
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
    g_block = image + block;
    g_always = always;
    for (size_t i = 0; i < sites.size(); i++) jump_to(image, sites[i], kLeaLength, stubs[i]);   // the stubs are in range
    const int32_t rel = static_cast<int32_t>(delta);
    std::memcpy(image + call + 1, &rel, 4);
    std::printf("%s: aim assist measures the screen in PS3 pixels (720 lines)%s: sight, pick, slow-down, tracker and "
                "weight (%#llx..%#llx)\n",
                game, always ? ", none with the mouse and keyboard" : " in net games",
                static_cast<unsigned long long>(sites.front()), static_cast<unsigned long long>(sites.back()));
    std::fflush(stdout);
    return true;
}

}  // namespace u3fix
