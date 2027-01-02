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
#include "runtime_tlou_unlocks.h"
#include "pokes.h"
#include "u3fix/u3fix_hook.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <map>
#include <new>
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
unsigned char everything; /* and by "cheat_everything": runtime_tlou_unlocks.cpp */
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

/* ---- pages that are built when they are opened, and rows of our own ----
 * Some pages list the game's weapons, upgrades and the like, so they are built when they are opened, with memory from a
 * heap called "Dev Mem". The game makes that heap but only gives it memory on the makers' consoles; without it, opening
 * such a page ended the game. It gets its memory here, through the game's own set-up of a heap. */
constexpr size_t kHeapMemory = 0xC0, kHeapSize = 32u << 20;
constexpr size_t kRowSize = 0xA0, kAction = 0x90;
constexpr int kPressed = 4; /* what an action is called with when its row is pressed */
using SetUpHeap = void(ABI *)(unsigned char *heap, void *memory, uint64_t size);
using Action = bool(ABI *)(unsigned char *row, int event);
using MakeRow = void(ABI *)(unsigned char *row, const char *label, Action action, void *value, int hidden);
using AddRow = void(ABI *)(unsigned char *page, unsigned char *row);
unsigned char *dev_heap;
SetUpHeap set_up_heap;
MakeRow make_row;
AddRow add_row;
using AddPage = void(ABI *)(unsigned char *page);
AddPage add_bonuses;
using UseHeap = void(ABI *)(const int *number, const char *who, int, const char *);
using UseHeapBefore = void(ABI *)();
UseHeap use_heap; /* for what the game allocates, until use_heap_before */
UseHeapBefore use_heap_before;
using Allocate = unsigned char *(ABI *)(uint64_t size);
Allocate allocate;
constexpr int kMenuHeap = 0x13; /* the number of the heap the game makes these menus with */

unsigned char *target(unsigned char *at) { /* of a displacement in the code */
    int32_t distance;
    std::memcpy(&distance, at, 4);
    return at + 4 + distance;
}

/* lea register,[the text]: the one place in the code that takes this text, past the instruction */
unsigned char *takes_text(unsigned char *image, uint64_t size, std::string_view text) {
    const std::string_view code(reinterpret_cast<const char *>(image), size);
    for (size_t at = 0; (at = code.find("\x48\x8D\x35", at)) != code.npos; ++at) {
        if (at + 7 > size) break;
        const unsigned char *const to = target(image + at + 3);
        if (to > image && to + text.size() < image + size && !to[-1] && !to[text.size()] && !std::memcmp(to, text.data(), text.size()))
            return image + at + 7;
    }
    return nullptr;
}

