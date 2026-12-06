// u2mp PS3 event forms: game-free rules that turn the PC form of a few net events into the form a PS3 (Uncharted 2
// 1.10 on RPCS3) sends and reads, and back (u2mp/docs/spec/crossplay-ps3-events.md section 2,
// crossplay-ps3.md section 11).
//
// The game's own Write and Read keep running; these rules only move, insert or translate bits around them, and only
// while u2mp::ps3_form::active says the call is for a PS3 peer (ps3_convert.cpp). Between PCs nothing here runs.
// Bits are the stream's logical bits: bit n in word n / 32 under 0x80000000 >> (n % 32) (bitstream.h).
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

#include "bitstream.h"

namespace u2mp::ps3_events {

// ---- bits ---------------------------------------------------------------------------------------------------------

// The n (0..32) bits at pos, first bit highest.
inline uint32_t get_bits(const uint32_t *w, uint32_t pos, unsigned n) {
    uint32_t v = 0;
    for (unsigned i = 0; i < n; ++i) {
        const uint32_t p = pos + i;
        v = (v << 1) | ((w[p >> 5] >> (31 - (p & 31))) & 1u);
    }
    return v;
}

// Sets exactly the n (0..32) bits at pos to the low n bits of v; every other bit stays.
inline void put_bits(uint32_t *w, uint32_t pos, uint32_t v, unsigned n) {
    for (unsigned i = 0; i < n; ++i) {
        const uint32_t p = pos + i, mask = 0x80000000u >> (p & 31);
        if ((v >> (n - 1 - i)) & 1u) w[p >> 5] |= mask;
        else w[p >> 5] &= ~mask;
    }
}

// A growing bit string in the same order.
struct Bits {
    std::vector<uint32_t> w;
    uint32_t n = 0;

    void push(uint32_t v, unsigned k) {
        for (unsigned i = 0; i < k; ++i) {
            if ((n >> 5) >= w.size()) w.push_back(0);
            put_bits(w.data(), n, (v >> (k - 1 - i)) & 1u, 1);
            ++n;
        }
    }
    void copy(const uint32_t *src, uint32_t pos, uint32_t count) {
        for (uint32_t i = 0; i < count; ++i) push(get_bits(src, pos + i, 1), 1);
    }
    void append(const Bits &b) { copy(b.w.data(), 0, b.n); }
    uint32_t get(uint32_t pos, unsigned k) const { return get_bits(w.data(), pos, k); }   // pos + k <= n
};

// Reads fields up to `end`; once one does not fit, ok turns false and every later take gives 0.
struct Cursor {
    const uint32_t *w;
    uint32_t pos;
    uint32_t end;
    bool ok = true;

