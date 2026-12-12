// Uncharted 3 1.02, 12 Dec 2026 (GitHub #31): in a splitscreen view each part of the heads-up display keeps its
// shape and its place, as on PS3.
//
// A splitscreen view is 21/16 times as wide as the display's shape (split_view.cpp), and the frame the game draws
// for it is stretched that much sideways when it is shown. The scene is drawn for that (the cameras' aspect), but
// everything two-dimensional is laid out on 1280 x 720 over the whole frame and would be stretched with it.
//
// PS3 1.19 lays its display out on the same 1280 x 720. In a splitscreen view each part of it (the weapon, the
// score, a prompt ...) first asks for a viewport of its own: 16:9 and 400 of the display's 720 lines high, placed so
// that the part's anchor stays where it is in the view. The anchor is the corner, edge or centre the part belongs to
// (96 / 640 / 1184 across, 54 / 360 / 666 down) or, for parts that follow something in the scene, the part's own
// position. So a part has its own shape, a little larger than half size, and sits in its corner. The PS4 build still
// makes these requests where PS3 does, but they no longer do anything (each only asks for the queued 2D to be drawn,
// without a draw context, which draws nothing), and they no longer say which anchor.
//
// What a part draws on PS4 goes into the frame's queue of 2D commands (pictures as four corners in layout units,
// lists of pictures with a transform) or, for most text, straight into the text batches, whose layout size and
// scales say where it lands. So here each request starts a part: what the part queued gets PS3's placement when
// the next request (or the end of the display) comes, and text it draws at once gets it through the batches'
// values. The anchor is taken from where the part's pictures and text are: near an edge that edge's anchor, in the
// middle the middle's, between them in proportion, so a part that slides in does not jump. A part's placement is
// the one found for it in the screen's frame before, so its text and pictures always agree. A part that covers most
// of the layout (a fade, a full-screen overlay) is left as it is. Outside splitscreen nothing is looked at or
// changed. Found by its bytes.
#include "u3fix.h"
#include "u3fix_hook.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace u3fix {

