/* The Last of Us Remastered: the launcher's cheats, game speeds and debug mode.
 *
 * The game builds its makers' Dev Menu and Quick Menu at every start, but only opens them with a debug pad. Every row
 * of them has a name and points at the value it changes, so a setting is found by the row's name, in every version of
 * the game (pokes.cpp holds it, entries "@<menu>/<page>/.../<row>").
 *
 * Once per frame the game hands its menu manager to one function. That call goes through menu_frame here, which lists
 * the rows once and, while debug mode is on (the live switch "cheat_debug"), opens the menus from the ordinary buttons,
 * on the same combos as in Uncharted (debug_menus.cpp):
 *   L3 + Options          Dev Menu    (Xbox pad: left stick click + Start; keyboard: Left Shift + Esc)
 *   L3 + touchpad click   Quick Menu  (Xbox pad: left stick click + Back;  keyboard: Left Shift + Tab) */
#include "runtime_tlou_settings.h"
#include "runtime.h"
#include "pokes.h"
#include "u3fix/u3fix_hook.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <string_view>

namespace {

/* the parts of the game's objects that are used here */
constexpr size_t kLabel = 0x28, kNext = 0x38, kValue = 0x50; /* a row */
constexpr size_t kFirstRow = 0x98, kOpens = 0x98;            /* a page's first row; the page a row opens */
constexpr size_t kRootPage = 0x90, kQuickMenu = 0x28, kDevMenu = 0x30;
constexpr size_t kDebugMode = 0x2E81, kCombo = 0x768;        /* in the engine's settings; in its frame state */
constexpr unsigned char kComboQuick = 1, kComboDev = 2;

using MenuFrame = void(ABI *)(unsigned char *);
MenuFrame game_menu_frame;
unsigned char **engine;   /* its first pointer: the settings; engine[state_index]: the frame state */
unsigned state_index;
std::atomic<bool> listed;
unsigned char debug_mode; /* held by the live switch "cheat_debug" */
std::atomic<unsigned char> combo;
std::map<std::string, unsigned char *, std::less<>> rows;

template <class T> T field(const unsigned char *object, size_t at) {
    T value{};
    if (object) pokes::read_memory(reinterpret_cast<uintptr_t>(object) + at, &value, sizeof value);
    return value;
}
using Pointer = unsigned char *;

std::string text_of(const unsigned char *at) {
    char text[128] = {};
    for (size_t i = 0; at && i + 1 < sizeof text; ++i)
        if (!pokes::read_memory(reinterpret_cast<uintptr_t>(at) + i, text + i, 1) || !text[i]) break;
    return text;
}

void list_page(Pointer page, const std::string &path, int depth) {
    const Pointer page_kind = field<Pointer>(page, 0);
    int left = 4000;
    for (Pointer row = field<Pointer>(page, kFirstRow); row && left--; row = field<Pointer>(row, kNext)) {
        const std::string name = path + "/" + text_of(field<Pointer>(row, kLabel));
        if (!rows.emplace(name, row).second) continue;
        const Pointer opens = field<Pointer>(row, kOpens);
        if (depth < 12 && opens && field<Pointer>(opens, 0) == page_kind) list_page(opens, name, depth + 1);
    }
}

ABI void menu_frame(unsigned char *manager) {
    if (!listed.load(std::memory_order_relaxed)) {
        const Pointer quick = field<Pointer>(manager, kQuickMenu), dev = field<Pointer>(manager, kDevMenu);
        if (quick && dev) {
            list_page(field<Pointer>(quick, kRootPage), "Quick", 0);
            list_page(field<Pointer>(dev, kRootPage), "Dev", 0);
            std::printf("The Last of Us: %zu rows in its debug menus\n", rows.size());
            listed.store(true, std::memory_order_release);
        }
    }
    const unsigned char wanted = combo.exchange(0);
    unsigned char *const settings = engine[0], *const state = engine[state_index];
    static bool was_on;
    static unsigned char games_own;
    const bool on = debug_mode;
    if (settings && on != was_on) {
        if (on) games_own = settings[kDebugMode];
        settings[kDebugMode] = on ? 1 : games_own;
        was_on = on;
    }
    if (!wanted || !settings || !state || !on) return game_menu_frame(manager);
    const unsigned char before = state[kCombo];
    state[kCombo] = before | wanted;
    game_menu_frame(manager);
    state[kCombo] = before;
}

unsigned char *target(unsigned char *at) { /* of a displacement in the code */
    int32_t distance;
    std::memcpy(&distance, at, 4);
    return at + 4 + distance;
}

const char *hook_menu(unsigned char *image, uint64_t size) {
    /* the function: ... test byte [state+769h],10h; je; cmp byte [settings+2E81h],0; je; xor byte [settings+2E85h],1 */
    constexpr std::string_view kTest("\x69\x07\0\0\x10\x74", 6), kFlip("\x85\x2E\0\0\x01", 5);
    constexpr std::string_view kStart("\x55\x48\x89\xE5\x41\x57\x41\x56", 8);
    const std::string_view code(reinterpret_cast<const char *>(image), size);
    size_t test = std::string_view::npos;
    for (size_t at = 0; (at = code.find(kTest, at)) != code.npos; ++at)
        if (code.substr(at, 0x20).find(kFlip) != code.npos) {
            if (test != code.npos) return "found twice";
            test = at;
        }
    if (test == code.npos || test < 0x60) return "not found";
    const size_t begin = code.rfind(kStart, test);
    if (begin == code.npos || test - begin > 0x60) return "its start was not found";
    /* the first address it takes is the engine's; mov register,[register+8*n] reads the frame state */
    engine = nullptr;
    state_index = 0;
    for (size_t at = begin; at < test && !state_index; ++at) {
        const auto *b = image + at;
        if (!engine && b[0] == 0x48 && b[1] == 0x8D && (b[2] & 0xC7) == 5) engine = reinterpret_cast<unsigned char **>(target(image + at + 3)), at += 6;
        else if (engine && (b[0] & 0xFB) == 0x48 && b[1] == 0x8B && (b[2] & 0xC0) == 0x40 && (b[3] == 0x10 || b[3] == 0x18)) state_index = b[3] / 8;
    }
    if (!engine || !state_index) return "the engine's state was not found";
    unsigned char *call = nullptr;
    for (size_t at = 0; at + 5 <= size; ++at)
        if (image[at] == 0xE8 && target(image + at + 1) == image + begin) {
            if (call) return "called twice";
            call = image + at;
        }
    if (!call) return "its call was not found";
    unsigned char *const stub = u3fix::stub_page_near(image, size);
    if (!stub) return "no room";
    const auto ours = reinterpret_cast<uint64_t>(&menu_frame);
    std::memcpy(stub, "\x48\xB8", 2); /* mov rax,menu_frame; jmp rax */
    std::memcpy(stub + 2, &ours, 8);
    std::memcpy(stub + 10, "\xFF\xE0", 2);
    if (!u3fix::finish_stub(stub)) return "no room";
    game_menu_frame = reinterpret_cast<MenuFrame>(image + begin);
    const auto distance = static_cast<int32_t>(stub - (call + 5));
    std::memcpy(call + 1, &distance, 4);
    return nullptr;
}

/* Version 1.11 also runs on a PS4 Pro, so it can render at nine sizes, listed in a table of widths and one of heights;
 * a PS4 gets the eighth, 1920x1080. That one becomes the player's size, and the game lays out its memory as on a Pro
 * (5120 MB instead of 4608 MB), which has room for it. */
const char *render_size(unsigned char *image, uint64_t size, uint32_t width, uint32_t height) {
    /* dec esi; cmp esi,7; ja; movsxd rcx,esi; lea rax,[widths]; lea rdx,[heights] */
    constexpr std::string_view kTables("\xFF\xCE\x83\xFE\x07\x77\x19\x48\x63\xCE\x48\x8D\x05", 13);
    /* test r15d,r15d (a Pro?); je; mov rdi,[the Pro's layout] */
    constexpr std::string_view kLayout("\x45\x85\xFF\x74\x29\x48\x8B\xBD", 8);
    const std::string_view code(reinterpret_cast<const char *>(image), size);
    const size_t tables = code.find(kTables), layout = code.find(kLayout);
    if (tables == code.npos || layout == code.npos) return "needs update 1.11";
    if (code.find(kTables, tables + 1) != code.npos || code.find(kLayout, layout + 1) != code.npos) return "found twice";
    unsigned char *const widths = target(image + tables + 13), *const heights = target(image + tables + 20);
    constexpr uint32_t kFullHd[2] = {1920, 1080};
    if (widths < image || heights < image || widths + 32 > image + size || heights + 32 > image + size ||
        std::memcmp(widths + 28, &kFullHd[0], 4) || std::memcmp(heights + 28, &kFullHd[1], 4)) return "another table";
    std::memcpy(widths + 28, &width, 4);
    std::memcpy(heights + 28, &height, 4);
    image[layout + 3] = image[layout + 4] = 0x90;
    runtime_direct_size_told(5120);
    return nullptr;
}

/* A picture wider than 16:9. The game keeps the horizontal field of view of 16:9 and cuts off the top and bottom. All
 * its cameras are set by two functions, which keep the zoom (1 / tan(half the horizontal field of view)) and the aspect
 * (height / width): the zoom times min(1, aspect * 16/9) keeps the vertical view of 16:9 and adds picture at the sides.
 * Square and 16:9 cameras stay as they are. */
const char *wider_view(unsigned char *image, uint64_t size) {
    /* by angle: vmovss [rbx+244h],xmm0 (zoom); vmovss xmm0,[rbp-24h] (aspect); vmovss [rbx+240h],xmm0 */
    constexpr std::string_view kByAngle("\xC5\xFA\x11\x83\x44\x02\0\0\xC5\xFA\x10\x45\xDC\xC5\xFA\x11\x83\x40\x02\0\0", 21);
    /* by zoom (xmm2, aspect in xmm3): vmovss [rdi+248h],xmm0; [rdi+24Ch],xmm1; [rdi+244h],xmm2; [rdi+240h],xmm3 */
    constexpr std::string_view kByZoom("\xC5\xFA\x11\x87\x48\x02\0\0\xC5\xFA\x11\x8F\x4C\x02\0\0"
                                       "\xC5\xFA\x11\x97\x44\x02\0\0\xC5\xFA\x11\x9F\x40\x02\0\0", 32);
    const auto place = [&](std::string_view bytes) {
        return u3fix::find_unique(image, size, reinterpret_cast<const unsigned char *>(bytes.data()), bytes.size());
    };
    const uint64_t angle = place(kByAngle), zoom = place(kByZoom);
    if (angle == u3fix::kNotFound || zoom == u3fix::kNotFound) return "the cameras were not found";
    unsigned char *const stub = u3fix::stub_page_near(image, size);
    if (!stub) return "no room";
    constexpr float kNumbers[2] = {16.0f / 9.0f, 1.0f};
    std::memcpy(stub, kNumbers, sizeof kNumbers);
    size_t at = sizeof kNumbers;
    const auto put = [&](std::string_view bytes) { std::memcpy(stub + at, bytes.data(), bytes.size()), at += bytes.size(); };
    const auto distance = [&](const unsigned char *to) {
        const auto value = static_cast<int32_t>(to - (stub + at + 4));
        put({reinterpret_cast<const char *>(&value), 4});
    };
    unsigned char *const by_angle = stub + at;
    put({"\xC5\xFA\x10\x4D\xDC", 5});                     /* vmovss xmm1,[rbp-24h] */
    put({"\xC5\xF2\x59\x0D", 4}), distance(stub);         /* vmulss xmm1,xmm1,[16/9] */
    put({"\xC5\xF2\x5D\x0D", 4}), distance(stub + 4);     /* vminss xmm1,xmm1,[1] */
    put({"\xC5\xFA\x59\xC1", 4});                         /* vmulss xmm0,xmm0,xmm1 */
    put(kByAngle.substr(0, 13));
    put({"\xE9", 1}), distance(image + angle + 13);
    unsigned char *const by_zoom = stub + at;
    put({"\xC5\xE2\x59\x25", 4}), distance(stub);         /* vmulss xmm4,xmm3,[16/9] */
    put({"\xC5\xDA\x5D\x25", 4}), distance(stub + 4);     /* vminss xmm4,xmm4,[1] */
    put({"\xC5\xEA\x59\xD4", 4});                         /* vmulss xmm2,xmm2,xmm4 */
    put(kByZoom.substr(0, 8));
    put({"\xE9", 1}), distance(image + zoom + 8);
    if (!u3fix::finish_stub(stub)) return "no room";
    return u3fix::jump_to(image, angle, 13, by_angle) && u3fix::jump_to(image, zoom, 8, by_zoom) ? nullptr : "no room";
}

/* The camera's shakes are animations added to it. "Disable Camera Additives", a switch of the makers, leaves them out;
 * the game keeps it in the byte before the one of "Allow Manual Camera Shake", which the code names next to that text. */
unsigned char *no_shake;
unsigned char *find_no_shake(unsigned char *image, uint64_t size) {
    constexpr std::string_view kText("\0Allow Manual Camera Shake\0", 27), kTakesText("\x48\x8D\x35", 3), kTakesValue("\x48\x8D\x0D", 3);
    const std::string_view code(reinterpret_cast<const char *>(image), size);
    const size_t text = code.find(kText);
    if (text == code.npos) return nullptr;
    for (size_t at = 0x20; (at = code.find(kTakesText, at)) != code.npos && at + 0x20 < size; ++at) {
        if (target(image + at + 3) != image + text + 1) continue;
        const size_t value = code.substr(at - 0x10, 0x20).find(kTakesValue);
        if (value == code.npos) return nullptr;
        unsigned char *const found = target(image + at - 0x10 + value + 3) - 1;
        return found > image && found < image + size ? found : nullptr;
    }
    return nullptr;
}

uintptr_t row_value(const std::string &name) {
    if (name == "debug mode") return reinterpret_cast<uintptr_t>(&debug_mode);
    if (name == "no camera shake") return reinterpret_cast<uintptr_t>(no_shake);
    if (!listed.load(std::memory_order_acquire)) return 0;
    /* values without a row, found from a row's value in the same render settings */
    constexpr std::string_view kNeighbour("Dev/Rendering.../Optimization.../Using Hires Shadow Info From Render Settings");
    const ptrdiff_t beside = name == "depth of field" ? 0x171
                             : name == "motion blur"  ? 0x16D
                             : name == "full resolution textures" ? (state_index == 3 ? 0x758 : 0x750) /* 1.11 : 1.00 */
                                                                  : 0;
    const auto row = beside ? rows.find(kNeighbour) : rows.find(name);
    const uintptr_t value = row == rows.end() ? 0 : reinterpret_cast<uintptr_t>(field<Pointer>(row->second, kValue));
    return value && beside ? value - 0x177 + beside : value;
}

}  // namespace

