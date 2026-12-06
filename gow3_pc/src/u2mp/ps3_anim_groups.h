// u2mp PS3 anim groups: the animation tables a CharacterMove / PlayerDeath index points into, checked against the
// PS3 1.10 tables (crossplay-ps3-events.md section 3). Game-free, header-only: the glue hands in the PC's own run-time
// tables (ps3_convert.cpp).
//
// The comparison of both games' data found the 7 x 8 net anim group rows, the slot order and all 13 groups the rows
// name equal on both sides (count, name ids, index of every name id, frame count of every animation). So the index
// mapping is the identity and no table data ships. What stays is a guard: a group whose run-time table on this PC
// does not have the PS3's count and fingerprint (a mod, a changed build) is not proven, and its entries cross as the
// bind pose; received indices are bounds-checked against the PC's own table. Which groups a CharacterMove names is the
// character's own list (players and object characters such as co-op enemies alike), found by the walks at the end.
#pragma once
#include "ps3_anim.h"

#include <array>
#include <cstdint>
#include <utility>
#include <vector>

namespace u2mp::ps3_anim {

// Name id of a name: CRC-32, polynomial 0x04c11db7, MSB first, start 0, no final xor (crossplay-ps3-events.md section 3).
constexpr uint32_t name_id(const char *s) {
    uint32_t crc = 0;
    for (; *s; ++s) {
        crc ^= uint32_t(uint8_t(*s)) << 24;
        for (int i = 0; i < 8; ++i) crc = (crc & 0x80000000u) ? (crc << 1) ^ 0x04c11db7u : crc << 1;
    }
    return crc;
}

// FNV-1 32 (F5): start 0x811c9dc5; per byte multiply by 0x01000193, then xor the byte.
constexpr uint32_t kFnvStart = 0x811c9dc5u;
constexpr uint32_t fnv1(uint32_t h, uint8_t byte) { return (h * 0x01000193u) ^ byte; }

// One group of the PS3 tables: name, name id, animation count, fingerprint (F5).
struct GroupConst {
    const char *name;
    uint32_t id, count, fingerprint;
};
inline constexpr GroupConst kPs3Groups[] = {
    {"proto", 0x1003d654, 1548, 0x845e2291},
    {"anim-proto-multiplayer", 0x67adb399, 235, 0xaa125f62},
    {"anim-fight-soldier", 0x0bc84cf5, 405, 0x564c6883},
    {"anim-proto-carry-objects", 0x8850c647, 137, 0xf01ebd57},
    {"anim-proto-shield", 0xefdf02c0, 60, 0x0e9e9ac5},
    {"anim-shield", 0x07c845c3, 111, 0x1b4b1393},
    {"anim-heavy", 0xac7746b3, 69, 0x1a210e91},
    {"anim-soldier", 0x1fdb361a, 846, 0x0110f852},
    {"npc-normal-base", 0xb91c4ea3, 4, 0xddded5a9},
    {"anim-npc-multiplayer", 0x1ccc0dc1, 24, 0x38b2c240},
    {"anim-civilian", 0x8f6d4c13, 184, 0x8501bb90},
    {"anim-civilian-female", 0x28075e1f, 10, 0xab7d0f06},
    {"anim-civilian-child", 0xd22a242d, 0, 0x811c9dc5},
};
constexpr bool group_ids_match() {
    for (const GroupConst &g : kPs3Groups)
        if (name_id(g.name) != g.id) return false;
    return true;
}
static_assert(group_ids_match(), "group name ids");

// The net anim group rows (F2): row 0 players, rows 1..6 object characters; "" = no group. Rows 5 and 6 name a group
// that exists on neither side ("civillian"), which resolves to no group on both.
inline constexpr const char *kNetAnimRows[7][8] = {
    {"proto", "anim-proto-multiplayer", "anim-fight-soldier", "anim-proto-carry-objects", "anim-proto-shield",
     "anim-shield", "anim-heavy", ""},
    {"anim-soldier", "npc-normal-base", "anim-fight-soldier", "anim-npc-multiplayer", "anim-proto-shield", "anim-shield",
     "anim-proto-multiplayer", ""},
    {"anim-soldier", "npc-normal-base", "anim-shield", "anim-npc-multiplayer", "anim-proto-shield", "anim-fight-soldier",
     "", ""},
    {"anim-heavy", "anim-fight-soldier", "anim-npc-multiplayer", "anim-proto-shield", "anim-shield", "", "", ""},
    {"anim-soldier", "npc-normal-base", "anim-civilian", "anim-npc-multiplayer", "", "", "", ""},
    {"anim-civillian-female", "", "", "", "", "", "", ""},
    {"anim-civillian-child", "", "", "", "", "", "", ""},
};
constexpr uint32_t kPlayerRow = 0;
constexpr uint32_t kSlots = 8;

constexpr uint32_t kPlayerBindPose = 0xc45cf708u;   // "bindpose-anim" (F6)
constexpr uint32_t kObjectBindPose = 0x1a1c52d3u;   // "bindpose"
constexpr uint32_t kNpcNormalBase = 0xb91c4ea3u;
constexpr uint32_t kNpcNormalBaseSent = 3;          // R7: only indices 0..2 go to a PS3 (null-base at 3 does not)

// A group's run-time table on this PC: name id per index (rising name id) and the frame count of each entry's clip
// (0: no clip found, not an animation).
struct GroupTable {
    uint32_t id = 0;   // the group's name id
    std::vector<uint32_t> ids;
    std::vector<uint16_t> frames;
    uint32_t fingerprint = kFnvStart;
    const GroupConst *ps3 = nullptr;   // the PS3 group of the same name, nullptr when the PS3 has none
    bool proven = false;               // count and fingerprint equal to the PS3's