namespace {

// the game's "draw the queued 2D" function and its text function start with the same instructions: push rbp;
// mov rbp,rsp; push r15; push r14; push r13; push r12; push rbx; sub rsp,..
constexpr unsigned char kDraw[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                   0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x28, 0x48, 0x89, 0x7d,
                                   0xc0, 0x48, 0x8d, 0x05, 0x3c, 0xb9, 0x7c, 0x00};
constexpr uint64_t kDrawAt = 0xf1b7d0;
// ... sub rsp,0x158; mov [rbp-0x148],rsi; mov [rbp-0x170],rdi
constexpr unsigned char kWrite[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54,
                                    0x53, 0x48, 0x81, 0xec, 0x58, 0x01, 0x00, 0x00, 0x48, 0x89, 0xb5, 0xb8,
                                    0xfe, 0xff, 0xff, 0x48, 0x89, 0xbd, 0x90, 0xfe, 0xff, 0xff};
constexpr uint64_t kWriteAt = 0xf1baf0;
constexpr unsigned kMoved = 6;   // push rbp; mov rbp,rsp; push r15: the instructions a jump replaces
// the text batches: seven records of the layout's width and height, then the scales across and down;
// screen x = scale * (x - width / 2), screen y = scale * (height / 2 - y). Text a part draws at once uses them.
constexpr uint64_t kText = 0x1d3ff30, kTextStride = 0x18;
constexpr unsigned kTexts = 7;
// the frame's queued 2D: a ring of commands around the one this address names, the newest first; a command has the
// next one at +0 and its kind at +0x10
constexpr uint64_t kQueue = 0x18c8778, kNext = 0, kKind = 0x10;
// a picture: four corners from +0x20, 0x40 bytes each, x and y first, in layout units
constexpr uint32_t kPicture = 0x303a;
constexpr uint64_t kCorners = 0x20, kCorner = 0x40;
// a list of pictures: at +0x40 four rows of four floats, the layout position a picture's corner (x, y) is drawn at
// being x * row 0 + y * row 1 + row 3
constexpr uint32_t kPictures = 0x303f;
constexpr uint64_t kPicturesRows = 0x40;
// a queued text (two kinds): at +0x70 the same kind of rows, but for the text's screen position (-1 .. 1)
constexpr uint32_t kTextA = 0x303d, kTextB = 0x303e;
constexpr uint64_t kTextRows = 0x70;
// queued when the display's draw is over
constexpr uint32_t kDisplayOver = 0x3043;

// PS3's layout, a view's part of it, the lines a part's viewport is high, and its anchors
constexpr float kWidth = 1280, kHeight = 720, kViewWidth = kWidth * 21 / 32, kViewHeight = kHeight / 2;
constexpr float kLines = 400;
constexpr float kAcross[3] = {96, 640, 1184}, kDown[3] = {54, 360, 666};

struct Box {
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    void add(float x, float y) {
        if (!(x > -1e6f && x < 1e6f && y > -1e6f && y < 1e6f)) return;
        x0 = x < x0 ? x : x0, x1 = x > x1 ? x : x1, y0 = y < y0 ? y : y0, y1 = y > y1 ? y : y1;
    }
    bool any() const { return x1 >= x0; }
};

// a part: the request that starts it (where it returns to in the image) and which of that request's parts in the
// frame it is
struct Part {
    uint64_t request = 0;
    unsigned nth = 0;
};
struct Known {   // what was found for a part in the screen's frame before
    Part part;
    int screen;
    bool placed;
    HudPlace place;
};

unsigned char *g_image = nullptr;
int g_screen = -1;           // the screen of the frame being built (-1: one full view)
bool g_part = false;         // a part is being drawn
Part g_now;                  // ... this one
Box g_box;                   // ... where its text is so far
bool g_placed = false;       // ... and it has a placement
HudPlace g_place;
float g_own[kTexts][4];      // the game's own text values while a placement is set
constexpr unsigned kSeen = 8192, kParts = 256;
uint64_t g_seen[kSeen];      // the frame's commands already looked at
unsigned g_seens = 0;
Part g_counted[kParts];      // how many parts each request has started in this frame
unsigned g_counts = 0;
Known g_known[kParts];
unsigned g_knowns = 0;

bool logging() {
    static const bool on = std::getenv("UCMR_SPLIT_HUD_LOG") != nullptr;
    return on;
}

float anchor(float middle, const float anchors[3], float size) {
    // a third of the layout each, with a band of a twentieth of the layout between two anchors
    const float band = size / 20, a = size / 3, b = size * 2 / 3;
    if (middle <= a - band / 2) return anchors[0];
    if (middle < a + band / 2) return anchors[0] + (anchors[1] - anchors[0]) * (middle - (a - band / 2)) / band;
    if (middle <= b - band / 2) return anchors[1];
    if (middle < b + band / 2) return anchors[1] + (anchors[2] - anchors[1]) * (middle - (b - band / 2)) / band;
    return anchors[2];
}

// rows of four floats to the same thing placed: x and y of what they give become anchor + k * (value - anchor)
void place_rows(float *rows, float kx, float ky, float x, float y) {
    for (unsigned row = 0; row < 4; row++) {
        rows[4 * row] *= kx;
        rows[4 * row + 1] *= ky;
    }
    rows[12] += x * (1 - kx);
    rows[13] += y * (1 - ky);
}

void text_values(unsigned char *image, const HudPlace *place) {
    if (!place) {
        if (!g_placed) return;
        g_placed = false;
        for (unsigned i = 0; i < kTexts; i++) std::memcpy(image + kText + kTextStride * i, g_own[i], 16);
        return;
    }
    if (!g_placed) {
        for (unsigned i = 0; i < kTexts; i++) std::memcpy(g_own[i], image + kText + kTextStride * i, 16);
        g_placed = true;
    }
    g_place = *place;
    const float kx = place->kx, ky = place->ky, x = place->x, y = place->y;
    for (unsigned i = 0; i < kTexts; i++) {
        const float *own = g_own[i];
        if (!(own[2] > 0) || !(own[3] > 0)) continue;
        const float set[4] = {own[0] - 2 * x * (1 - kx) / (kx * own[2]), own[1] + 2 * y * (1 - ky) / (ky * own[3]),
                              kx * own[2], ky * own[3]};
        std::memcpy(image + kText + kTextStride * i, set, 16);
    }
}

Known *known(const Part &part, int screen) {
    for (unsigned i = 0; i < g_knowns; i++)
        if (g_known[i].part.request == part.request && g_known[i].part.nth == part.nth && g_known[i].screen == screen)
            return &g_known[i];
    return nullptr;
}

}  // namespace

