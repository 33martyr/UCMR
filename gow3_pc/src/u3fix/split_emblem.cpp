// Uncharted 3 1.02, 12 Dec 2026 (GitHub #31): in splitscreen each local player's emblem is shown beside their view.
//
// PS3 1.19 gives each screen's heads-up display a second pass in splitscreen: after the display itself, with the
// viewport set to a square in the screen's free corner (the largest square that fits, centred), the multiplayer part
// of the display draws its player's emblem there once the match's players are known. The PS4 build kept that pass and
// its conditions (image 0xc32a50, run for the frame's display) but draws nothing in it: its frame has one view and no
// free corner. The pass's last step, a jump to the text flush at image 0xc32b7f, is reached exactly where PS3 drew
// the emblem.
//
// The picture exists on PS4: the multiplayer helper composes every net player's emblem into two textures, the plain
// one and the "sprayed" one with paint drips (helper source, groups G56 to G58), and the player's record holds them
// (two pointers at +0x7e8). When the game reaches that jump in a splitscreen frame, the runtime reads the two textures
// of the frame's player (square, 4 bytes a pixel, kept by the GPU in tiles of 8 x 8), lays the plain one over the
// sprayed one and hands the picture on (the presenter shows it in the screen's free corner, shim/gow3_split_view.h).
// A frame of that screen that does not reach the jump takes the picture away again, as does one full view.
//
// Outside splitscreen nothing changes. Found by its bytes.
#include "u3fix.h"
#include "u3fix_hook.h"

#include <climits>
#include <cstdio>
#include <cstring>
#include <vector>