const char *find_menu_parts(unsigned char *image, uint64_t size) {
    /* lea rbx,[the heap]; lea rsi,["Dev Mem"] */
    unsigned char *const named = takes_text(image, size, "Dev Mem");
    if (!named || std::memcmp(named - 14, "\x48\x8D\x1D", 3)) return "the heap was not found";
    /* the set-up: push rbp ... mov [rbx+0C0h],memory; mov [rbx+0C8h],size; test memory,memory */
    constexpr std::string_view kStart("\x55\x48\x89\xE5\x41\x57\x41\x56", 8);
    constexpr std::string_view kKeeps("\x4C\x89\xBB\xC0\0\0\0\x4C\x89\xB3\xC8\0\0\0\x4D\x85\xFF", 17);
    const std::string_view code(reinterpret_cast<const char *>(image), size);
    const size_t keeps = code.find(kKeeps);
    if (keeps == code.npos || code.find(kKeeps, keeps + 1) != code.npos) return "the heap's set-up was not found";
    const size_t start = code.rfind(kStart, keeps);
    if (start == code.npos || keeps - start > 0x20) return "the heap's set-up has another start";
    /* the calls in a stretch of code that makes a row or a page, in order */
    const auto calls_after = [&](unsigned char *at, std::initializer_list<unsigned char **> calls) {
        for (unsigned char **const call : calls) {
            const unsigned char *const end = at + 32;
            while (at < end && *at != 0xE8) ++at;
            if (at == end) return false;
            *call = target(at + 1);
            at += 5;
        }
        return true;
    };
    unsigned char *action_row, *add, *page_row, *heap_before;
    unsigned char *const medals = takes_text(image, size, "Give all Medals"), *const net = takes_text(image, size, "Net...");
    if (!medals || !net || !calls_after(medals, {&action_row, &add}) || !calls_after(net, {&page_row, &add, &heap_before}))
        return "the makers of rows were not found";
    /* mov dword [the heap's number],13h; ... call use_heap; mov edi,the size of a page; call; ...; lea rsi,["Net Menu"] */
    unsigned char *const net_page = takes_text(image, size, "Net Menu");
    const size_t takes = net_page ? code.rfind(std::string_view("\xBF\xB0\0\0\0\xE8", 6), net_page - image) : code.npos;
    if (takes == code.npos || net_page - image - takes > 0x20 || image[takes - 5] != 0xE8) return "the menus' heap was not found";
    /* "Bonuses" (money, medals, treasures, outfits and more): the game can still make this page, nothing asks for it */
    const unsigned char *const bonuses = takes_text(image, size, "Bonuses");
    const size_t begin = bonuses ? code.rfind(kStart, bonuses - image) : code.npos;
    if (begin == code.npos || bonuses - image - begin > 0x40) return "the bonuses were not found";
    add_bonuses = reinterpret_cast<AddPage>(image + begin);
    dev_heap = target(named - 11);
    set_up_heap = reinterpret_cast<SetUpHeap>(image + start);
    make_row = reinterpret_cast<MakeRow>(action_row);
    add_row = reinterpret_cast<AddRow>(add);
    use_heap = reinterpret_cast<UseHeap>(target(image + takes - 4));
    allocate = reinterpret_cast<Allocate>(target(image + takes + 6));
    use_heap_before = reinterpret_cast<UseHeapBefore>(heap_before);
    return nullptr;
}

using tlou_unlocks::WeaponData;
WeaponData weapon_data; /* looks up a weapon's data */

/* The action that gives a weapon first loads what the weapon needs. One of those names is empty in the game sold in
 * shops, and it gave up because nothing was loaded under it; the empty name is left out here. */
const char *repair_giving(unsigned char *image, uint64_t size) {
    unsigned char *at = takes_text(image, size, "Give Player Weapon"), *action = nullptr;
    for (const unsigned char *const end = at + 0x80; at && at < end && !action; ++at) /* lea r13,[the action] */
        if (!std::memcmp(at, "\x4C\x8D\x2D", 3) && !std::memcmp(target(at + 3), "\x55\x48\x89\xE5", 4)) action = target(at + 3);
    if (!action) return "the action was not found";
    const auto within = [&](const unsigned char *to) { return to >= image && to < image + size; };
    const auto next = [&](unsigned char *from, std::string_view bytes) -> unsigned char * {
        const size_t found = std::string_view(reinterpret_cast<const char *>(from), 0x28).find(bytes);
        return found == std::string_view::npos ? nullptr : from + found;
    };
    unsigned char *load = nullptr, *check = nullptr, *look_up = nullptr;
    for (unsigned char *b = action; b < action + 0x200; ++b) {
        if (!look_up && !std::memcmp(b, "\x44\x89\xF7\xE8", 4)) look_up = b + 4; /* mov edi,r14d (the weapon); call */
        if (std::memcmp(b, "\x48\x8D", 2) || (b[2] != 0x35 && b[2] != 0x3D) || !within(target(b + 3)) || *target(b + 3)) continue;
        if (b[2] == 0x35 && !load) load = next(b + 7, "\xE8");                         /* lea rsi,[""]; ... call load */
        if (b[2] == 0x3D && !check) check = next(b + 7, std::string_view("\x84\xC0\x0F\x84", 4)); /* lea rdi,[""]; ... is it loaded? */
    }
    if (!load || !check || !look_up) return "its parts were not found";
    std::memset(load, 0x90, 5);
    std::memset(check + 2, 0x90, 6);
    weapon_data = reinterpret_cast<WeaponData>(target(look_up));
    return nullptr;
}