HudPlace split_hud_place(float across, float down) {
    HudPlace place;
    place.kx = kLines * 16 / 9 / kViewWidth;
    place.ky = kLines / kViewHeight;
    place.x = across / (kWidth / 2) - 1;
    place.y = 1 - down / (kHeight / 2);
    return place;
}

bool split_hud_place_of(float x0, float y0, float x1, float y1, HudPlace *place) {
    if (x1 - x0 > kWidth * 3 / 4 || y1 - y0 > kHeight * 3 / 4) return false;
    *place = split_hud_place(anchor((x0 + x1) / 2, kAcross, kWidth), anchor((y0 + y1) / 2, kDown, kHeight));
    return true;
}

void split_hud_command(unsigned char *command, const HudPlace &place) {
    uint32_t kind;
    std::memcpy(&kind, command + kKind, 4);
    const float across = (place.x + 1) * (kWidth / 2), down = (1 - place.y) * (kHeight / 2);
    float rows[16];
    if (kind == kPicture) {
        for (unsigned corner = 0; corner < 4; corner++) {
            float at[2];
            std::memcpy(at, command + kCorners + kCorner * corner, 8);
            at[0] = across + place.kx * (at[0] - across);
            at[1] = down + place.ky * (at[1] - down);
            std::memcpy(command + kCorners + kCorner * corner, at, 8);
        }
    } else if (kind == kPictures) {   // layout units
        std::memcpy(rows, command + kPicturesRows, sizeof rows);
        place_rows(rows, place.kx, place.ky, across, down);
        std::memcpy(command + kPicturesRows, rows, sizeof rows);
    } else if (kind == kTextA || kind == kTextB) {   // screen units
        std::memcpy(rows, command + kTextRows, sizeof rows);
        place_rows(rows, place.kx, place.ky, place.x, place.y);
        std::memcpy(command + kTextRows, rows, sizeof rows);
    }
}