namespace u3fix {

namespace {

constexpr uint64_t kCurrentHud = 0x1806480;   // pointer: the heads-up display being drawn
constexpr uint64_t kHudScreen = 0x1d0;        // int32 in a display: its screen
constexpr uint64_t kPlayers = 0x17cb3d0;      // per screen a pointer: the screen's net player
constexpr uint64_t kPlayerEmblems = 0x7e8;    // in a net player: pointers to its plain and its sprayed emblem
// an emblem as the helper keeps it: the texture (pointer), whether its pixels are there, its size and pixel form
constexpr uint64_t kEmblemTexture = 8, kEmblemLoaded = 0x10, kEmblemWidth = 0x14, kEmblemHeight = 0x18,
                   kEmblemForm = 0x1c;
constexpr int32_t kFormBgra = 0x57;
constexpr unsigned kEdgeMost = 256;
// the corner pass's end: mov rdi,r15; add rsp,8; pop rbx; pop r14; pop r15; pop rbp; jmp (flush the text)
constexpr unsigned char kCornerSite[] = {0x4c, 0x89, 0xff, 0x48, 0x83, 0xc4, 0x08, 0x5b, 0x41,
                                         0x5e, 0x41, 0x5f, 0x5d, 0xe9, 0x4c, 0x8c, 0x2e, 0x00};
constexpr uint64_t kCornerSiteAt = 0xc32b72, kCornerJump = 13, kFlush = 0xf1b7d0;
constexpr unsigned kLookAgain = 120;   // frames of a screen after which an unchanged emblem is read again

using Flush = void(__attribute__((sysv_abi)) *)(void *context);

unsigned char *g_image = nullptr;
Flush g_flush = nullptr;
void (*g_sink)(int, int, const unsigned char *) = nullptr;

// all on the game's main thread
int g_frame_screen = -1;   // the screen of the frame being built (-1: one full view)
struct Corner {
    bool shown = false;   // the presenter has a picture for this screen
    bool seen = false;    // this screen's frame reached the emblem's place
    unsigned age = 0;
    uint64_t plain = 0, sprayed = 0;   // where the pixels were read
    unsigned edge = 0;
    std::vector<unsigned char> picture;
} g_corner[2];
std::vector<unsigned char> g_scratch;

int32_t read32(const unsigned char *p) { int32_t v; std::memcpy(&v, p, 4); return v; }
const unsigned char *pointer_at(const unsigned char *p) {
    const unsigned char *v;
    std::memcpy(&v, p, 8);
    return v;
}

// one of a player's two emblems: its pixels and edge, nullptr while it has none the runtime can show
const unsigned char *emblem_pixels(const unsigned char *player, unsigned slot, unsigned *edge) {
    const unsigned char *emblem = pointer_at(player + kPlayerEmblems + 8 * slot);
    if (!emblem || !emblem[kEmblemLoaded] || read32(emblem + kEmblemForm) != kFormBgra) return nullptr;
    const unsigned char *texture = pointer_at(emblem + kEmblemTexture);
    if (!texture) return nullptr;
    uint32_t descriptor[8];
    std::memcpy(descriptor, texture, sizeof descriptor);
    uint64_t pixels = 0;
    if (!split_emblem_texture(descriptor, edge, &pixels)) return nullptr;
    if (read32(emblem + kEmblemWidth) != static_cast<int32_t>(*edge) ||
        read32(emblem + kEmblemHeight) != static_cast<int32_t>(*edge))
        return nullptr;
    return reinterpret_cast<const unsigned char *>(static_cast<uintptr_t>(pixels));
}

void take_away(int screen) {
    Corner &corner = g_corner[screen];
    if (corner.shown && g_sink) g_sink(screen, 0, nullptr);
    corner.shown = false;
}

}  // namespace

void set_split_emblem_sink(void (*sink)(int screen, int edge, const unsigned char *rgba)) { g_sink = sink; }

unsigned split_emblem_tiled_index(unsigned x, unsigned y, unsigned width) {
    // tiles of 8 x 8 in rows; in a tile the pixel's index takes its bits from x and y in turn, x first
    const unsigned in_tile = (x & 1) | (y & 1) << 1 | (x & 2) << 1 | (y & 2) << 2 | (x & 4) << 2 | (y & 4) << 3;
    return ((y >> 3) * (width >> 3) + (x >> 3)) * 64 + in_tile;
}

bool split_emblem_texture(const uint32_t descriptor[8], unsigned *edge, uint64_t *pixels) {
    // the GPU's texture descriptor: address / 256 | high address bits, pixel form | width - 1, height - 1 | the order
    // of the four channels, first and last level, the tiling, the kind
    const uint32_t form = descriptor[1] >> 20 & 0x3f, numbers = descriptor[1] >> 26 & 0xf;
    const uint32_t width = (descriptor[2] & 0x3fff) + 1, height = (descriptor[2] >> 14 & 0x3fff) + 1;
    const uint32_t order = descriptor[3] & 0xfff, levels = descriptor[3] >> 12 & 0xff;
    const uint32_t tiling = descriptor[3] >> 20 & 0x1f, kind = descriptor[3] >> 28;
    // four bytes a pixel as plain numbers, in memory blue, green, red, alpha; one level; small tiles; a 2D texture
    if (form != 10 || numbers != 0 || order != 0xf2e || levels != 0 || tiling != 13 || kind != 9) return false;
    if (width != height || width < 8 || width > kEdgeMost || width % 8) return false;
    *edge = width;
    *pixels = static_cast<uint64_t>(descriptor[0]) << 8 | static_cast<uint64_t>(descriptor[1] & 0xff) << 40;
    return *pixels != 0;
}

void split_emblem_compose(const unsigned char *plain, const unsigned char *sprayed, unsigned edge, unsigned char *out) {
    for (unsigned y = 0; y < edge; y++) {
        for (unsigned x = 0; x < edge; x++) {
            // the texture's first row is the picture's bottom one
            const unsigned from = split_emblem_tiled_index(x, edge - 1 - y, edge) * 4;
            unsigned colour[3] = {0, 0, 0}, alpha = 0;   // red, green, blue, each times alpha
            if (sprayed) {
                alpha = sprayed[from + 3];
                for (unsigned c = 0; c < 3; c++) colour[c] = sprayed[from + 2 - c] * alpha;
            }
            if (plain) {
                const unsigned over = plain[from + 3];
                for (unsigned c = 0; c < 3; c++)
                    colour[c] = plain[from + 2 - c] * over + (colour[c] * (255 - over) + 127) / 255;
                alpha = over + (alpha * (255 - over) + 127) / 255;
            }
            unsigned char *to = out + (y * edge + x) * 4;
            for (unsigned c = 0; c < 3; c++) to[c] = static_cast<unsigned char>((colour[c] + 127) / 255);
            to[3] = static_cast<unsigned char>(alpha);
        }
    }
}

void split_emblem_frame(int screen) {
    g_frame_screen = screen;
    for (int s = 0; s < 2; s++) {
        if (screen >= 0 && s != screen) continue;
        if (screen < 0 || !g_corner[s].seen) take_away(s);   // this screen's last frame did not show it
        g_corner[s].seen = false;
    }
}

void split_emblem_corner(const unsigned char *image) {
    const unsigned char *hud = pointer_at(image + kCurrentHud);
    if (!hud) return;
    const int32_t screen = read32(hud + kHudScreen);
    if ((screen != 0 && screen != 1) || screen != g_frame_screen) return;
    const unsigned char *player = pointer_at(image + kPlayers + 8 * screen);
    if (!player) return;
    unsigned plain_edge = 0, sprayed_edge = 0;
    const unsigned char *plain = emblem_pixels(player, 0, &plain_edge);
    const unsigned char *sprayed = emblem_pixels(player, 1, &sprayed_edge);
    if (plain && sprayed && plain_edge != sprayed_edge) sprayed = nullptr;
    if (!plain && !sprayed) return;
    const unsigned edge = plain ? plain_edge : sprayed_edge;
    Corner &corner = g_corner[screen];
    corner.seen = true;
    const uint64_t plain_at = reinterpret_cast<uintptr_t>(plain), sprayed_at = reinterpret_cast<uintptr_t>(sprayed);
    const bool same_place = corner.shown && corner.plain == plain_at && corner.sprayed == sprayed_at && corner.edge == edge;
    if (same_place && ++corner.age < kLookAgain) return;
    corner.age = 0;
    g_scratch.resize(static_cast<size_t>(edge) * edge * 4);
    split_emblem_compose(plain, sprayed, edge, g_scratch.data());
    if (same_place && g_scratch == corner.picture) return;
    corner.picture = g_scratch;
    corner.plain = plain_at;
    corner.sprayed = sprayed_at;
    corner.edge = edge;
    corner.shown = true;
    if (g_sink) g_sink(screen, static_cast<int>(edge), corner.picture.data());
}

namespace {

__attribute__((sysv_abi)) void frame_corner(void *context) {
    split_emblem_corner(g_image);
    g_flush(context);
}

}  // namespace

void install_split_emblem(unsigned char *image, uint64_t size) {
    if (size <= kCurrentHud + 8 || find_unique(image, size, kCornerSite, sizeof kCornerSite) != kCornerSiteAt) {
        bytes_differ("splitscreen: the emblems beside the views");
        return;
    }
    // the jump goes to: jmp [rip]; the host function's address (it flushes the text and returns to the pass's caller)
    unsigned char *stub = stub_page_near(image, size);
    if (!stub) return;
    const unsigned char jump[] = {0xff, 0x25, 0, 0, 0, 0};
    const uint64_t target = reinterpret_cast<uint64_t>(&frame_corner);
    std::memcpy(stub, jump, sizeof jump);
    std::memcpy(stub + sizeof jump, &target, 8);
    const int64_t delta = static_cast<int64_t>(reinterpret_cast<uintptr_t>(stub)) -
                          static_cast<int64_t>(reinterpret_cast<uintptr_t>(image + kCornerSiteAt + kCornerJump + 5));
    if (!finish_stub(stub) || delta < INT32_MIN || delta > INT32_MAX) return;
    g_image = image;
    g_flush = reinterpret_cast<Flush>(image + kFlush);
    const int32_t rel = static_cast<int32_t>(delta);
    std::memcpy(image + kCornerSiteAt + kCornerJump + 1, &rel, 4);
    std::printf("Uncharted 3: splitscreen: each player's emblem is shown beside their view (%#llx)\n",
                static_cast<unsigned long long>(kCornerSiteAt + kCornerJump));
    std::fflush(stdout);
}

}  // namespace u3fix
