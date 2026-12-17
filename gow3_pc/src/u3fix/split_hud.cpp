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
// lists of pictures with a transform) or, for most text, letter by letter into the fonts' vertex buffers, in screen
// units. So here each request starts a part, and when the next request, a draw or the end of the display comes, the
// commands and the letters the part added get PS3's placement, all of them the same one, found from this frame
// alone, so a part that appears, or whose contents change, is right in its first frame. The anchor is the part's own
// where it is known (kAnchors), else taken from where its pictures and letters are: near an edge that edge's anchor,
// in the middle the middle's, between them in proportion, so a part that slides in does not jump. A part that covers
// most of the layout (a fade, a full-screen overlay) is left as it is. Outside splitscreen nothing is looked at or
// changed. Found by its bytes.
//
// The game's render threads draw through the same functions while the display is built. Only the thread that builds
// the frame starts, ends or fills a part: a render thread's draw used to end the part it fell into, and what the part
// drew after that was not placed, about one frame in twelve (the display's flicker, 16 Dec 2026).
#include "u3fix.h"
#include "u3fix_hook.h"

#include <cstdio>
#include <cstring>
#include <thread>

namespace u3fix {

namespace {

// the game's "draw the queued 2D" function: push rbp; mov rbp,rsp; push r15; push r14; push r13; push r12; push rbx;
// sub rsp,0x28; ..
constexpr unsigned char kDraw[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                   0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x28, 0x48, 0x89, 0x7d,
                                   0xc0, 0x48, 0x8d, 0x05, 0x3c, 0xb9, 0x7c, 0x00};
constexpr uint64_t kDrawAt = 0xf1b7d0;
// the game's "add a letter to a font's vertex buffer": ... push rbx; push rax; mov r12,rdx; mov r14,rdi;
// mov rbx,[rsi+0x20]
constexpr unsigned char kLetter[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54,
                                     0x53, 0x50, 0x49, 0x89, 0xd4, 0x49, 0x89, 0xfe, 0x48, 0x8b, 0x5e, 0x20};
constexpr uint64_t kLetterAt = 0xf16230;
constexpr unsigned kMoved = 6;   // push rbp; mov rbp,rsp; push r15: the instructions a jump replaces
// a font's buffer names its vertices at +0x20, and those their start at +0x10 and where the next one goes at +0x18; a
// vertex is 0x24 bytes, its screen position (x and y, -1 .. 1) first
constexpr uint64_t kVertices = 0x20, kFirstVertex = 0x10, kNextVertex = 0x18, kVertex = 0x24;
// the frame's queued 2D: a ring of commands; this address names the one queued last, a command has the one queued
// before it at +8 and its kind at +0x10
constexpr uint64_t kQueue = 0x18c8778, kBefore = 8, kKind = 0x10;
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

// The parts whose place cannot be told from what they draw, by the request that starts them (where it returns to).
// One that follows something in the scene is its own anchor; the others stay where they are whatever they show.
struct Anchor {
    uint64_t request;
    bool own;
    float across, down;
};
constexpr Anchor kAnchors[] = {
    {0xc233dc, false, kWidth / 2, kHeight / 3},    // messages in the upper middle
    {0xc3ccff, false, kAcross[0], kDown[0]},       // below the weapon
    {0xc430c1, false, kAcross[0], kDown[0]},       // the weapon
    {0xc45121, false, kAcross[1], kDown[1]},       // the middle of the view
    {0xc47911, false, kAcross[1], kDown[1]},       // ... and what is laid out around it
    {0xc29600, true, 0, 0},                        // a marker in the scene
    {0xc2fd5a, true, 0, 0},                        // a player's name
    {0xc443d2, true, 0, 0},                        // an arrow to something outside the view
};

struct Box {
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    void add(float x, float y) {
        if (!(x > -1e6f && x < 1e6f && y > -1e6f && y < 1e6f)) return;
        x0 = x < x0 ? x : x0, x1 = x > x1 ? x : x1, y0 = y < y0 ? y : y0, y1 = y > y1 ? y : y1;
    }
    bool any() const { return x1 >= x0; }
};

// letters a part added to one font's buffer: from here to where that buffer's next vertex goes
struct Letters {
    unsigned char *vertices, *first;
};

unsigned char *g_image = nullptr;
int g_screen = -1;           // the screen of the frame being built (-1: one full view)
std::thread::id g_builder;   // the thread that builds it; the game's render threads draw through the same functions
bool g_part = false;         // a part is being drawn
uint64_t g_request = 0;      // ... the one this request started
const unsigned char *g_before = nullptr;   // ... after this command was queued
constexpr unsigned kBuffers = 16;
Letters g_letters[kBuffers]; // ... and its letters
unsigned g_buffers = 0;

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

unsigned char *next_vertex(const unsigned char *vertices) {
    unsigned char *next;
    std::memcpy(&next, vertices + kNextVertex, 8);
    return next;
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

bool split_hud_place_of(uint64_t request, float x0, float y0, float x1, float y1, HudPlace *place) {
    for (const Anchor &known : kAnchors) {
        if (known.request != request) continue;
        *place = known.own ? split_hud_place((x0 + x1) / 2, (y0 + y1) / 2) : split_hud_place(known.across, known.down);
        return true;
    }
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

void split_hud_letters(unsigned char *first, const unsigned char *end, const HudPlace &place) {
    for (unsigned char *vertex = first; vertex + kVertex <= end; vertex += kVertex) {
        float at[2];
        std::memcpy(at, vertex, 8);
        at[0] = place.x + place.kx * (at[0] - place.x);
        at[1] = place.y + place.ky * (at[1] - place.y);
        std::memcpy(vertex, at, 8);
    }
}

namespace {

unsigned char *last_queued(const unsigned char *image) {
    unsigned char *command;
    std::memcpy(&command, image + kQueue, 8);
    return command;
}

// The part being drawn ends: the commands queued since it started are its own; they and its letters say where the
// part is and get its placement.
void end_part(unsigned char *image) {
    if (!g_part) return;
    g_part = false;
    unsigned char *fresh[512];
    unsigned count = 0;
    unsigned char *const last = last_queued(image);
    for (unsigned char *command = last; command && command != g_before;) {
        uint32_t kind;
        std::memcpy(&kind, command + kKind, 4);
        if (kind == kDisplayOver) count = 0;   // what came after the display is not the part's
        else if (count < 512 && (kind == kPicture || kind == kPictures || kind == kTextA || kind == kTextB))
            fresh[count++] = command;
        std::memcpy(&command, command + kBefore, 8);
        if (command == last) break;
    }
    Box box;
    for (unsigned i = 0; i < g_buffers; i++) {
        unsigned char *start;
        std::memcpy(&start, g_letters[i].vertices + kFirstVertex, 8);
        const unsigned char *end = next_vertex(g_letters[i].vertices);
        if (g_letters[i].first < start || g_letters[i].first > end) {   // the buffer was started anew
            g_letters[i] = g_letters[--g_buffers];
            i--;
            continue;
        }
        for (const unsigned char *vertex = g_letters[i].first; vertex + kVertex <= end; vertex += kVertex) {
            float at[2];
            std::memcpy(at, vertex, 8);
            box.add((at[0] + 1) * (kWidth / 2), (1 - at[1]) * (kHeight / 2));
        }
    }
    Box lists;   // a list's own position says little about where its pictures are: only for a part of nothing else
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
            if (at[0] != 0 || at[1] != 0) lists.add(at[0], at[1]);
        }
    }
    if (!box.any()) box = lists;
    HudPlace place;
    if (!box.any() || !split_hud_place_of(g_request, box.x0, box.y0, box.x1, box.y1, &place)) return;
    for (unsigned i = 0; i < count; i++) split_hud_command(fresh[i], place);
    for (unsigned i = 0; i < g_buffers; i++)
        split_hud_letters(g_letters[i].first, next_vertex(g_letters[i].vertices), place);
}

}  // namespace

void split_hud_draw(unsigned char *image, const unsigned char *pass, uint64_t request) {
    if (g_screen < 0 || std::this_thread::get_id() != g_builder) return;
    g_image = image;
    end_part(image);
    if (pass) return;   // a draw, not a request
    g_part = true;
    g_request = request;
    g_before = last_queued(image);
    g_buffers = 0;
}

void split_hud_letter(const unsigned char *font) {
    if (g_screen < 0 || std::this_thread::get_id() != g_builder || !g_part) return;
    unsigned char *vertices;
    std::memcpy(&vertices, font + kVertices, 8);
    if (!vertices) return;
    for (unsigned i = 0; i < g_buffers; i++)
        if (g_letters[i].vertices == vertices) return;
    if (unsigned char *next = next_vertex(vertices); next && g_buffers < kBuffers) g_letters[g_buffers++] = {vertices, next};
}

namespace {

__attribute__((sysv_abi)) void before_draw(const unsigned char *pass, uint64_t back) {
    split_hud_draw(g_image, pass, back - reinterpret_cast<uint64_t>(g_image));
}

__attribute__((sysv_abi)) void before_letter(const unsigned char *font) { split_hud_letter(font); }

// A function's start jumps to: the host's function (its arguments: what `arguments` moves into rdi and rsi), then
// the function's first instructions and the rest of it. The function's own arguments (three at most) are kept.
bool hook_start(unsigned char *image, uint64_t size, uint64_t at, std::initializer_list<unsigned char> arguments,
                uint64_t host) {
    unsigned char *stub = stub_page_near(image, size);
    if (!stub) return false;
    unsigned n = 0;
    const auto put = [&](std::initializer_list<unsigned char> bytes) {
        for (unsigned char b : bytes) stub[n++] = b;
    };
    put({0x57, 0x56, 0x52, 0x51, 0x50});   // push rdi; rsi; rdx; rcx; rax (the stack is 16-aligned again)
    put(arguments);
    put({0x48, 0xb8});                     // mov rax,host
    std::memcpy(stub + n, &host, 8);
    n += 8;
    put({0xff, 0xd0});                     // call rax
    put({0x58, 0x59, 0x5a, 0x5e, 0x5f});   // pop rax; rcx; rdx; rsi; rdi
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
    if (g_image && g_screen >= 0) end_part(g_image);
    g_part = false;
    g_screen = screen;
    g_builder = std::this_thread::get_id();
}

void install_split_hud(unsigned char *image, uint64_t size) {
    if (find_unique(image, size, kDraw, sizeof kDraw) != kDrawAt ||
        find_unique(image, size, kLetter, sizeof kLetter) != kLetterAt) {
        bytes_differ("splitscreen: the heads-up display's parts in a view");
        return;
    }
    g_image = image;
    // the draw function's argument (rdi) and its caller's address ([rsp+0x28] after the five pushes)
    if (!hook_start(image, size, kDrawAt, {0x48, 0x8b, 0x74, 0x24, 0x28}, reinterpret_cast<uint64_t>(&before_draw)))
        return;
    // the letter function's second argument (rsi): the font's buffer
    if (!hook_start(image, size, kLetterAt, {0x48, 0x89, 0xf7}, reinterpret_cast<uint64_t>(&before_letter))) return;
    std::printf("Uncharted 3: splitscreen: each part of the heads-up display keeps its shape and place in a view "
                "(%#llx, %#llx)\n", static_cast<unsigned long long>(kDrawAt),
                static_cast<unsigned long long>(kLetterAt));
    std::fflush(stdout);
}

}  // namespace u3fix