ABI bool unlock_trophies(unsigned char *, int event) {
    if (event == kPressed) runtime_trophies_unlock_all();
    return true;
}

void complete_menus(Pointer quick_page) {
    if (!dev_heap) return;
    if (!field<Pointer>(dev_heap, kHeapMemory))
        set_up_heap(dev_heap, ::operator new(kHeapSize, std::align_val_t{4096}), kHeapSize);
    use_heap(&kMenuHeap, "", 0, "");
    add_bonuses(quick_page);
    static unsigned char own_rows[1][kRowSize];
    make_row(own_rows[0], "Unlock All Trophies", unlock_trophies, nullptr, 0);
    add_row(quick_page, own_rows[0]);
    use_heap_before();
}

/* The rows of weapons have no label: the game sold in shops has no names for them. Each weapon's data still says which
 * model it uses, so that is its name here. */
constexpr size_t kModel = 0x20, kHeldLike = 0x98; /* texts in a weapon's data */
constexpr int kDevHeap = 8;                       /* the number of "Dev Mem" */
std::map<uint32_t, std::string> weapon_names;
Action games_upgrades, games_weapon;

/* The game frees a row's or page's label with it, so each one gets its own copy in the game's memory. */
void set_label(Pointer of, const std::string &text) {
    unsigned char *const label = allocate(text.size() + 1);
    if (!label) return;
    std::memcpy(label, text.c_str(), text.size() + 1);
    std::memcpy(of + kLabel, &label, sizeof label);
}

void label_weapons(Pointer page, const int *heap) {
    use_heap(heap, "", 0, "");
    for (Pointer row = field<Pointer>(page, kFirstRow); row; row = field<Pointer>(row, kNext)) {
        const auto name = weapon_names.find(field<uint32_t>(row, kValue));
        if (name == weapon_names.end() || !text_of(field<Pointer>(row, kLabel)).empty()) continue;
        set_label(row, name->second);
        if (const Pointer opens = field<Pointer>(row, kOpens); opens && field<Pointer>(opens, 0) == field<Pointer>(page, 0))
            set_label(opens, name->second);
    }
    use_heap_before();
}

void name_weapons() { /* once a game is loaded: its data is not there before */
    const auto give = rows.find("Quick/Give Player Weapon...");
    if (!weapon_data || !weapon_names.empty() || give == rows.end()) return;
    const Pointer page = field<Pointer>(give->second, kOpens);
    std::map<std::string, int> used;
    for (Pointer row = field<Pointer>(page, kFirstRow); row; row = field<Pointer>(row, kNext)) {
        const auto id = field<uint32_t>(row, kValue);
        if (!id || !text_of(field<Pointer>(row, kLabel)).empty()) continue; /* dividers have no weapon */
        const Pointer weapon = weapon_data(id);
        if (!weapon) continue;
        std::string name = text_of(field<Pointer>(weapon, kModel));
        if (name.empty() || name == "none" || name == "NO_ART_GROUP") name = text_of(field<Pointer>(weapon, kHeldLike));
        if (const int n = ++used[name]; n > 1) name += " " + std::to_string(n);
        weapon_names.emplace(id, std::move(name));
    }
    label_weapons(page, &kMenuHeap);
    std::printf("The Last of Us: %zu weapons named in the debug menus\n", weapon_names.size());
}

ABI bool no_action(unsigned char *, int) { return true; }

/* for the pages the game builds and frees itself, so their rows are in its memory too */
void add_game_row(Pointer page, const char *label, Action action, void *value) {
    use_heap(&kDevHeap, "", 0, "");
    if (unsigned char *const row = allocate(kRowSize)) {
        make_row(row, label, action, value, 0);
        add_row(page, row);
    }
    use_heap_before();
}

/* an upgrade's row: a click starts to edit it, left and right change its level. Its action gets the new level. */
constexpr size_t kSetLevel = 0x98, kLevel = 0xA0, kHighest = 0xAC;
using SetLevel = int(ABI *)(unsigned char *row, int event, int level);

