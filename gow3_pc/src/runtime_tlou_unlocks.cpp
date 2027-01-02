/* The Last of Us Remastered: "Unlock everything" (runtime_tlou_unlocks.h).
 *
 * Everything is given with the functions the game's own scripts and debug menus use. The scripts' functions are
 * registered by name and the lists of guns, upgrades, recipes and collectibles are looked up by name, so both are found
 * in every version of the game and hold what the player's own copy has. What the player has already is left alone. Like
 * everything the player finds, it is then part of the progress that the game saves.
 *
 * It is done once for each player the game makes (at a new chapter, a loaded save or a restarted checkpoint), a little
 * in each pass. A scene that takes the guns away can do so. */
#include "runtime_tlou_unlocks.h"
#include "pokes.h"

#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>
#include <string_view>

namespace tlou_unlocks {
namespace {

/* the game's names (hashes) of its lists for the campaign */
constexpr uint32_t kBuffs = 0x1D2671BE, kTreasures = 0x8AD2CFCE, kRecipes = 0xD173C974, kGunUpgrades = 0x1FF2F208;
constexpr size_t kBuff = 0x28, kBuffLevels = 0x10, kTreasure = 0x60; /* sizes of their entries */
constexpr int kUpgradesOfAGun = 11; /* 16 bytes each; the first number is the highest level */
constexpr size_t kLabel = 0x28, kNext = 0x38, kValue = 0x50, kAction = 0x90, kFirstRow = 0x98; /* debug menus: rows, pages */
constexpr size_t kModel = 0x20; /* in a weapon's data: the name of its model */
constexpr int kPressed = 4;

using Pointer = unsigned char *;
using Action = bool(ABI *)(Pointer row, int event);
using Script = uint64_t(ABI *)(int count, const uint64_t *arguments, const char *const *names);
using Lookup = Pointer(ABI *)(uint32_t name);
using Player = Pointer(ABI *)(int number);
using Multiplayer = bool(ABI *)();

Script give_buff, buff_level, give_gun_upgrade, has_gun, give_treasure, has_treasure;
Lookup lookup;
Player get_player;
Multiplayer in_multiplayer;
int32_t inventory_at, learn_at;
bool ready;

template <class T> T field(const unsigned char *object, size_t at) {
    T value{};
    if (object) pokes::read_memory(reinterpret_cast<uintptr_t>(object) + at, &value, sizeof value);
    return value;
}

std::string text_at(const unsigned char *at) {
    std::string text;
    for (char c; at && text.size() < 64 && (c = field<char>(at, text.size()));) text += c;
    return text;
}

Pointer target(Pointer at) { /* of a displacement in the code */
    int32_t distance;
    std::memcpy(&distance, at, 4);
    return at + 4 + distance;
}

#define LIKE(text) std::string_view(text, sizeof text - 1)

struct Image {
    Pointer begin;
    uint64_t size;
    bool holds(const unsigned char *at, size_t bytes) const { return at >= begin && at + bytes <= begin + size; }