extern "C" uint32_t runtime_tlou_menu_buttons(uint32_t buttons) {
    constexpr uint32_t kL3 = 2, kOptions = 8, kTouchpad = 0x100000;
    static uint32_t held;
    if (!debug_mode || !(buttons & kL3)) {
        held &= buttons; /* a button that opened a menu stays hidden until it is released */
        return buttons & ~held;
    }
    const uint32_t both = buttons & (kOptions | kTouchpad), pressed = both & ~held;
    if (pressed & kOptions) combo.fetch_or(kComboDev);
    if (pressed & kTouchpad) combo.fetch_or(kComboQuick);
    held = both;
    return buttons & ~held;
}

void runtime_tlou_settings_install(unsigned char *image, uint64_t size) {
    const char *why = hook_menu(image, size);
    no_shake = find_no_shake(image, size);
    if (!why) pokes::row_value = row_value;
    std::printf("The Last of Us: cheats, game speeds and debug menus: %s\n", why ? why : "ready");
    unsigned width = 0, height = 0;
    const char *wanted = std::getenv("UNCHARTED_TLOU_SIZE");
    if (wanted && std::sscanf(wanted, "%ux%u", &width, &height) == 2 && !(width == 1920 && height == 1080)) {
        why = render_size(image, size, width, height);
        std::printf("The Last of Us: rendering at %ux%u: %s\n", width, height, why ? why : "on");
        if (!why && width * 9 > height * 16) {
            why = wider_view(image, size);
            std::printf("The Last of Us: more picture at the sides: %s\n", why ? why : "on");
        }
    }
}
