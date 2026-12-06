// u2mp PS3 conversion: the net events whose PS3 1.10 form differs from the PC form, converted per peer.
//
// Behaviour: u2mp/docs/spec/crossplay-ps3-events.md (the net game index and the skin / booster maps also in
// crossplay-ps3.md section 11). The rules are game-free (ps3_events.h, ps3_anim.h); this file wraps the events' Read / Write /
// Apply vtable slots and calls them only while u2mp::ps3_form::active says the game packs or unpacks for a PS3 peer
// (gamenet.cpp sets it). With the flag clear every wrapper only calls the game's own slot, so PC <-> PC bytes and game
// state stay as they were. From a PS3 only: type 43's u32, which the game's own Read misses (crossplay-ps3-events.md
// section 2), and the guards that refuse a count or size the game's Reads would overflow on (section 5).
// Types 8 and 9 are converted in events.cpp (their PC words are appended there); type 69's host kick is remaining.cpp B7.
#include "bitstream.h"
#include "host_memory.h"
#include "ps3_anim.h"
#include "ps3_anim_groups.h"
#include "ps3_events.h"
#include "ps3_form.h"
#include "ps3_match.h"
#include "u2mp_internal.h"
#include "unlocks.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <mutex>
#include <thread>

namespace u2mp {
namespace {

using Serialize = void(U2MP_GUEST *)(void *, BitStream *);
using Apply = void(U2MP_GUEST *)(void *, void *);
using ps3_events::Bits;

template <typename T> T load(const void *p, size_t off) {
    T v;
    std::memcpy(&v, static_cast<const uint8_t *>(p) + off, sizeof v);
    return v;
}
template <typename T> void store(void *p, size_t off, T v) { std::memcpy(static_cast<uint8_t *>(p) + off, &v, sizeof v); }

// Image facts (PS4 1.02). Event payloads start at +0xc. Field offsets used here (all checked against the game's
// Write / Read / Apply of each type): the anim index of 7 and 64, 2 +0xc (LoadLevel index), the trailing word 16 +0x64
// and 17 +0x68 (after the 8 entries; the host's 16 Apply copies 16 +0x64 into 17 +0x68), 24 / 25 +0x48, 43 +0xc.
constexpr uint64_t kVtablesFrom = 0x103e000, kVtablesTo = 0x1043000;
constexpr uint64_t kLookupPointer = 0xa15e70;
constexpr uint32_t kNetGamesId = 0x3b9a067d, kLevelsId = 0x0dec97a4;
constexpr uint64_t kNetGameStride = 0x90, kLevelStride = 0x38;
constexpr size_t kLoadLevelIndex = 0x0c;
constexpr size_t kKillTrailer16 = 0x64, kKillTrailer17 = 0x68;
constexpr size_t kPickupSpawner = 0x48;
constexpr size_t kOwnershipWord = 0x0c;
constexpr size_t kBulletAnimIndex = 0x48, kDeathAnimIndex = 0x38;   // the group slot sits 4 bytes before
constexpr size_t kMoveBlob = 0x10, kMoveBlobBits = 0xbc;            // type 12: blob memory, its bit count

struct GameSlots {
    Serialize read = nullptr, write = nullptr;
    Apply apply = nullptr;
};
GameSlots g_game[80];

bool g_pc_anim_form = false;   // netanim's 10-bit phases are in place

// ---- the anim groups: identity over the PC's own tables, guarded (crossplay-ps3-events.md section 3) ---------------------------

// The game's net anim group resolver: (row, slot) -> the resident art group, NULL when none (crossplay-ps3-events.md section 3;
// row and slot are its two arguments).
constexpr uint64_t kGroupOfSlot = 0x66b070;
using GroupOfSlot = void *(U2MP_GUEST *)(uint32_t row, uint32_t slot);

void *group_of_slot(uint32_t row, uint32_t slot) {
    static const bool usable = !is_ret_stub(kGroupOfSlot) && image.executable(kGroupOfSlot, 16);
    return usable ? reinterpret_cast<GroupOfSlot>(image.base + kGroupOfSlot)(row, slot) : nullptr;
}

// The groups of the character whose anim data is converted now (crossplay-ps3-events.md section 3): its own list,
// each group's table read once per load and guarded by count and fingerprint.
bool mem_read(uint64_t at, void *out, size_t n) {
    if (at < 0x10000 || at >= 0x0000800000000000ull || !host_readable(reinterpret_cast<const void *>(at), n)) return false;
    std::memcpy(out, reinterpret_cast<const void *>(at), n);
    return true;
}
bool group_table(uint64_t g, std::vector<uint32_t> &ids, std::vector<uint16_t> &frames) {
    return netanim_group_table(reinterpret_cast<const void *>(g), ids, frames);
}
int32_t group_count(uint64_t g) { return netanim_group_count(reinterpret_cast<const void *>(g)); }
uint64_t group_stamp(uint64_t g) { return netanim_group_stamp(reinterpret_cast<const void *>(g)); }
void log_group(const ps3_anim::GroupTable &t, uint32_t row, uint32_t slot) {
    const char *name = ps3_anim::kNetAnimRows[row][slot];
    if (t.proven)
        log("ps3 anim: group %s (row %u, slot %u): %u anims, fingerprint %08x, same as the PS3", name, row, slot, t.count(),
            t.fingerprint);
    else
        log("ps3 anim: group %s (row %u, slot %u): %u anims, fingerprint %08x, PS3 %u / %08x: not proven, its anims "
            "cross as the bind pose",
            name, row, slot, t.count(), t.fingerprint, t.ps3 ? t.ps3->count : 0, t.ps3 ? t.ps3->fingerprint : 0);
}
ps3_anim::ListGroups make_groups() {
    ps3_anim::ListGroups g;
    g.read_table = group_table;
    g.count_of = group_count;
    g.stamp_of = group_stamp;
    g.on_table = log_group;
    return g;
}
ps3_anim::ListGroups g_anim = make_groups();   // the net frame's thread only

// Types 7 and 64 name a player's (slot, index): the row-0 groups as the game's resolver gives them (the list a player
// keeps equals them, crossplay-ps3-events.md section 3).
void use_row0_list() {
    ps3_anim::GroupList l;
    for (uint32_t s = 0; s < ps3_anim::kSlots; ++s)
        l.slot[s] = reinterpret_cast<uint64_t>(group_of_slot(ps3_anim::kPlayerRow, s));
    l.known = true;
    g_anim.player = l;
}

// Type 12: the character the event names (+0xc4: a player's net id or an object's handle), its list for this blob.
// Not found: the list stays unknown (the bind-pose fallback) and one line per id says so.
constexpr size_t kMoveFlags = 0xc0, kMoveId = 0xc4;
constexpr uint64_t kNetManager = 0x113b760;
void use_character_list(const void *ev, bool player, bool writing) {
    const uint32_t id = load<uint32_t>(ev, kMoveId);
    const uint64_t manager = reinterpret_cast<uint64_t>(image.base + kNetManager);
    ps3_anim::GroupList l;
    if (player) {
        l = ps3_anim::player_list(mem_read, manager, id, writing);
    } else {
        const uint64_t character = ps3_anim::character_of_handle(mem_read, manager, id);
        l = ps3_anim::npc_list(mem_read, character, reinterpret_cast<uint64_t>(image.base));
        static bool first_object = true;
        if (l.known && first_object) {
            first_object = false;
            log("ps3 anim: first object character found by its handle (row %u): its anims cross by its own groups", l.row);
        }
    }
    (player ? g_anim.player : g_anim.object) = l;
    if (l.known) return;
    static std::vector<uint32_t> logged;   // once per id, at most 32 lines
    if (logged.size() >= 32 || std::find(logged.begin(), logged.end(), id) != logged.end()) return;
    logged.push_back(id);
    log("ps3 anim: CharacterMove %s: %s %u (%s) or its group list not found: bind pose only", writing ? "to a PS3" : "from a PS3",
        player ? "player net id" : "object handle", id, (load<uint32_t>(ev, kMoveFlags) & 1u) ? "player form" : "object form");
}

// crossplay-ps3-events.md section 3: the run-time counts of proto and npc-normal-base (1548 / 4 = animations only), once.
void log_table_counts() {
    static bool done = false;
    if (done) return;
    done = true;
    const void *proto = group_of_slot(0, 0), *npc = group_of_slot(1, 1);
    log("ps3 anim: run-time table counts: proto %d, npc-normal-base %d (PS3 data: 1548 / 4 animations; -1 = not "
        "resident)",
        proto ? netanim_group_count(proto) : -1, npc ? netanim_group_count(npc) : -1);
}

std::atomic<bool> g_load_level_refused{false};
std::atomic<int32_t> g_load_level_index{0};

// Once-per-type log marks (the net frame's thread only).
enum : uint8_t { kWrote = 1, kRead = 2, kWriteFail = 4, kReadFail = 8, kUnproven = 16, kUnknown = 32, kRefused = 64 };
uint8_t g_seen[80];
bool first(int type, uint8_t mark) {
    if (g_seen[type] & mark) return false;
    g_seen[type] |= mark;
    return true;
}
void note(int type, bool write, bool ok) {
    if (ok && first(type, write ? kWrote : kRead))
        log("ps3 events: type %d %s in the PS3 form", type, write ? "written" : "read");
    else if (!ok && first(type, write ? kWriteFail : kReadFail))
        log("ps3 events: type %d %s: payload does not fit the stream, left as it is", type, write ? "write" : "read");
}

// ---- index maps (types 18, 45) ---------------------------------------------------------------------------------------

struct Maps {
    ps3_events::SkinMaps skins;
    ps3_events::BoosterMaps boosters;
};

// Built from the live tables at each use (types 18 and 45 cross a few times per match).
Maps current_maps() {
    Maps m;
    IndexTableIds ids;
    unlocks_index_tables(ids);
    m.skins.build({ids.skin_pc, ids.side_pc}, {ids.skin_ps3, ids.side_ps3});
    m.boosters.build({ids.booster_pc, {}}, {ids.booster_ps3, {}});
    static size_t logged[4] = {~size_t(0)};
    const size_t now[4] = {ids.skin_pc.size(), ids.skin_ps3.size(), ids.booster_pc.size(), ids.booster_ps3.size()};
    if (std::memcmp(logged, now, sizeof now) != 0) {
        std::memcpy(logged, now, sizeof now);
        int pc_only = 0;
        for (int32_t v : m.skins.pc_to_ps3) pc_only += v < 0 ? 1 : 0;
        log("ps3 events: skin map %zu PC / %zu PS3 records (%d PC-only, sent as the side's default); boosters %zu PC / "
            "%zu PS3 (%s)",
            now[0], now[1], pc_only, now[2], now[3],
            m.boosters.identity() ? "same order" : now[3] ? "by id, unknown -> none" : "no PS3 table: all none");
    }
    return m;
}

// ---- the net game map (crossplay-ps3.md 11.1): one map for every user ----------------------------------------------
// Built over the bound `*net-games*` and level tables, again whenever the table moves (a new net data load). Users:
// the LoadLevel Apply below, the 0x104 reader and writer and the Start Match check (session.cpp), presence (online.cpp).

const uint8_t *dc_table(uint32_t id) {
    const auto lookup = reinterpret_cast<const uint8_t *(U2MP_GUEST *)(uint32_t)>(image.base + kLookupPointer);
    return image.base ? lookup(id) : nullptr;
}

std::mutex g_games_mutex;
struct GamesCache {
    const uint8_t *table = nullptr, *records = nullptr;
    int32_t count = -1;
    bool built = false;
    ps3_match::NetGameMap map;
} g_games;
std::atomic<std::thread::id> g_net_thread{};

// The identity over every index a PS3 shares, for a caller off the net thread before the first map was built.
ps3_match::NetGameMap identity_map() {
    ps3_match::NetGameMap m;
    m.shared = ps3_match::kSharedNetGames;
    return m;
}

// The table's count and record pointer (+0, +8), read only where the host can read them.
bool table_head(const uint8_t *table, int32_t &count, const uint8_t *&records) {
    uint8_t head[16];
    if (!table || !mem_read(uint64_t(uintptr_t(table)), head, sizeof head)) return false;
    count = load<int32_t>(head, 0);
    records = load<const uint8_t *>(head, 8);
    return true;
}

// Built over the bound tables on the net thread only (it calls the game's lookup); every read is checked. Other threads
// get the last map built (or the identity before the first).
ps3_match::NetGameMap net_game_map() {
    std::lock_guard<std::mutex> lock(g_games_mutex);
    if (std::this_thread::get_id() != g_net_thread.load()) return g_games.built ? g_games.map : identity_map();
    const uint8_t *table = dc_table(kNetGamesId);
    int32_t count = 0;
    const uint8_t *records = nullptr;
    if (!table_head(table, count, records)) table = nullptr, count = 0, records = nullptr;
    if (g_games.built && table == g_games.table && count == g_games.count && records == g_games.records) return g_games.map;
    g_games.table = table, g_games.count = count, g_games.records = records, g_games.built = true;
    std::vector<ps3_match::NetGameRecord> recs;
    std::vector<uint32_t> levels;
    const int32_t n = std::min(count, ps3_match::kSharedNetGames);
    for (int32_t i = 0; records && i < n; ++i) {
        uint8_t r[16];
        if (!mem_read(uint64_t(uintptr_t(records)) + kNetGameStride * uint64_t(i), r, sizeof r)) break;   // short: fallback
        recs.push_back({load<uint32_t>(r, 0), load<uint32_t>(r, 4), load<int32_t>(r, 0xc)});
    }
    int32_t nl = 0;
    const uint8_t *lr = nullptr;
    if (table_head(dc_table(kLevelsId), nl, lr))
        for (int32_t i = 0; lr && i < nl && i < 256; ++i) {
            uint32_t id = 0;
            if (!mem_read(uint64_t(uintptr_t(lr)) + kLevelStride * uint64_t(i), &id, sizeof id)) break;
            levels.push_back(id);
        }
    g_games.map = ps3_match::build_net_game_map(count, recs, levels);
    const ps3_match::NetGameMap &m = g_games.map;
    if (!table)
        log("ps3 match: no *net-games* table bound yet: no net game is shared with a PS3");
    else if (m.checked)
        log("ps3 match: net game map: PS3 and PC indexes 0..%d name the same games (%d PC records, fixed 0x90 records "
            "checked: ids, levels, game types)%s",
            m.shared - 1, count, count > ps3_match::kSharedNetGames ? "; PC records from 284 on are not shared" : "");
    else
        log("ps3 match: net game map: the bound *net-games* (%d records) fails the fixed-record check at record %d (not "
            "a 0x90 table?): identity for 0..%d as a fallback",
            count, m.bad, m.shared - 1);
    return m;
}

// ---- 2 LoadLevel: an index this PC has no record for is not applied (crossplay-ps3.md 11.4) -------------------------

U2MP_GUEST void apply_load_level(void *ev, void *conn) {
    if (ps3_form::active) {
        const int32_t index = load<int32_t>(ev, kLoadLevelIndex);
        const int32_t pc = net_game_map().from_ps3(index);
        if (pc < 0) {
            log("LoadLevel index %d -> none (map not on PC)", index);
            g_load_level_index.store(index);
            g_load_level_refused.store(true);
            return;
        }
        if (pc != index) store<int32_t>(ev, kLoadLevelIndex, pc);
        if (first(2, kRead)) log("ps3 events: LoadLevel from a PS3 host: net game %d (PC net game %d)", index, pc);
    }
    g_game[2].apply(ev, conn);
}

// ---- 7 EmitProjectileBullet, 64 PlayerDeath: the (slot, index) of an animation (crossplay-ps3-events.md sections 2 and 3) ------

void anim_write(int type, size_t index_at, void *ev, BitStream *bs) {
    if (!ps3_form::active) return g_game[type].write(ev, bs);
    log_table_counts();
    use_row0_list();
    const int32_t slot = load<int32_t>(ev, index_at - 4), index = load<int32_t>(ev, index_at);
    const int32_t sent = index == -1 ? -1 : ps3_anim::event_anim_to_ps3(g_anim, slot, index);
    if (sent != index) store<int32_t>(ev, index_at, sent);
    g_game[type].write(ev, bs);
    if (sent != index) store<int32_t>(ev, index_at, index);
    if (index != -1 && sent == -1 && first(type, kUnproven))
        log("ps3 events: type %d anim (slot %d, index %d) not proven on the PS3: sent without an anim", type, slot, index);
    note(type, true, true);
}
void anim_read(int type, size_t index_at, void *ev, BitStream *bs) {
    g_game[type].read(ev, bs);
    if (!ps3_form::active) return;
    log_table_counts();
    note(type, false, true);
    const int32_t slot = load<int32_t>(ev, index_at - 4), index = load<int32_t>(ev, index_at);
    if (index == -1) return;
    use_row0_list();
    const int32_t pc = ps3_anim::event_anim_to_pc(g_anim, slot, index);
    if (pc != index) store<int32_t>(ev, index_at, pc);
    if (pc == -1 && first(type, kUnknown))
        log("ps3 events: type %d anim (slot %d, index %d) from the PS3 not known on the PC: applied without", type, slot,
            index);
}
U2MP_GUEST void write_bullet(void *ev, BitStream *bs) { anim_write(7, kBulletAnimIndex, ev, bs); }
U2MP_GUEST void read_bullet(void *ev, BitStream *bs) { anim_read(7, kBulletAnimIndex, ev, bs); }
U2MP_GUEST void write_death(void *ev, BitStream *bs) { anim_write(64, kDeathAnimIndex, ev, bs); }
U2MP_GUEST void read_death(void *ev, BitStream *bs) { anim_read(64, kDeathAnimIndex, ev, bs); }

// ---- guards on a PS3's packets (crossplay-ps3-events.md section 5) --------------------------------------------------
// A refused event is not read: the stream's cursor goes to the packet's end, so the game's unpack reads only the zeroed
// words after it (gamenet.cpp) and its "more" bits end both lists. The event keeps the factory's fields; its Apply,
// which the unpack still calls once, is skipped (the event is remembered until then; a Read of a new event at the same
// address forgets it). Nothing here runs without ps3_form::active.
std::array<const void *, 16> g_refused{};

void forget_refused(const void *ev) {
    for (const void *&r : g_refused)
        if (r == ev) r = nullptr;
}
void refuse(int type, void *ev, BitStream *bs, const char *what, uint32_t value) {
    bs->bits = bs->max_bits;
    const void **slot = &g_refused[0];
    for (const void *&r : g_refused)
        if (!r) {
            slot = &r;
            break;
        }
    *slot = ev;
    if (first(type, kRefused))
        log("ps3 events: type %d from a PS3 refused: %s %u: the event is not applied and the rest of the packet is "
            "dropped (once per type)",
            type, what, value);
}
// True (and forgotten) when `ev` is a refused event and the call is in a PS3 unpack.
bool refused(const void *ev) {
    if (!ps3_form::active) return false;
    for (const void *&r : g_refused)
        if (r == ev) {
            r = nullptr;
            return true;
        }
    return false;
}
U2MP_GUEST void apply_move(void *ev, void *conn) {
    if (!refused(ev)) g_game[12].apply(ev, conn);
}
U2MP_GUEST void apply_kill16(void *ev, void *conn) {
    if (!refused(ev)) g_game[16].apply(ev, conn);
}
U2MP_GUEST void apply_kill17(void *ev, void *conn) {
    if (!refused(ev)) g_game[17].apply(ev, conn);
}
U2MP_GUEST void apply_message(void *ev, void *conn) {
    if (!refused(ev)) g_game[46].apply(ev, conn);
}

// ---- 46 Message: the size (crossplay-ps3-events.md section 5) --------------------------------------------------------

U2MP_GUEST void read_message(void *ev, BitStream *bs) {
    forget_refused(ev);
    uint32_t size = 0;
    if (ps3_form::active && !ps3_events::message_size_ok(bs->data, bs->bits, bs->max_bits, size))
        return refuse(46, ev, bs, "message size (bytes)", size);
    g_game[46].read(ev, bs);
}

// ---- 12 CharacterMove: the animation blob (crossplay-ps3-events.md section 4) ---------------------------------------------------------

struct AnimStats {
    unsigned count = 0;
    unsigned outcome[4] = {};
};
AnimStats g_to_ps3, g_from_ps3;

void count_outcome(AnimStats &s, ps3_anim::Outcome o, const char *dir, uint32_t from_bits, uint32_t to_bits) {
    const unsigned k = unsigned(o);
    if (s.outcome[k]++ == 0)
        log("ps3 anim: first CharacterMove %s with %s (blob %u -> %u bits)", dir, ps3_anim::outcome_name(o), from_bits,
            to_bits);
    if (++s.count % 512 == 0)
        log("ps3 anim: %u CharacterMove %s: same tree %u, bind-pose leaves %u, bind pose only %u, no leaves %u", s.count,
            dir, s.outcome[0], s.outcome[1], s.outcome[2], s.outcome[3]);
}

U2MP_GUEST void write_move(void *ev, BitStream *bs) {
    const uint32_t start = bs->bits;
    g_game[12].write(ev, bs);
    if (!ps3_form::active) return;
    log_table_counts();
    ps3_anim::BodyBlob before;
    const bool found = ps3_anim::find_blob(bs->data, start, bs->bits, before);
    if (found) use_character_list(ev, before.player, true);
    bool ok = false;
    const ps3_anim::Outcome o = ps3_anim::body_to_ps3(*bs, start, g_anim, ok, g_pc_anim_form);
    if (!ok) {
        // Nothing a PS3 could read safely can be made here; the body stays as the game wrote it.
        if (first(12, kWriteFail)) log("ps3 anim: CharacterMove body does not fit the stream (found %d), left as written", found);
        return;
    }
    count_outcome(g_to_ps3, o, "to a PS3", before.n, ps3_events::get_bits(bs->data, start + 11, 11));
}

// The event's blob replaced by the PC bind pose (from the PS3 blob's header when it can be read): no PS3-form anim data
// ever reaches the PC reader.
void store_bind_pose(void *ev, const Bits &ps3, bool player) {
    const Bits pc = ps3_anim::pc_bind_pose(ps3, player);
    ps3_anim::blob_to_memory(pc, static_cast<uint8_t *>(ev) + kMoveBlob, ps3_anim::kEventBlobBytes);
    store<uint32_t>(ev, kMoveBlobBits, pc.n);
}

U2MP_GUEST void read_move(void *ev, BitStream *bs) {
    forget_refused(ev);
    const uint32_t start = bs->bits;
    uint32_t count = 0;
    if (ps3_form::active && !ps3_events::move_count_ok(bs->data, start, bs->max_bits, count))
        return refuse(12, ev, bs, "animation blob bits", count);
    g_game[12].read(ev, bs);
    if (!ps3_form::active) return;
    log_table_counts();
    ps3_anim::BodyBlob b;
    if (!ps3_anim::find_blob(bs->data, start, bs->max_bits, b)) {
        if (first(12, kReadFail)) log("ps3 anim: CharacterMove from a PS3 shorter than its blob: bind pose");
        store_bind_pose(ev, Bits{}, (load<uint32_t>(ev, kMoveFlags) & 1u) != 0);
        return;
    }
    Bits blob;
    blob.copy(bs->data, b.blob_at, b.n);
    // The game's Read kept the count and the bytes in order (memory order = logical order for a PS3 blob).
    auto *mem = static_cast<uint8_t *>(ev) + kMoveBlob;
    bool same = b.n <= ps3_anim::kMaxBlobBits && load<uint32_t>(ev, kMoveBlobBits) == b.n;
    for (uint32_t j = 0; same && 8 * j + 8 <= b.n; ++j) same = mem[j] == blob.get(8 * j, 8);
    if (!same) {
        if (first(12, kUnknown))
            log("ps3 anim: CharacterMove event memory not as expected (count %u at +0xbc, wire %u bits): bind pose",
                load<uint32_t>(ev, kMoveBlobBits), b.n);
        store_bind_pose(ev, blob, b.player);
        return;
    }
    use_character_list(ev, b.player, false);
    Bits pc;
    const ps3_anim::Outcome o = ps3_anim::ps3_to_pc(blob, b.player, g_anim, pc);
    ps3_anim::blob_to_memory(pc, mem, ps3_anim::kEventBlobBytes);
    store<uint32_t>(ev, kMoveBlobBits, pc.n);
    count_outcome(g_from_ps3, o, "from a PS3", b.n, pc.n);
}

// ---- 16 KillInfoClient, 17 KillInfo: the trailing word (crossplay-ps3-events.md section 2) ----------------------------------------------

void kill_write(int type, size_t at, void *ev, BitStream *bs) {
    const uint32_t start = bs->bits;
    g_game[type].write(ev, bs);
    if (!ps3_form::active) return;
    bool ok = bs->bits >= start + 7;
    if (ok && ps3_events::kill_info_has_trailer(bs->data, start)) {
        Bits word;
        word.push(load<uint32_t>(ev, at), 32);
        ok = ps3_events::replace(*bs, bs->bits, bs->bits, word);
    }
    note(type, true, ok);
}
void kill_read(int type, size_t at, void *ev, BitStream *bs) {
    forget_refused(ev);
    const uint32_t start = bs->bits;
    uint32_t count = 0;
    if (ps3_form::active && !ps3_events::kill_info_count_ok(bs->data, start, bs->max_bits, type == 17, count))
        return refuse(type, ev, bs, "entry count (room for 8)", count);
    g_game[type].read(ev, bs);
    if (!ps3_form::active) return;
    bool ok = start <= bs->max_bits && bs->max_bits - start >= 7;
    if (ok && ps3_events::kill_info_has_trailer(bs->data, start)) {
        uint32_t v = 0;
        ok = read_bits(*bs, v, 32);
        if (ok) store<uint32_t>(ev, at, v);
    }
    note(type, false, ok);
}
U2MP_GUEST void write_kill16(void *ev, BitStream *bs) { kill_write(16, kKillTrailer16, ev, bs); }
U2MP_GUEST void read_kill16(void *ev, BitStream *bs) { kill_read(16, kKillTrailer16, ev, bs); }
U2MP_GUEST void write_kill17(void *ev, BitStream *bs) { kill_write(17, kKillTrailer17, ev, bs); }
U2MP_GUEST void read_kill17(void *ev, BitStream *bs) { kill_read(17, kKillTrailer17, ev, bs); }

// ---- 18 AssignTeam: booster positions (crossplay-ps3-events.md section 2) --------------------------------------------------------------

U2MP_GUEST void write_assign_team(void *ev, BitStream *bs) {
    const uint32_t start = bs->bits;
    g_game[18].write(ev, bs);
    if (!ps3_form::active) return;
    const Maps m = current_maps();
    note(18, true, ps3_events::map_assign_team(bs->data, start, bs->bits, [&](uint32_t b) { return m.boosters.to_ps3(b); }));
}
U2MP_GUEST void read_assign_team(void *ev, BitStream *bs) {
    if (ps3_form::active) {
        const Maps m = current_maps();
        note(18, false,
             ps3_events::map_assign_team(bs->data, bs->bits, bs->max_bits, [&](uint32_t b) { return m.boosters.to_pc(b); }));
    }
    g_game[18].read(ev, bs);
}

// ---- 24 AddDroppedPickupClient, 25 AddDroppedPickup: the spawner id (crossplay-ps3-events.md section 2) --------------------------------

void pickup_write(int type, void *ev, BitStream *bs) {
    g_game[type].write(ev, bs);
    if (ps3_form::active) note(type, true, ps3_events::dropped_pickup_to_ps3(*bs, load<uint32_t>(ev, kPickupSpawner)));
}
void pickup_read(int type, void *ev, BitStream *bs) {
    const bool ps3 = ps3_form::active;
    bool ok = ps3 && ps3_events::dropped_pickup_from_ps3(*bs);
    g_game[type].read(ev, bs);
    if (!ps3) return;
    uint32_t v = 0;
    ok = ok && read_bits(*bs, v, 32);
    if (ok) store<uint32_t>(ev, kPickupSpawner, v);
    note(type, false, ok);
}
U2MP_GUEST void write_pickup24(void *ev, BitStream *bs) { pickup_write(24, ev, bs); }
U2MP_GUEST void read_pickup24(void *ev, BitStream *bs) { pickup_read(24, ev, bs); }
U2MP_GUEST void write_pickup25(void *ev, BitStream *bs) { pickup_write(25, ev, bs); }
U2MP_GUEST void read_pickup25(void *ev, BitStream *bs) { pickup_read(25, ev, bs); }

// ---- 43 NpcChangeOwnership: the u32 the game's Read skips (crossplay-ps3-events.md section 2; from a PS3 only) --------
// The game's Write sends the u32 and the bit, its Read takes only the bit. No PC code sends this event (only the factory
// knows its vtable), so only a PS3 does; between PCs the Read stays the game's own (an open point for the owner).

U2MP_GUEST void read_ownership(void *ev, BitStream *bs) {
    if (ps3_form::active) {
        uint32_t v = 0;
        const bool ok = read_bits(*bs, v, 32);
        if (ok) store<uint32_t>(ev, kOwnershipWord, v);
        note(43, false, ok);
    }
    g_game[43].read(ev, bs);
}

// ---- 45 PlayerInfo: skin and booster positions (crossplay-ps3-events.md section 2, crossplay-ps3.md section 11) ---------------------------

void log_player_info(const char *dir, const uint32_t *w, uint32_t start, const uint32_t before[4]) {
    static int lines = 0;
    if (++lines > 20) return;
    log("ps3 events: PlayerInfo %s: net id %u hero %u -> %u, villain %u -> %u, boosters %d %d -> %d %d", dir,
        ps3_events::get_bits(w, start, 12), before[0], ps3_events::get_bits(w, start + 12, 8), before[1],
        ps3_events::get_bits(w, start + 20, 8), int8_t(before[2]), int8_t(before[3]),
        int8_t(ps3_events::get_bits(w, start + 28, 8)), int8_t(ps3_events::get_bits(w, start + 36, 8)));
}
bool player_info_map(uint32_t *w, uint32_t start, uint32_t limit, bool to_ps3, const char *dir) {
    if (start > limit || limit - start < 44) return false;
    const uint32_t before[4] = {ps3_events::get_bits(w, start + 12, 8), ps3_events::get_bits(w, start + 20, 8),
                                ps3_events::get_bits(w, start + 28, 8), ps3_events::get_bits(w, start + 36, 8)};
    const Maps m = current_maps();
    const bool ok = ps3_events::map_player_info(
        w, start, limit, [&](uint32_t i, int side) { return to_ps3 ? m.skins.to_ps3(i, side) : m.skins.to_pc(i, side); },
        [&](uint32_t b) { return to_ps3 ? m.boosters.to_ps3(b) : m.boosters.to_pc(b); });
    if (ok) log_player_info(dir, w, start, before);
    return ok;
}
U2MP_GUEST void write_player_info(void *ev, BitStream *bs) {
    const uint32_t start = bs->bits;
    g_game[45].write(ev, bs);
    if (ps3_form::active) note(45, true, player_info_map(bs->data, start, bs->bits, true, "to a PS3"));
}
U2MP_GUEST void read_player_info(void *ev, BitStream *bs) {
    if (ps3_form::active) note(45, false, player_info_map(bs->data, bs->bits, bs->max_bits, false, "from a PS3"));
    g_game[45].read(ev, bs);
}

// ---- install -----------------------------------------------------------------------------------------------------

struct Hook {
    int type;
    const char *name;
    uint64_t read, write, apply;   // the game's slots 2, 3, 4 (FUNCTIONS-MATCH-GAMEPLAY.md section 7)
    Serialize my_read, my_write;
    Apply my_apply;
};
const Hook kHooks[] = {
    {2, "LoadLevel", 0x63bad0, 0x63b760, 0x63b6b0, nullptr, nullptr, apply_load_level},
    {7, "EmitProjectileBullet", 0x62c6e0, 0x62c340, 0x62b9d0, read_bullet, write_bullet, nullptr},
    {12, "CharacterMove", 0x6398a0, 0x6387f0, 0x6382d0, read_move, write_move, apply_move},
    {16, "KillInfoClient", 0x634490, 0x633ef0, 0x633cb0, read_kill16, write_kill16, apply_kill16},
    {17, "KillInfo", 0x6335b0, 0x632f80, 0x632d50, read_kill17, write_kill17, apply_kill17},
    {18, "AssignTeam", 0x6328a0, 0x632340, 0x632110, read_assign_team, write_assign_team, nullptr},
    {24, "AddDroppedPickupClient", 0x6255a0, 0x6251a0, 0x624fb0, read_pickup24, write_pickup24, nullptr},
    {25, "AddDroppedPickup", 0x624cc0, 0x6248c0, 0x6242f0, read_pickup25, write_pickup25, nullptr},
    {43, "NpcChangeOwnership", 0x620080, 0x61ff60, 0x61fe10, read_ownership, nullptr, nullptr},
    {45, "PlayerInfo", 0x62e780, 0x62e260, 0x62e090, read_player_info, write_player_info, nullptr},
    {46, "Message", 0x62de90, 0x62dd40, 0x62dc50, read_message, nullptr, apply_message},
    {64, "PlayerDeath", 0x61cfd0, 0x61cd60, 0x61cb50, read_death, write_death, nullptr},
};

// The event vtable whose Read and Write slots hold the game's functions (vtables lie together in the data section).
uint64_t find_vtable(uint64_t read, uint64_t write) {
    const uint64_t base = uint64_t(uintptr_t(image.base));
    for (uint64_t at = kVtablesFrom; at + 0x28 <= kVtablesTo && at + 0x28 <= image.size; at += 8)
        if (*image.at<uint64_t>(at + 0x10) == base + read && *image.at<uint64_t>(at + 0x18) == base + write) return at;
    return 0;
}

}  // namespace

bool ps3_load_level_refused(int32_t &index) {
    if (!g_load_level_refused.exchange(false)) return false;
    index = g_load_level_index.load();
    return true;
}

void ps3_mark_net_thread() {
    const std::thread::id me = std::this_thread::get_id();
    if (g_net_thread.load(std::memory_order_relaxed) != me) g_net_thread.store(me);
}

int32_t net_game_from_ps3(int32_t ps3_index) { return net_game_map().from_ps3(ps3_index); }
int32_t net_game_to_ps3(int32_t pc_index) { return net_game_map().to_ps3(pc_index); }

void install_ps3_events(int &installed) {
    if (!image.base) return;
    g_pc_anim_form = netanim_phases_installed();
    const uint64_t base = uint64_t(uintptr_t(image.base));
    int hooked = 0;
    for (const Hook &h : kHooks) {
        const uint64_t vt = find_vtable(h.read, h.write);
        if (!vt) {
            log("ps3 events: %s (type %d) vtable not found, left alone", h.name, h.type);
            continue;
        }
        uint64_t *slot = image.at<uint64_t>(vt + 0x10);   // slots 2, 3, 4
        if (h.my_apply && slot[2] != base + h.apply) {
            log("ps3 events: %s (type %d) Apply is not 0x%llx, left alone", h.name, h.type, (unsigned long long)h.apply);
            continue;
        }
        GameSlots &g = g_game[h.type];
        if (h.my_read) g.read = reinterpret_cast<Serialize>(slot[0]), slot[0] = uint64_t(uintptr_t(h.my_read));
        if (h.my_write) g.write = reinterpret_cast<Serialize>(slot[1]), slot[1] = uint64_t(uintptr_t(h.my_write));
        if (h.my_apply) g.apply = reinterpret_cast<Apply>(slot[2]), slot[2] = uint64_t(uintptr_t(h.my_apply));
        ++hooked;
    }
    installed += hooked;
    log("ps3 events: %d of %zu event types wrapped for PS3 peers", hooked, sizeof kHooks / sizeof kHooks[0]);
    if (g_game[43].read) log("ps3 events: NpcChangeOwnership from a PS3: its u32 is read before the game's Read");
    if (g_game[12].apply && g_game[16].apply && g_game[17].apply && g_game[46].apply)
        log("ps3 events: guards on PS3 packets: CharacterMove blob <= %u bits, KillInfo entries <= %u, Message size < "
            "0x%x and within the packet",
            ps3_events::kMoveBlobRoomBits, ps3_events::kKillEntryRoom, ps3_events::kMessageSizeLimit);
    else
        log("ps3 events: guards on PS3 packets: not all of types 12, 16, 17, 46 wrapped: those not wrapped are unguarded");
    log("ps3 anim: player and object (co-op enemy) anims cross as the same (slot, index) of the character's own groups "
        "where the group matches the PS3's tables%s; PC anim form %s",
        is_ret_stub(kGroupOfSlot) ? " (group resolver missing: types 7 / 64 send no anim)" : "",
        g_pc_anim_form ? "10-bit phases" : "unknown (netanim off): only the blob header crosses to a PS3");
}

}  // namespace u2mp