    uint32_t take(unsigned k) {
        if (!ok || pos > end || k > end - pos) {
            ok = false;
            return 0;
        }
        const uint32_t v = get_bits(w, pos, k);
        pos += k;
        return v;
    }
};

// Wire codes shared by many events (crossplay-ps3-events.md section 2).
inline void skip_position(Cursor &c) { c.take(18), c.take(18), c.take(18); }
inline void skip_locator(Cursor &c) {
    skip_position(c);
    for (int i = 0; i < 4; ++i)
        if (c.take(1)) c.take(13);
}

// Replaces the bits [from, to) of a written stream (cursor bs.bits) by `with`; the bits after `to` move along and
// the rest of the new last word is cleared, as the game's writer leaves it. When the stream gets shorter, every bit
// up to the end of the old last word is cleared too (a later write that starts on a word boundary ORs into the word).
// False, and nothing changed, when the range is not inside the written bits or the result passes max_bits.
inline bool replace(BitStream &bs, uint32_t from, uint32_t to, const Bits &with) {
    const uint32_t end = bs.bits;
    if (from > to || to > end || end > bs.max_bits) return false;
    const uint64_t grown = uint64_t(end) - (to - from) + with.n;
    if (grown > bs.max_bits) return false;
    const uint32_t new_end = uint32_t(grown);
    Bits tail;
    tail.copy(bs.data, to, end - to);
    for (uint32_t i = 0; i < with.n; ++i) put_bits(bs.data, from + i, with.get(i, 1), 1);
    for (uint32_t i = 0; i < tail.n; ++i) put_bits(bs.data, from + with.n + i, tail.get(i, 1), 1);
    const uint32_t last = new_end > end ? new_end : end;
    const uint32_t clear_to = (last + 31u) & ~31u;
    for (uint32_t p = new_end; p < clear_to; ++p) put_bits(bs.data, p, 0, 1);
    bs.bits = new_end;
    return true;
}

// Puts the bits [mid, end) in front of [from, mid) (same length, nothing else moves).
inline void move_front(uint32_t *w, uint32_t from, uint32_t mid, uint32_t end) {
    Bits keep;
    keep.copy(w, mid, end - mid);
    keep.copy(w, from, mid - from);
    for (uint32_t i = 0; i < keep.n; ++i) put_bits(w, from + i, keep.get(i, 1), 1);
}

// ---- which events a PS3 may get (R2) --------------------------------------------------------------------------------

// A PS3 drops the rest of a packet at an event type it does not know: 62 and every type from 80 on (F3).
inline bool may_send(int type) { return type >= 0 && type < 80 && type != 62; }

// ---- weapon numbers (R10) -------------------------------------------------------------------------------------------

constexpr uint32_t kLastWeapon = 45;
// A 6-bit weapon number above 45 reads as 0 (no weapon) on a PS3; the PC's table lookup has no bound check.
inline uint32_t clamp_weapon(uint32_t number) { return number > kLastWeapon ? 0 : number; }
inline void clamp_weapon_at(uint32_t *w, uint32_t pos) { put_bits(w, pos, clamp_weapon(get_bits(w, pos, 6)), 6); }

// ---- 8 EmitGrenade (T8, R3) -----------------------------------------------------------------------------------------

// After the game's Write (cursor right after the 6-bit weapon number): the PS3 has the settings id in front of it.
inline bool grenade_to_ps3(BitStream &bs, uint32_t settings) {
    if (bs.bits < 6) return false;
    Bits s;
    s.push(settings, 32);
    return replace(bs, bs.bits - 6, bs.bits - 6, s);
}

// Before the game's Read (cursor at the payload): weapon number back in front of the settings id, the order of the
// PC form (the PC reads the settings id as the word it appends), weapon number clamped. False: does not fit, unchanged.
inline bool grenade_from_ps3(BitStream &bs) {
    Cursor c{bs.data, bs.bits, bs.max_bits};
    const uint32_t sel = c.take(1);
    c.take(sel ? 12 : 32);
    c.take(1), c.take(32), c.take(32), c.take(32);
    skip_position(c);
    const uint32_t at = c.pos;
    c.take(32), c.take(6);
    if (!c.ok) return false;
    move_front(bs.data, at, at + 32, at + 38);
    clamp_weapon_at(bs.data, at);
    return true;
}

// ---- 9 GrenadeExplode (T9, R4) --------------------------------------------------------------------------------------

// End of the selector-chosen 12 / 32-bit id that opens the payload at `start`.
inline uint32_t after_id(const uint32_t *w, uint32_t start) { return start + 1 + (get_bits(w, start, 1) ? 12 : 32); }

// After the game's Write (payload from `start`, without the PC's three appended words): attack word and settings id
// go right after the id.
inline bool explode_to_ps3(BitStream &bs, uint32_t start, uint32_t attack, uint32_t settings) {
    if (start >= bs.bits) return false;
    const uint32_t at = after_id(bs.data, start);
    if (at > bs.bits) return false;
    Bits b;
    b.push(attack, 32);
    b.push(settings, 32);
    return replace(bs, at, at, b);
}

// Before the game's Read: attack word and settings id moved behind the 11-bit time, where the PC reads its first two
// appended words; the PC-only third word (raw time) is absent, the game's own time field stays. Weapon clamped.
inline bool explode_from_ps3(BitStream &bs) {
    Cursor c{bs.data, bs.bits, bs.max_bits};
    const uint32_t sel = c.take(1);
    c.take(sel ? 12 : 32);
    const uint32_t at = c.pos;
    c.take(32), c.take(32), c.take(6);
    skip_position(c);
    const uint32_t a = c.take(4);
    for (uint32_t i = 0; i < a && c.ok; ++i) c.take(12), c.take(32), c.take(2);
    const uint32_t b = c.take(4);
    for (uint32_t i = 0; i < b && c.ok; ++i) c.take(32), c.take(32), c.take(2);
    c.take(11);
    if (!c.ok) return false;
    move_front(bs.data, at, at + 64, c.pos);
    clamp_weapon_at(bs.data, at);
    return true;
}

// ---- 16 KillInfoClient / 17 KillInfo (T16, R6) ----------------------------------------------------------------------

// The PS3 adds a trailing word when flag bit 1 (the victim's id width) is 0; the 7-bit flags open the payload.
inline bool kill_info_has_trailer(const uint32_t *w, uint32_t start) { return (get_bits(w, start, 7) & 2u) == 0; }

// ---- guards on a PS3's packets (crossplay-ps3-events.md section 5) ---------------------------------------------------
// The game's Reads of types 12, 16, 17 and 46 take a count or a size from the wire and write that much into a fixed room
// (or allocate it) without a bound. Before the game's Read runs for a PS3 peer the value is peeked here, the way the
// game would read it: bits at or past `limit` are 0 (the receive buffer has zeroed words after the packet).

// The n (0..32) bits at pos; those at or past `limit` read as 0.
inline uint32_t peek_bits(const uint32_t *w, uint32_t pos, unsigned n, uint32_t limit) {
    uint32_t v = 0;
    for (unsigned i = 0; i < n; ++i) {
        const uint64_t p = uint64_t(pos) + i;
        v = (v << 1) | (p < limit ? get_bits(w, uint32_t(p), 1) : 0u);
    }
    return v;
}

constexpr uint32_t kKillEntryRoom = 8;               // 16 / 17: the event holds 8 entries
constexpr uint32_t kMoveBlobRoomBits = 172 * 8;      // 12: the event's blob room (1376 bits; game senders use 1360)
constexpr uint32_t kMessageSizeLimit = 0x1fc;        // 46: a PS3 mailbox refuses size + 4 >= 0x200

// 16 / 17 (T16): flags 7, U32, killer id and victim id (12 bits when flag bit 0 / 1 is set, else 32), weapon 6, two
// positions, the type-17 byte, the extension (1 bit, 7 more when set), then the 7-bit entry count. True when the count
// fits the event's room.
inline bool kill_info_count_ok(const uint32_t *w, uint32_t start, uint32_t limit, bool type17, uint32_t &count) {
    const uint32_t flags = peek_bits(w, start, 7, limit);
    uint64_t at = uint64_t(start) + 7 + 32 + ((flags & 1u) ? 12 : 32) + ((flags & 2u) ? 12 : 32) + 6 + 2 * 54 +
                  (type17 ? 8 : 0);
    const bool extension = at < uint64_t(limit) && peek_bits(w, uint32_t(at), 1, limit);
    at += extension ? 8 : 1;
    count = at < uint64_t(limit) ? peek_bits(w, uint32_t(at), 7, limit) : 0;
    return count <= kKillEntryRoom;
}

// 12: the 11-bit blob count follows the 11-bit time. True when it fits the event's blob room.
inline bool move_count_ok(const uint32_t *w, uint32_t start, uint32_t limit, uint32_t &bits) {
    bits = peek_bits(w, start + 11, 11, limit);
    return bits <= kMoveBlobRoomBits;
}

// 46: U32 code, U32 size, size bytes. True when the size is below the PS3's mailbox limit and the bytes are in the
// packet (an empty message always is).
inline bool message_size_ok(const uint32_t *w, uint32_t start, uint32_t limit, uint32_t &size) {
    size = peek_bits(w, start + 32, 32, limit);
    const uint64_t body = uint64_t(start) + 64;
    const uint64_t left = body < limit ? limit - body : 0;
    return size == 0 || (size < kMessageSizeLimit && uint64_t(size) * 8 <= left);
}

// ---- 24 AddDroppedPickupClient / 25 AddDroppedPickup (T24, R7) ------------------------------------------------------

// After the game's Write (its last field is the 1-bit flag): the spawner name id goes in front of that flag.
inline bool dropped_pickup_to_ps3(BitStream &bs, uint32_t spawner) {
    if (bs.bits < 1) return false;
    Bits s;
    s.push(spawner, 32);
    return replace(bs, bs.bits - 1, bs.bits - 1, s);
}

// Before the game's Read: the last flag moved in front of the spawner id, which then follows the PC payload.
inline bool dropped_pickup_from_ps3(BitStream &bs) {
    Cursor c{bs.data, bs.bits, bs.max_bits};
    c.take(12), c.take(32), c.take(6), c.take(32);
    skip_locator(c);
    c.take(1), c.take(11);
    const uint32_t at = c.pos;
    c.take(32), c.take(1);
    if (!c.ok) return false;
    move_front(bs.data, at, at + 32, at + 33);
    return true;
}

// ---- index tables: skins (type 45), boosters (types 18, 45), net games (type 2) -------------------------------------

// Ids of a table in record order; side 0 hero, 1 villain (skins only).
struct TableIds {
    std::vector<uint32_t> id;
    std::vector<uint8_t> side;
};

// Record i of `from` -> the first record of `to` with the same id; -1 when `to` has none.
inline std::vector<int32_t> map_by_id(const TableIds &from, const TableIds &to) {
    std::vector<int32_t> out(from.id.size(), -1);
    for (size_t i = 0; i < from.id.size(); ++i)
        for (size_t j = 0; j < to.id.size(); ++j)
            if (from.id[i] != 0 && to.id[j] == from.id[i]) {
                out[i] = int32_t(j);
                break;
            }
    return out;
}

inline int32_t first_with_id(const TableIds &t, uint32_t id, int32_t fallback) {
    for (size_t j = 0; j < t.id.size(); ++j)
        if (t.id[j] == id) return int32_t(j);
    return fallback;
}

// The side defaults (crossplay-ps3.md section 11): PS3 0 / PC 0 hero Drake, PS3 18 / PC 1 villain.
constexpr uint32_t kHeroDefaultSkin = 0xb095d270u, kVillainDefaultSkin = 0xd563941au;

// Skin positions both ways. A skin the other side lacks becomes that side's default of the field's side.
struct SkinMaps {
    std::vector<int32_t> pc_to_ps3, ps3_to_pc;
    int32_t ps3_default[2] = {0, 18};
    int32_t pc_default[2] = {0, 1};