    uint32_t count() const { return uint32_t(ids.size()); }
};

// F5: per entry in index order, its name id (4 bytes big endian) then its frame count (2 bytes big endian).
inline uint32_t table_fingerprint(const std::vector<uint32_t> &ids, const std::vector<uint16_t> &frames) {
    uint32_t h = kFnvStart;
    for (size_t i = 0; i < ids.size(); ++i) {
        const uint16_t f = i < frames.size() ? frames[i] : 0;
        const uint8_t b[6] = {uint8_t(ids[i] >> 24), uint8_t(ids[i] >> 16), uint8_t(ids[i] >> 8), uint8_t(ids[i]),
                              uint8_t(f >> 8), uint8_t(f)};
        for (uint8_t x : b) h = fnv1(h, x);
    }
    return h;
}

// R3: the table with its fingerprint and the guard's verdict, computed once per group load.
inline GroupTable make_group(uint32_t id, std::vector<uint32_t> ids, std::vector<uint16_t> frames) {
    GroupTable g;
    g.id = id;
    g.ids = std::move(ids);
    g.frames = std::move(frames);
    g.frames.resize(g.ids.size(), 0);
    g.fingerprint = table_fingerprint(g.ids, g.frames);
    for (const GroupConst &c : kPs3Groups)
        if (c.id == id) g.ps3 = &c;
    g.proven = g.ps3 && g.ps3->count == g.count() && g.ps3->fingerprint == g.fingerprint;
    return g;
}

// An entry of a proven group that may go to a PS3 (R1, R7): in range, a clip, npc-normal-base only 0..2.
inline bool sendable(const GroupTable &g, uint32_t index) {
    return g.proven && index < g.count() && g.frames[index] != 0 && (g.id != kNpcNormalBase || index < kNpcNormalBaseSent);
}

// Tables over the PC's own groups (identity, R1): an entry crosses unchanged when its group is proven; its phase
// width comes from the PC's frame count (R2). The source says which group a character form's code names.
struct GroupTables : Tables {
    // The group behind group code `code` (0..6: the slot of the form's net anim row; 7: art group `group`) of the
    // player or object form; nullptr when not known or not resident.
    virtual const GroupTable *group(bool player, uint32_t code, uint32_t group) const = 0;