    /* the first place in these bytes that looks like this; '?' stands for any byte */
    Pointer find(Pointer from, size_t within, std::string_view like) const {
        for (size_t at = 0; from && at < within && holds(from + at, like.size()); ++at) {
            size_t i = 0;
            while (i < like.size() && (like[i] == '?' || static_cast<unsigned char>(like[i]) == from[at + i])) ++i;
            if (i == like.size()) return from + at;
        }
        return nullptr;
    }
    /* the first instruction (lea, of these three bytes) that takes this whole text */
    Pointer takes(std::string_view lea, std::string_view text) const {
        const std::string_view code(reinterpret_cast<const char *>(begin), size);
        for (size_t at = 0; (at = code.find(lea, at)) != code.npos && at + 7 <= size; ++at) {
            const Pointer to = target(begin + at + 3);
            if (to > begin && holds(to, text.size() + 1) && !to[-1] && !to[text.size()] &&
                !std::memcmp(to, text.data(), text.size()))
                return begin + at;
        }
        return nullptr;
    }
    /* A script function is registered with its address (lea rax) right after its name (lea rdi), or else just before. */
    Script script(std::string_view name) const {
        const Pointer named = takes("\x48\x8D\x3D", name);
        if (!named) return nullptr;
        for (const int from : {7, -7, -8, -9, -10, -11, -12, -13, -14, -15, -16})
            if (holds(named + from, 7) && !std::memcmp(named + from, "\x48\x8D\x05", 3)) {
                const Pointer to = target(named + from + 3);
                return holds(to, 1) ? reinterpret_cast<Script>(to) : nullptr;
            }
        return nullptr;
    }
};

uint64_t call(Script script, std::initializer_list<uint64_t> arguments) {
    static const char *const no_names[8] = {};
    return script(static_cast<int>(arguments.size()), arguments.begin(), no_names);
}
bool yes(uint64_t answer) { return answer & 0xFF; }

struct List {
    int count = 0;
    Pointer entries = nullptr;
    explicit List(uint32_t name) {
        const Pointer list = lookup(name);
        entries = field<Pointer>(list, 8);
        count = entries ? field<int>(list, 0) : 0;
    }
};

void give_buffs() {
    const List list(kBuffs);
    for (int i = 0; i < list.count; ++i) {
        const auto id = field<uint32_t>(list.entries, i * kBuff);
        const int highest = field<int>(list.entries, i * kBuff + kBuffLevels) - 1;
        if (static_cast<int>(call(buff_level, {id, 0})) < highest)
            call(give_buff, {id, static_cast<uint64_t>(highest), 0});
    }
}

/* Where the inventory holds the recipes it knows, a bit for each of the list: the game's function that teaches one loads
 * this field, and stores it with the bit added right after. */
size_t learned_at(const unsigned char *teach) {
    unsigned char code[0x120];
    if (!teach || !pokes::read_memory(reinterpret_cast<uintptr_t>(teach), code, sizeof code)) return 0;
    const auto place = [&](size_t at, unsigned char move) -> uint32_t { /* mov with a register + a 32-bit distance */
        uint32_t distance = 0;
        if (code[at] == move && code[at + 1] >> 6 == 2) std::memcpy(&distance, code + at + ((code[at + 1] & 7) == 4 ? 3 : 2), 4);
        return distance;
    };
    for (size_t load = 0; load + 0x38 < sizeof code; ++load)
        if (const uint32_t at = place(load, 0x8B); at > 0x40 && at < 0x1000)
            for (size_t store = load + 6; store < load + 0x30; ++store)
                if (place(store, 0x89) == at) return at;
    return 0;
}

/* Learned in silence: taught one by one, each opens a page of help, and several of those at once leave the game stuck. */
void learn_recipes(Pointer player) {
    const int count = List(kRecipes).count;
    const Pointer inventory = field<Pointer>(player, inventory_at);
    const size_t at = learned_at(field<Pointer>(field<Pointer>(inventory, 0), learn_at));
    if (!at || count <= 0 || count > 31) return;
    uint32_t known = field<uint32_t>(inventory, at);
    known |= (1u << count) - 1;
    std::memcpy(inventory + at, &known, sizeof known);
}

void give_treasures() {
    const List list(kTreasures);
    for (int i = 0; i < list.count; ++i) {
        const auto id = field<uint32_t>(list.entries, i * kTreasure);
        if (!yes(call(has_treasure, {id}))) call(give_treasure, {id, 0, 0});
    }
}

/* The campaign's guns are the ones it has upgrades for (this list has room for count guns, by their names), and the
 * soldiers' rifle of its last chapter. */
Pointer upgrades_of(uint32_t gun) {
    const List list(kGunUpgrades);
    const Pointer upgrades = field<Pointer>(lookup(kGunUpgrades), 16);
    for (int i = 0; gun && i < list.count; ++i)
        if (field<uint32_t>(list.entries, i * 4) == gun) return field<Pointer>(upgrades, i * 8);
    return nullptr;
}

bool give_a_gun(Pointer page, WeaponData weapon_data) { /* one in each pass: it may have to be loaded first */
    for (Pointer row = field<Pointer>(page, kFirstRow); row; row = field<Pointer>(row, kNext)) {
        const auto gun = field<uint32_t>(row, kValue);
        const auto press = field<Action>(row, kAction);
        if (!gun || !press || (!upgrades_of(gun) && text_at(field<Pointer>(weapon_data(gun), kModel)) != "m4-rifle-t1")) continue;
        if (yes(call(has_gun, {gun, 0}))) continue;
        press(row, kPressed);
        return true;
    }
    return false;
}

void upgrade_guns() {
    const List list(kGunUpgrades);
    for (int i = 0; i < list.count; ++i) {
        const auto gun = field<uint32_t>(list.entries, i * 4);
        if (!gun || !yes(call(has_gun, {gun, 0}))) continue;
        const Pointer upgrades = upgrades_of(gun);
        for (uint64_t u = 0; u < kUpgradesOfAGun; ++u)
            if (const int highest = field<int>(upgrades, u * 16); highest > 0)
                call(give_gun_upgrade, {0, gun, u, static_cast<uint64_t>(highest)});
    }
}

/* Factions has a switch of its own for this, one for each player of a console. Their page is filled when multiplayer
 * starts. */
void unlock_factions(bool on, Pointer net) {
    static Pointer switches[2];
    static unsigned char before[2];
    if (on && !switches[0]) {
        int found = 0;
        for (Pointer row = field<Pointer>(net, kFirstRow); row && found < 2; row = field<Pointer>(row, kNext)) {
            const auto value = field<Pointer>(row, kValue);
            if (value && text_at(field<Pointer>(row, kLabel)) == "Unlock All Items") before[found] = *value, switches[found++] = value;
        }
        if (found) std::printf("The Last of Us: every item unlocked in Factions\n");
    }
    for (int i = 0; i < 2; ++i)
        if (switches[i]) *switches[i] = on ? 1 : before[i];
    if (!on) switches[0] = switches[1] = nullptr;
}

}  // namespace

const char *find(unsigned char *begin, uint64_t size) {
    const Image image{begin, size};
    const struct { Script *script; std::string_view name; } scripts[] = {
        {&give_buff, "give-player-buff-level"},            {&buff_level, "get-player-buff-level"},
        {&give_gun_upgrade, "give-player-weapon-upgrade"}, {&has_gun, "player-has-weapon-in-inventory?"},
        {&give_treasure, "give-treasure"},                 {&has_treasure, "has-treasure?"}};
    for (const auto &wanted : scripts)
        if (!(*wanted.script = image.script(wanted.name))) return "a script function was not found";

    /* mov edi,[kBuffs]; call lookup */
    const Pointer list = image.find(begin, size, LIKE("\xBF\xBE\x71\x26\x1D\xE8"));
    if (!list) return "the lists were not found";
    lookup = reinterpret_cast<Lookup>(target(list + 6));

    /* "Give Player Weapon...": lea r13,[the action of its rows], which first asks for the player and whether this is
     * multiplayer: xor edi,edi; call; test rax,rax; je; call; test al,al */
    const Pointer weapons = image.takes("\x48\x8D\x35", "Give Player Weapon...");
    const Pointer action = image.find(weapons, 0x60, LIKE("\x4C\x8D\x2D"));
    const Pointer asks = action ? image.find(target(action + 3), 0x60,
                                             LIKE("\x31\xFF\xE8????\x48\x85\xC0\x0F\x84????\xE8????\x84\xC0")) : nullptr;
    if (!asks) return "the player was not found";
    get_player = reinterpret_cast<Player>(target(asks + 3));
    in_multiplayer = reinterpret_cast<Multiplayer>(target(asks + 17));

    /* player-learn-recipe: mov rdi,[player+the inventory] (player in r15 or r12) ... call [its functions+learn] */
    const Pointer learns = reinterpret_cast<Pointer>(image.script("player-learn-recipe"));
    const Pointer calls = image.find(learns, 0xA0, LIKE("\xFF\x91??\0\0"));
    const Pointer in_r15 = image.find(learns, 0xA0, LIKE("\x49\x8B\xBF??\0\0")), in_r12 = image.find(learns, 0xA0, LIKE("\x49\x8B\xBC\x24??\0\0"));
    if (!calls || (!in_r15 && !in_r12)) return "the recipes were not found";
    std::memcpy(&inventory_at, in_r15 ? in_r15 + 3 : in_r12 + 4, 4);
    std::memcpy(&learn_at, calls + 2, 4);
    ready = true;
    return nullptr;
}

void frame(bool on, unsigned char *weapons, unsigned char *net, WeaponData weapon_data) {
    static bool was_on;
    static int frames, guns;
    static Pointer done; /* this player has everything */
    if (!ready || (!on && !was_on)) return;
    unlock_factions(on, net);
    was_on = on;
    const Pointer player = on ? get_player(0) : nullptr;
    if (!player || in_multiplayer()) return void((done = nullptr, frames = guns = 0));
    if (player == done || ++frames < 60 || frames % 30) return; /* the game first sets up a player it just made */
    if (guns < 12 && give_a_gun(weapons, weapon_data)) return void(++guns);
    give_buffs();
    learn_recipes(player);
    give_treasures();
    upgrade_guns();
    done = player;
    std::printf("The Last of Us: everything unlocked (%d guns given)\n", guns);
    std::fflush(stdout);
    frames = guns = 0;
}

}  // namespace tlou_unlocks