    void build(const TableIds &pc, const TableIds &ps3) {
        pc_to_ps3 = map_by_id(pc, ps3);
        ps3_to_pc = map_by_id(ps3, pc);
        ps3_default[0] = first_with_id(ps3, kHeroDefaultSkin, 0);
        ps3_default[1] = first_with_id(ps3, kVillainDefaultSkin, 18);
        pc_default[0] = first_with_id(pc, kHeroDefaultSkin, 0);
        pc_default[1] = first_with_id(pc, kVillainDefaultSkin, 1);
    }
    static uint32_t pick(const std::vector<int32_t> &map, uint32_t index, int32_t fallback) {
        return uint32_t(index < map.size() && map[index] >= 0 ? map[index] : fallback) & 0xffu;
    }
    // side: 0 for the hero field, 1 for the villain field.
    uint32_t to_ps3(uint32_t index, int side) const { return pick(pc_to_ps3, index, ps3_default[side & 1]); }
    uint32_t to_pc(uint32_t index, int side) const { return pick(ps3_to_pc, index, pc_default[side & 1]); }
};

// Booster positions both ways (signed 8 bits, -1 = none). Unknown ids become -1 (R7).
struct BoosterMaps {
    std::vector<int32_t> pc_to_ps3, ps3_to_pc;