    bool to_ps3(bool player, const Entry &pc, Entry &ps3, uint32_t &frames) const override {
        const GroupTable *g = group(player, pc.code, pc.group);
        if (!g || !sendable(*g, pc.index)) return false;
        ps3 = pc;
        frames = g->frames[pc.index];
        return true;
    }
    // R4: slot without a group, a group not proven, or an index past the table: the frame count is not known.
    bool from_ps3(bool player, const Entry &ps3, uint32_t &frames, Entry &pc, bool &on_pc) const override {
        const GroupTable *g = group(player, ps3.code, ps3.group);
        if (!g || !g->proven || ps3.index >= g->count() || !g->frames[ps3.index]) return false;
        frames = g->frames[ps3.index];
        pc = ps3;
        on_pc = true;
        return true;
    }
    // The form's bind pose in the lowest slot whose proven group holds it.
    bool ps3_bind_pose(bool player, Entry &ps3, uint32_t &frames) const override {
        const uint32_t want = player ? kPlayerBindPose : kObjectBindPose;
        for (uint32_t code = 0; code < 7; ++code) {
            const GroupTable *g = group(player, code, 0);
            if (!g || !g->proven) continue;
            for (uint32_t i = 0; i < g->count(); ++i)
                if (g->ids[i] == want && sendable(*g, i)) {
                    ps3 = Entry{code, i, 0};
                    frames = g->frames[i];
                    return true;
                }
        }
        return false;
    }
};

// Fixed groups per slot (tests; any source that knows its groups up front).
struct SlotGroups : GroupTables {
    std::array<const GroupTable *, kSlots> player{}, object{};
    const GroupTable *group(bool is_player, uint32_t code, uint32_t) const override {
        return code < 7 ? (is_player ? player : object)[code] : nullptr;
    }
};

// ---- the character's own group list (crossplay-ps3-events.md section 3, "whose groups") ----------------------------
// A character's anim data indexes the 8 groups its net anim row resolved to, in slot order. The writer and the
// receiver of a CharacterMove read the same list (an NPC: its net pose generator; a player: the list the player keeps),
// so converting with that list is exact. The glue finds the list in the game's memory through the walks below; every
// read goes through `read` (false: not readable), nothing in the game is called.

// The 8 group addresses of one character (0: no group in that slot) and its net anim row.
struct GroupList {
    std::array<uint64_t, kSlots> slot{};
    uint32_t row = 0;
    bool known = false;   // false: the character or its list could not be read (only the bind-pose fallback)
};

// PS4 1.02 layouts the walks use (crossplay-ps3-events.md section 3).
namespace layout {
constexpr uint64_t kHandleBuckets = 0x1ba0;   // net manager: the handle map's bucket array (pointers)
constexpr uint64_t kHandleCount = 0x1bdc;     // net manager: its bucket count (s32)
constexpr uint64_t kNodeNext = 0x00, kNodeKey = 0x10, kNodeValue = 0x18;   // map node; value = {slot pointer, pid u32}
constexpr uint64_t kProcessPid = 0x44;
constexpr uint64_t kNpcGenerator = 0x2a8;     // character: its net pose generator
constexpr uint64_t kGeneratorVtable = 0x103fab0;   // image offset of the generator's vtable
constexpr uint64_t kGeneratorRow = 0x20, kGeneratorList = 0x28;
constexpr uint64_t kTrackers = 0x10, kTrackerStride = 0x2c0, kTrackerCount = 10;   // net manager: player trackers
// The player's {slot pointer, pid} in its tracker: +0x10 / +0x18, as hud.cpp, scoreboard.cpp and voice.cpp read it
// (+0x20 is the player's name, the "in use" test).
constexpr uint64_t kTrackerNetId = 0x120, kTrackerSlot = 0x10, kTrackerPid = 0x18;
constexpr uint64_t kPlayerList = 0x338;       // player: the row-0 list its embedded generator holds (receive side)
constexpr uint64_t kWriterList = 0x2730;      // player: pointer to the 8-pointer block its own writer uses
constexpr uint32_t kMaxWalk = 4096;           // a map walk longer than this is taken as a broken map
}  // namespace layout

// Reads n bytes at an address of the game's memory; false when they are not readable.
using ReadMem = bool (*)(uint64_t at, void *out, size_t n);

template <typename T> bool read_as(ReadMem read, uint64_t at, T &v) { return at && read(at, &v, sizeof v); }

// FNV-1a 32 over the id's 4 bytes in memory order (little-endian), the handle map's hash.
inline uint32_t handle_hash(uint32_t id) {
    uint32_t h = kFnvStart;
    for (int i = 0; i < 4; ++i) h = (h ^ ((id >> (8 * i)) & 0xffu)) * 0x01000193u;
    return h;
}

// The process a {slot pointer, pid} pair names: the slot holds a process whose pid is the stored one; 0 otherwise.
inline uint64_t live_process(ReadMem read, uint64_t slot, uint32_t pid) {
    uint64_t process = 0;
    uint32_t now = 0;
    if (!slot || !pid || !read_as(read, slot, process) || !process) return 0;
    return read_as(read, process + layout::kProcessPid, now) && now == pid ? process : 0;
}

// The character a 32-bit object handle names, through the net manager's handle map: the bucket of the id's hash, then
// the node chain until the sentinel (the bucket array's entry at index count); 0 when absent or stale.
inline uint64_t character_of_handle(ReadMem read, uint64_t manager, uint32_t id) {
    uint64_t buckets = 0;
    int32_t count = 0;
    if (!read_as(read, manager + layout::kHandleBuckets, buckets) || !buckets ||
        !read_as(read, manager + layout::kHandleCount, count) || count <= 0 || count > (1 << 20))
        return 0;
    uint64_t node = 0, sentinel = 0;
    if (!read_as(read, buckets + 8 * uint64_t(handle_hash(id) % uint32_t(count)), node) ||
        !read_as(read, buckets + 8 * uint64_t(count), sentinel))
        return 0;
    for (uint32_t steps = 0; node && node != sentinel && steps < layout::kMaxWalk; ++steps) {
        uint32_t key = 0;
        if (!read_as(read, node + layout::kNodeKey, key)) return 0;
        if (key == id) {
            uint64_t slot = 0;
            uint32_t pid = 0;
            if (!read_as(read, node + layout::kNodeValue, slot) || !read_as(read, node + layout::kNodeValue + 8, pid)) return 0;
            return live_process(read, slot, pid);
        }
        if (!read_as(read, node + layout::kNodeNext, node)) return 0;
    }
    return 0;
}

// 8 group pointers at `at`.
inline bool read_list(ReadMem read, uint64_t at, GroupList &l) {
    for (uint32_t s = 0; s < kSlots; ++s)
        if (!read_as(read, at + 8 * s, l.slot[s])) return false;
    return true;
}

// An NPC's list: its generator exists, has the generator vtable (image + 0x103fab0) and a row 0..6; then its 8 group
// pointers. Anything else: not known.
inline GroupList npc_list(ReadMem read, uint64_t character, uint64_t image_base) {
    GroupList l;
    uint64_t gen = 0, vtable = 0;
    uint32_t row = 0;
    if (!character || !read_as(read, character + layout::kNpcGenerator, gen) || !gen || !read_as(read, gen, vtable) ||
        vtable != image_base + layout::kGeneratorVtable || !read_as(read, gen + layout::kGeneratorRow, row) || row > 6 ||
        !read_list(read, gen + layout::kGeneratorList, l))
        return GroupList{};
    l.row = row;
    l.known = true;
    return l;
}

// A player's list (row 0) by its net id: the tracker with that id, its player; written by this PC's own player (the
// local tracker's id): the block its writer used (player +0x2730), else (received, or relayed by this host) the list
// the receiver reads (player +0x338).
inline GroupList player_list(ReadMem read, uint64_t manager, uint32_t net_id, bool writing) {
    if (!net_id) return GroupList{};
    for (uint64_t i = 0; i < layout::kTrackerCount; ++i) {
        const uint64_t t = manager + layout::kTrackers + i * layout::kTrackerStride;
        uint32_t id = 0, pid = 0;
        uint64_t slot = 0;
        if (!read_as(read, t + layout::kTrackerNetId, id) || id != net_id) continue;
        if (!read_as(read, t + layout::kTrackerSlot, slot) || !read_as(read, t + layout::kTrackerPid, pid)) return GroupList{};
        const uint64_t player = live_process(read, slot, pid);
        if (!player) return GroupList{};
        uint64_t local = 0;
        uint32_t local_id = 0;
        const bool own = writing && read_as(read, manager, local) && local &&
                         read_as(read, local + layout::kTrackerNetId, local_id) && local_id == net_id;
        GroupList l;
        uint64_t block = 0;
        if (own ? !read_as(read, player + layout::kWriterList, block) || !block || !read_list(read, block, l)
                : !read_list(read, player + layout::kPlayerList, l))
            return GroupList{};
        l.row = kPlayerRow;
        l.known = true;
        return l;
    }
    return GroupList{};
}

// Tables over the lists of the character whose blob is converted now: slot s names the list's group s, which is the
// group of row `row`, slot s (kNetAnimRows), guarded by count and fingerprint as above. A list that is not known has no
// group (the writer then sends the header only, the reader the bind pose). The run-time table of a group is read once
// per load (address, name, count and, when given, its stamp: a group loaded anew at the same address with the same
// count is read again).
struct ListGroups : GroupTables {
    // The PC's run-time table of a group and its count alone (-1: not readable).
    bool (*read_table)(uint64_t group, std::vector<uint32_t> &ids, std::vector<uint16_t> &frames) = nullptr;
    int32_t (*count_of)(uint64_t group) = nullptr;
    // Optional: a value that changes when the group's table is loaded anew (0: not readable).
    uint64_t (*stamp_of)(uint64_t group) = nullptr;
    // Called once per group table read (logging): the table, the row and slot that first named it.
    void (*on_table)(const GroupTable &table, uint32_t row, uint32_t slot) = nullptr;