ABI bool highest_levels(unsigned char *own, int event) {
    if (event != kPressed) return true;
    for (Pointer row = field<Pointer>(field<Pointer>(own, kValue), kFirstRow); row; row = field<Pointer>(row, kNext)) {
        const auto set_level = field<SetLevel>(row, kSetLevel);
        if (row == own || !set_level) continue;
        const int level = set_level(row, kPressed, field<int>(row, kHighest));
        std::memcpy(row + kLevel, &level, sizeof level);
    }
    return true;
}

/* A page without rows cannot be left again, so it gets one that says why it is empty. */
ABI bool open_weapon(unsigned char *row, int event) {
    const bool result = games_weapon(row, event);
    const Pointer page = field<Pointer>(row, kOpens);
    if (event != kPressed || !page) return result;
    if (field<Pointer>(page, kFirstRow)) add_game_row(page, "Set All to Maximum", highest_levels, page);
    else add_game_row(page, "This weapon has no upgrades", no_action, nullptr);
    return result;
}

ABI bool open_upgrades(unsigned char *row, int event) {
    const bool result = games_upgrades(row, event);
    const Pointer page = field<Pointer>(row, kOpens);
    if (event != kPressed || !page) return result;
    label_weapons(page, &kDevHeap);
    for (Pointer weapon = field<Pointer>(page, kFirstRow); weapon; weapon = field<Pointer>(weapon, kNext)) {
        games_weapon = field<Action>(weapon, kAction);
        const Action ours = open_weapon;
        if (games_weapon) std::memcpy(weapon + kAction, &ours, sizeof ours);
    }
    if (!field<Pointer>(page, kFirstRow)) add_game_row(page, "The player has no weapons", no_action, nullptr);
    return result;
}

void finish_pages() {
    if (!dev_heap) return;
    if (const auto upgrades = rows.find("Quick/Player Weapon Upgrades..."); upgrades != rows.end()) {
        games_upgrades = field<Action>(upgrades->second, kAction);
        const Action ours = open_upgrades;
        if (games_upgrades) std::memcpy(upgrades->second + kAction, &ours, sizeof ours);
    }
    const auto net = rows.find("Dev/Net...");
    const Pointer page = net == rows.end() ? nullptr : field<Pointer>(net->second, kOpens);
    if (page && !field<Pointer>(page, kFirstRow)) {
        static unsigned char hint[kRowSize];
        use_heap(&kMenuHeap, "", 0, "");
        make_row(hint, "Only once multiplayer is started", no_action, nullptr, 0);
        add_row(page, hint);
        use_heap_before();
    }
}

Pointer opened_by(std::string_view row) {
    const auto found = rows.find(row);
    return found == rows.end() ? nullptr : field<Pointer>(found->second, kOpens);
}

ABI void menu_frame(unsigned char *manager) {
    if (!listed.load(std::memory_order_relaxed)) {
        const Pointer quick = field<Pointer>(manager, kQuickMenu), dev = field<Pointer>(manager, kDevMenu);
        if (quick && dev) {
            complete_menus(field<Pointer>(quick, kRootPage));
            list_page(field<Pointer>(quick, kRootPage), "Quick", 0);
            list_page(field<Pointer>(dev, kRootPage), "Dev", 0);
            std::printf("The Last of Us: %zu rows in its debug menus\n", rows.size());
            finish_pages();
            listed.store(true, std::memory_order_release);
        }
    }
    static const Pointer weapons = opened_by("Quick/Give Player Weapon..."), net = opened_by("Dev/Net...");
    if (weapon_data) tlou_unlocks::frame(everything, weapons, net, weapon_data);
    const unsigned char wanted = combo.exchange(0);
    if (wanted && dev_heap) name_weapons();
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
    if (name == "everything") return reinterpret_cast<uintptr_t>(&everything);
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
    why = find_menu_parts(image, size);
    std::printf("The Last of Us: weapons and upgrades in the debug menus: %s\n", why ? why : "ready");
    why = repair_giving(image, size);
    std::printf("The Last of Us: giving weapons in the debug menus: %s\n", why ? why : "ready");
    why = tlou_unlocks::find(image, size);
    std::printf("The Last of Us: unlocking everything: %s\n", why ? why : "ready");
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