namespace {

// The part being drawn ends: the commands queued since the last look are its own (none when no part is being
// drawn), get its placement, and say with its text where the part is, for the screen's next frame.
void end_part(unsigned char *image) {
    uint64_t ring;
    std::memcpy(&ring, image + kQueue, 8);
    unsigned char *fresh[512];
    unsigned count = 0;
    uint64_t at = ring;
    for (unsigned steps = 0; ring && steps < kSeen; steps++) {
        std::memcpy(&at, reinterpret_cast<unsigned char *>(at) + kNext, 8);
        if (!at || at == ring) break;
        unsigned slot = static_cast<unsigned>((at >> 4) * 2654435761u) % kSeen;
        while (g_seen[slot] && g_seen[slot] != at) slot = (slot + 1) % kSeen;
        if (g_seen[slot]) continue;
        if (g_seens + 1 >= kSeen / 2) break;
        g_seen[slot] = at;
        g_seens++;
        unsigned char *command = reinterpret_cast<unsigned char *>(at);
        uint32_t kind;
        std::memcpy(&kind, command + kKind, 4);
        if (kind == kDisplayOver) count = 0;   // what came after the display is not the part's
        else if (count < 512 && (kind == kPicture || kind == kPictures || kind == kTextA || kind == kTextB))
            fresh[count++] = command;
    }
    if (!g_part) return;
    g_part = false;
    Box box = g_box;
    for (unsigned i = 0; i < count; i++) {
        uint32_t kind;
        std::memcpy(&kind, fresh[i] + kKind, 4);
        float at[4];
        if (kind == kPicture) {
            for (unsigned corner = 0; corner < 4; corner++) {
                std::memcpy(at, fresh[i] + kCorners + kCorner * corner, 8);
                box.add(at[0], at[1]);
            }
        } else if (kind == kPictures) {
            std::memcpy(at, fresh[i] + kPicturesRows + 48, 8);
            box.add(at[0], at[1]);
        }
        if (g_placed) split_hud_command(fresh[i], g_place);
    }
    text_values(image, nullptr);
    Known *slot = known(g_now, g_screen);
    if (!slot && box.any() && g_knowns < kParts) slot = &g_known[g_knowns++];
    if (!slot) return;
    const bool was = slot->part.request == g_now.request && slot->placed;
    slot->part = g_now;
    slot->screen = g_screen;
    slot->placed = box.any() && split_hud_place_of(box.x0, box.y0, box.x1, box.y1, &slot->place);
    if (logging() && !was && box.any()) {
        std::printf("split hud: part %llx.%u screen %d: %u commands, box %.0f %.0f .. %.0f %.0f, %s\n",
                    static_cast<unsigned long long>(g_now.request), g_now.nth, g_screen, count, box.x0, box.y0,
                    box.x1, box.y1, slot->placed ? "placed" : "left");
        std::fflush(stdout);
    }
}

void begin_part(unsigned char *image, uint64_t request) {
    Part part{request, 0};
    unsigned i = 0;
    while (i < g_counts && g_counted[i].request != request) i++;
    if (i < g_counts) part.nth = ++g_counted[i].nth;
    else if (g_counts < kParts) g_counted[g_counts++] = part;
    g_part = true;
    g_now = part;
    g_box = Box{};
    if (const Known *found = known(part, g_screen); found && found->placed) text_values(image, &found->place);
}

__attribute__((sysv_abi)) void before_draw(const unsigned char *pass, uint64_t back) {
    if (g_screen < 0) return;
    end_part(g_image);
    if (!pass) begin_part(g_image, back - reinterpret_cast<uint64_t>(g_image));   // a request, not a draw
}

__attribute__((sysv_abi)) void before_text(const float *text) {
    if (g_part && text) g_box.add(text[0], text[1]);
}

// A function's start jumps to: the host's function (its arguments: what `arguments` moves into rdi and rsi), then
// the function's first instructions and the rest of it. rdi and rsi are kept.
bool hook_start(unsigned char *image, uint64_t size, uint64_t at, std::initializer_list<unsigned char> arguments,
                uint64_t host) {
    unsigned char *stub = stub_page_near(image, size);
    if (!stub) return false;
    unsigned n = 0;
    const auto put = [&](std::initializer_list<unsigned char> bytes) {
        for (unsigned char b : bytes) stub[n++] = b;
    };
    put({0x57, 0x56, 0x50});               // push rdi; push rsi; push rax (the stack is 16-aligned again)
    put(arguments);
    put({0x48, 0xb8});                     // mov rax,host
    std::memcpy(stub + n, &host, 8);
    n += 8;
    put({0xff, 0xd0});                     // call rax
    put({0x58, 0x5e, 0x5f});               // pop rax; pop rsi; pop rdi
    std::memcpy(stub + n, image + at, kMoved);
    n += kMoved;
    put({0x48, 0xb8});                     // mov rax,the rest
    const uint64_t rest = reinterpret_cast<uint64_t>(image + at + kMoved);
    std::memcpy(stub + n, &rest, 8);
    n += 8;
    put({0xff, 0xe0});                     // jmp rax
    return finish_stub(stub) && jump_to(image, at, kMoved, stub);
}

}  // namespace

void split_hud_frame(int screen) {
    if (g_image && g_screen >= 0) {
        end_part(g_image);
        text_values(g_image, nullptr);
    }
    g_part = false;
    g_screen = screen;
    if (g_seens) std::memset(g_seen, 0, sizeof g_seen);
    g_seens = 0;
    g_counts = 0;
}

void install_split_hud(unsigned char *image, uint64_t size) {
    if (find_unique(image, size, kDraw, sizeof kDraw) != kDrawAt ||
        find_unique(image, size, kWrite, sizeof kWrite) != kWriteAt) {
        bytes_differ("splitscreen: the heads-up display's parts in a view");
        return;
    }
    g_image = image;
    // the draw function's argument (rdi) and its caller's address ([rsp+0x18] after the three pushes)
    if (!hook_start(image, size, kDrawAt, {0x48, 0x8b, 0x74, 0x24, 0x18}, reinterpret_cast<uint64_t>(&before_draw)))
        return;
    // the text function's second argument (rsi): the text, its layout position first
    if (!hook_start(image, size, kWriteAt, {0x48, 0x89, 0xf7}, reinterpret_cast<uint64_t>(&before_text))) return;
    std::printf("Uncharted 3: splitscreen: each part of the heads-up display keeps its shape and place in a view "
                "(%#llx, %#llx)\n", static_cast<unsigned long long>(kDrawAt),
                static_cast<unsigned long long>(kWriteAt));
    std::fflush(stdout);
}

}  // namespace u3fix