    void build(const TableIds &pc, const TableIds &ps3) {
        pc_to_ps3 = map_by_id(pc, ps3);
        ps3_to_pc = map_by_id(ps3, pc);
    }
    bool identity() const {
        for (size_t i = 0; i < pc_to_ps3.size(); ++i)
            if (pc_to_ps3[i] != int32_t(i)) return false;
        return pc_to_ps3.size() == ps3_to_pc.size();
    }
    static uint32_t pick(const std::vector<int32_t> &map, uint32_t byte) {
        if (byte == 0xff || byte >= map.size() || map[byte] < 0) return 0xff;
        return uint32_t(map[byte]) & 0xffu;
    }
    uint32_t to_ps3(uint32_t byte) const { return pick(pc_to_ps3, byte); }
    uint32_t to_pc(uint32_t byte) const { return pick(ps3_to_pc, byte); }
};

// 45 PlayerInfo (T45): net id 12, hero 8, villain 8, booster 8, booster 8, then fields without a table. Translates
// the four index bytes in place at `start`. False when they do not lie below `limit`.
template <typename Skin, typename Booster>
bool map_player_info(uint32_t *w, uint32_t start, uint32_t limit, Skin skin, Booster booster) {
    if (start > limit || limit - start < 44) return false;
    put_bits(w, start + 12, skin(get_bits(w, start + 12, 8), 0), 8);
    put_bits(w, start + 20, skin(get_bits(w, start + 20, 8), 1), 8);
    put_bits(w, start + 28, booster(get_bits(w, start + 28, 8)), 8);
    put_bits(w, start + 36, booster(get_bits(w, start + 36, 8)), 8);
    return true;
}

// 18 AssignTeam: 4-bit count; per entry U32, U32, U32, 288-bit blob, booster 8, booster 8, byte 8, U32, U32 (472
// bits). Translates both booster bytes of every entry in place (R13; the third byte passes as is).
constexpr uint32_t kAssignTeamEntryBits = 3 * 32 + 288 + 3 * 8 + 2 * 32;
template <typename Booster> bool map_assign_team(uint32_t *w, uint32_t start, uint32_t limit, Booster booster) {
    if (start > limit || limit - start < 4) return false;
    const uint32_t count = get_bits(w, start, 4);
    if (uint64_t(limit - start - 4) < uint64_t(count) * kAssignTeamEntryBits) return false;
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t at = start + 4 + i * kAssignTeamEntryBits + 3 * 32 + 288;
        put_bits(w, at, booster(get_bits(w, at, 8)), 8);
        put_bits(w, at + 8, booster(get_bits(w, at + 8, 8)), 8);
    }
    return true;
}

// 2 LoadLevel: its index goes through the one net game map (ps3_match.h, crossplay-ps3.md 11.1).

// ---- the zeroed words after a PS3 packet (crossplay-ps3-events.md section 5) ----------------------------------------
// The game's unpack has no end-of-stream test: an event cut by the packet's end is read on past it, then the relay bit
// and the next "more" bit. Zero bits there make every count 0 and end the lists. The longest read one event can start
// with a count still in the packet, with the guards above holding: AssignTeam, 4 + 15 x 472 = 7084 bits (types 12, 16,
// 17 and 46 are bounded by the guards); then at most a relay list (1 + 1 + 4 + 15 x 16) and the two end bits.
constexpr uint32_t kLargestEventBits = 4 + 15 * kAssignTeamEntryBits;
constexpr uint32_t kUnpackSpareBits = 8192;   // 256 zero words after every received PS3 packet
static_assert(kUnpackSpareBits >= kLargestEventBits + 1 + 1 + 4 + 15 * 16 + 2, "spare words cover one event's read");
static_assert(kUnpackSpareBits % 32 == 0, "whole words");

}  // namespace u2mp::ps3_events
