// u2mp PS3 match start: game-free rules for what a custom game with a PS3 player (Uncharted 2 GOTY 1.10 on RPCS3)
// starts with: the net game index both sides name, the content check before the countdown, and the content flags a
// PC puts into its room member data (u2mp/docs/spec/crossplay-ps3.md section 11).
//
// Glue: ps3_convert.cpp builds the one net game map every user asks (net_game_from_ps3 / net_game_to_ps3 in
// u2mp_internal.h), session.cpp runs the content check and the refused-LoadLevel exit, online.cpp writes and reads
// the member data byte and the presence index. Nothing here runs between PCs only.
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace u2mp::ps3_match {

// ---- 11.1 net game index ----------------------------------------------------------------------------------------
// The PC's `*net-games*` (PS4 data, records of 0x90 bytes) is, record for record and in the same order, the first 284
// records of every PS3 net-patch9 seen: PS3 index i and PC index i name the same game for i < 284; the PS3 records
// from 284 on are on levels no PC has.
constexpr int32_t kSharedNetGames = 284;
constexpr int32_t kGameTypes = 13;   // game type numbers 0..12, equal on both

// The words of one bound PC record the run-time check reads: id (+0), level id (+4), game type (+0xc).
struct NetGameRecord {
    uint32_t id = 0;
    uint32_t level = 0;
    int32_t type = -1;
};

struct NetGameMap {
    int32_t shared = 0;     // indexes 0..shared-1 are the same game on both sides
    bool checked = false;   // the bound table passed the fixed-record check; false: identity as a fallback
    int32_t bad = -1;       // fallback: the first record that failed the check (-1: the table was too short)

    // A PS3 index -> the PC index of the same game; -1 when this PC has no record for it.
    int32_t from_ps3(int32_t ps3) const { return ps3 >= 0 && ps3 < shared ? ps3 : -1; }
    // A PC index -> the index a PS3 names the same game by; -1 for none (a PC never lists one).
    int32_t to_ps3(int32_t pc) const { return pc >= 0 && pc < shared ? pc : -1; }
};

// The map over the bound table: `count` its record count, `records` its first min(count, 284) records read with the
// 0x90 stride, `levels` the level ids of the level table. The check: every record has a non-zero id, no id repeats,
// its level is in the level table and its game type is 0..12. A table that fails it is not a fixed-record table (the
// variable-size import conversion, read with the 0x90 stride, fails from record 1 on): identity is kept as the
// fallback and the caller logs it.
inline NetGameMap build_net_game_map(int32_t count, const std::vector<NetGameRecord> &records,
                                     const std::vector<uint32_t> &levels) {
    NetGameMap m;
    m.shared = count < 0 ? 0 : count < kSharedNetGames ? count : kSharedNetGames;
    if (records.size() < size_t(m.shared)) return m;   // bad = -1: not all records could be read
    for (int32_t i = 0; i < m.shared; ++i) {
        const NetGameRecord &r = records[size_t(i)];
        bool ok = r.id != 0 && r.type >= 0 && r.type < kGameTypes;
        for (int32_t k = 0; ok && k < i; ++k) ok = records[size_t(k)].id != r.id;
        bool level = false;
        for (uint32_t l : levels) level = level || l == r.level;
        if (!ok || !level) {
            m.bad = i;
            return m;
        }
    }
    m.checked = true;
    return m;
}

// ---- 11.2 content flags -------------------------------------------------------------------------------------------
// The PS3 content flags: bit 0 = map pack 1 (Facility, the map pack Ruins), bit 1 = map pack 2 (Highrise, Museum); the
// base game has no bit. A PS3 publishes them in its room member data at +19 (one byte); the PC does the same while a
// PS3 is in that room. Our dlc_packs() has bit 0 = base (always), bit 1 = pack 1, bit 2 = pack 2: one shift apart.
constexpr size_t kMemberContentAt = 19;
constexpr uint32_t kNoPack = 0;   // what a PS3 is taken to have while its member data does not say (GOTY: no pack)

// dlc_packs() bits -> the PS3 flags (a PC's own and a PC member's kInfo packs alike).
constexpr uint32_t ps3_flags(uint32_t dlc_packs) { return dlc_packs >> 1; }

// The byte at +19, -1 when the member data is shorter.
inline int member_content(const uint8_t *bin, size_t len) { return bin && len > kMemberContentAt ? bin[kMemberContentAt] : -1; }

// The party's common flags: this PC's ANDed with every member's (-1: a member that did not say, skipped).
inline uint32_t party_content(uint32_t mine, const std::vector<int> &members) {
    uint32_t all = mine;
    for (int f : members)
        if (f >= 0) all &= uint32_t(f);
    return all;
}

// ---- 11.3 Start Match with a PS3 in the party (PC host) ------------------------------------------------------------
// The PS3 order before the countdown, all in the PS3 flags: first the record's content value v (PS4 record +0x8c),
// then the map's pack p (level table +0x10: 0, 1, 2), each used as a mask against the flags: none of its bits in this
// PC's flags -> this PC lacks it (box 0x0e39fdf3 when the value is 1, else 0x2341ea7b); none in the party's common
// flags -> a member lacks it (0x58d7fbb3). 0 needs nothing. No base-Ruins exception. Too many / too few / one team
// follow as without a PS3.
enum class Refusal {
    None,
    ThisPcPack1,   // box 0x0e39fdf3: this PC lacks map pack 1 (value 1)
    ThisPcPack2,   // box 0x2341ea7b: this PC lacks the content (any other value: map pack 2, the co-op arena's 2)
    Member,        // box 0x58d7fbb3: a party member lacks it
};
constexpr Refusal content_test(uint32_t value, uint32_t mine, uint32_t all) {
    if (!value) return Refusal::None;
    if (!(value & mine)) return value == 1 ? Refusal::ThisPcPack1 : Refusal::ThisPcPack2;
    if (!(value & all)) return Refusal::Member;
    return Refusal::None;
}
// pack < 0: the map is not in this PC's level table (nothing to test).
constexpr Refusal content_check(uint32_t content, int32_t pack, uint32_t mine, uint32_t all) {
    const Refusal r = content_test(content, mine, all);
    return r != Refusal::None ? r : content_test(pack > 0 ? uint32_t(pack) : 0, mine, all);
}

}  // namespace u2mp::ps3_match