    GroupList player, object;   // the character of the blob converted now (one form is used per blob)

    const GroupTable *group(bool is_player, uint32_t code, uint32_t) const override {
        const GroupList &l = is_player ? player : object;
        if (!l.known || code >= 7 || l.row > 6 || !l.slot[code] || !*kNetAnimRows[l.row][code]) return nullptr;
        return table_of(l.slot[code], name_id(kNetAnimRows[l.row][code]), l.row, code);
    }

  private:
    struct Cached {
        uint64_t group;
        uint32_t name;
        int32_t count;
        uint64_t stamp;
        GroupTable table;
    };
    mutable std::vector<Cached> cache_;

    const GroupTable *table_of(uint64_t g, uint32_t name, uint32_t row, uint32_t slot) const {
        if (!count_of || !read_table) return nullptr;
        const int32_t count = count_of(g);
        if (count < 0) return nullptr;
        const uint64_t stamp = stamp_of ? stamp_of(g) : 0;
        Cached *c = nullptr;
        for (Cached &k : cache_)
            if (k.group == g && k.name == name) c = &k;
        if (c && c->count == count && c->stamp == stamp) return &c->table;
        if (!c) {
            if (cache_.size() >= 64) cache_.clear();   // groups come and go with the levels: start again
            cache_.push_back(Cached{g, name, count, stamp, GroupTable{}});
            c = &cache_.back();
        }
        std::vector<uint32_t> ids;
        std::vector<uint16_t> frames;
        if (!read_table(g, ids, frames)) ids.clear(), frames.clear();
        c->count = count;
        c->stamp = stamp;
        c->table = make_group(name, std::move(ids), std::move(frames));
        if (on_table) on_table(c->table, row, slot);
        return &c->table;
    }
};

}  // namespace u2mp::ps3_anim
