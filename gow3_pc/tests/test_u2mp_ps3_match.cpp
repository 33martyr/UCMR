// u2mp PS3 match start rules (gow3_pc/src/u2mp/ps3_match.h; u2mp/docs/spec/crossplay-ps3.md section 11): the net game
// map over the bound table, the content flags in the member data, the Start Match content check with a PS3 in the
// party, the 0x104 and presence indexes through the map. Build: ninja -C gow3_pc/out/gpu u2mp-ps3-match-test. No game
// needed.
#include "../src/u2mp/presence_block.h"
#include "../src/u2mp/ps3_match.h"
#include "../src/u2mp/ps3_session.h"

#include <cstdio>
#include <cstring>
#include <vector>

namespace pm = u2mp::ps3_match;
namespace ps = u2mp::ps3_session;
using Refusal = pm::Refusal;

static int failures = 0, checks = 0;

static void check(bool ok, const char *what) {
    ++checks;
    if (!ok) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

// A PS4-like bound table: `count` records on 25 levels, game types 0..12, distinct ids.
static const std::vector<uint32_t> kLevels = [] {
    std::vector<uint32_t> l;
    for (uint32_t i = 0; i < 25; ++i) l.push_back(0xbc4f0000u + i);
    return l;
}();
static std::vector<pm::NetGameRecord> table(int32_t count) {
    std::vector<pm::NetGameRecord> r;
    for (int32_t i = 0; i < count && i < pm::kSharedNetGames; ++i)
        r.push_back({0x61da0000u + uint32_t(i), kLevels[size_t(i) % kLevels.size()], i % 13});
    return r;
}

static void test_net_game_map() {
    // The PC table: 284 fixed records (crossplay-ps3.md 11.1).
    const pm::NetGameMap m = pm::build_net_game_map(284, table(284), kLevels);
    check(m.checked && m.shared == 284 && m.bad == -1, "284 fixed records: checked, 0..283 shared");
    bool identity = true, back = true;
    for (int32_t i = 0; i < 284; ++i) {
        identity = identity && m.from_ps3(i) == i;
        back = back && m.to_ps3(m.from_ps3(i)) == i;
    }
    check(identity, "PS3 index 0..283 -> the same PC index");
    check(back, "every PC index maps back to exactly the PS3 index it came from (no two PS3 indexes on one PC index)");
    bool none = true;
    for (int32_t i = 284; i < 403; ++i) none = none && m.from_ps3(i) == -1;
    check(none, "PS3 index 284..402 (server-only records) -> none");
    check(m.from_ps3(300) == -1, "V4: LoadLevel index 300 -> refused");
    check(m.from_ps3(63) == 63 && m.from_ps3(36) == 36 && m.from_ps3(213) == 213, "V1..V3 indexes 63 / 36 / 213 kept");
    check(m.from_ps3(-1) == -1 && m.to_ps3(-1) == -1, "-1 (no game) stays -1");

    // A shorter or longer bound table.
    const pm::NetGameMap short_map = pm::build_net_game_map(150, table(150), kLevels);
    check(short_map.checked && short_map.from_ps3(149) == 149 && short_map.from_ps3(200) == -1,
          "150 PC records: 0..149 shared, 200 none");
    const pm::NetGameMap long_map = pm::build_net_game_map(403, table(403), kLevels);
    check(long_map.checked && long_map.shared == 284 && long_map.from_ps3(300) == -1 && long_map.to_ps3(300) == -1,
          "a 403-record bound table: still only 0..283 shared");
    check(pm::build_net_game_map(0, {}, kLevels).from_ps3(0) == -1, "no table: nothing shared");

    // The variable-size import conversion read with the 0x90 stride: garbage from record 1 on -> identity fallback.
    std::vector<pm::NetGameRecord> broken = table(284);
    broken[1] = {0x00000000u, 0x44960000u, 0x40490000};
    const pm::NetGameMap fb = pm::build_net_game_map(284, broken, kLevels);
    check(!fb.checked && fb.bad == 1 && fb.shared == 284 && fb.from_ps3(63) == 63 && fb.from_ps3(300) == -1,
          "not a fixed 0x90 table: fallback identity 0..283, record 1 named");
    std::vector<pm::NetGameRecord> dup = table(284);
    dup[200].id = dup[10].id;
    check(pm::build_net_game_map(284, dup, kLevels).bad == 200, "a repeated record id fails the check");
    std::vector<pm::NetGameRecord> nolevel = table(284);
    nolevel[5].level = 0x12345678u;
    check(pm::build_net_game_map(284, nolevel, kLevels).bad == 5, "a level the level table lacks fails the check");
    std::vector<pm::NetGameRecord> badtype = table(284);
    badtype[7].type = 13;
    check(pm::build_net_game_map(284, badtype, kLevels).bad == 7, "a game type past 12 fails the check");
    const pm::NetGameMap few = pm::build_net_game_map(284, table(100), kLevels);
    check(!few.checked && few.bad == -1 && few.from_ps3(50) == 50, "records not all readable: fallback, bad -1");
}

static void test_lobby_and_presence() {
    const pm::NetGameMap m = pm::build_net_game_map(284, table(284), kLevels);
    // 0x104 from a PS3 leader: word [1] 0000012c (300) -> no PC record, nothing applied; 00000024 -> 36.
    ps::LobbyState s;
    s.mode = 2;
    s.net_game = 300;
    ps::LobbyState r;
    std::vector<uint8_t> p = ps::lobby_state(s);
    check(p[4] == 0 && p[5] == 0 && p[6] == 0x01 && p[7] == 0x2c, "0x104 word [1] 0000012c");
    check(ps::parse_lobby_state(p.data(), p.size(), r) && m.from_ps3(r.net_game) == -1, "0x104 net game 300: no SetNetGame");
    s.net_game = m.to_ps3(36);
    p = ps::lobby_state(s);
    check(p[7] == 0x24 && ps::parse_lobby_state(p.data(), p.size(), r) && m.from_ps3(r.net_game) == 36,
          "0x104 index 36 both ways");

    // Presence +0x14 (R8): written in the PS3 numbering, a PS3 friend's unmapped index shows nothing.
    namespace pres = u2mp::presence;
    pres::Block b;
    b.net_game = m.to_ps3(63);
    uint8_t out[pres::kBlockSize];
    pres::encode(b, out);
    check(out[0x14] == 0 && out[0x15] == 0 && out[0x16] == 0 && out[0x17] == 63, "presence +0x14 = 0000003f for index 63");
    b.net_game = 300;
    pres::encode(b, out);
    pres::Block in;
    check(pres::decode(out, sizeof out, in) && in.net_game == 300 && m.from_ps3(in.net_game) == -1,
          "a PS3 friend's net game 300: nothing shown");
}

static void test_content() {
    // Member data +19 (11.2).
    uint8_t bin[48] = {};
    u2mp::presence::put_member_party(bin, 0x0000000500000012ull);
    bin[pm::kMemberContentAt] = 5;
    check(pm::member_content(bin, sizeof bin) == 5, "member data +19 read");
    check(pm::member_content(bin, 19) == -1 && pm::member_content(nullptr, 48) == -1, "short member data: -1");
    check(pm::party_content(7, {1, -1}) == 1 && pm::party_content(7, {7, 3}) == 3 && pm::party_content(5, {}) == 5,
          "party flags: AND, a member that did not say is skipped");

    // The PS3 encoding (crossplay-ps3.md 11.2): bit 0 = map pack 1, bit 1 = map pack 2, the base game has no bit; dlc_packs() >> 1.
    check(pm::ps3_flags(7) == 3 && pm::ps3_flags(3) == 1 && pm::ps3_flags(5) == 2 && pm::ps3_flags(1) == 0,
          "dlc_packs -> PS3 flags: both packs 3, pack 1 only 1, pack 2 only 2, base only 0");
    check(pm::kNoPack == 0, "a PS3 that published nothing counts as no pack");

    // Start Match vectors (PS3 encoding, crossplay-ps3.md 11.3): party {PC 0x3, PS3 0x0}.
    const uint32_t pc = 3, all = pm::party_content(pc, {0});
    check(pm::content_check(2, 0, pc, all) == Refusal::Member, "index 213 (co-op arena, base map, content 2): member box");
    check(pm::content_check(0, 1, pc, all) == Refusal::Member, "a Ruins game (map pack 1): member box, no base-Ruins exception");
    check(pm::content_check(0, 0, pc, all) == Refusal::None, "index 63 (base map, no content value): allowed");
    check(pm::content_check(0, 2, pc, all) == Refusal::Member, "a map pack 2 map: member box");
    // This PC lacks it: its own box first, before the party's.
    check(pm::content_check(2, 0, 1, 1) == Refusal::ThisPcPack2, "PC 0x1 alone, index 213 (content 2): 0x2341ea7b, not 0x0e39fdf3");
    check(pm::content_check(0, 1, 2, 2) == Refusal::ThisPcPack1, "PC 0x2, a facility game (pack 1): 0x0e39fdf3");
    check(pm::content_check(0, 2, 1, 1) == Refusal::ThisPcPack2, "PC 0x1, a map pack 2 map: 0x2341ea7b");
    check(pm::content_check(0, 1, 0, 0) == Refusal::ThisPcPack1, "Ruins on a PC without map pack 1: refused (PS3 rule)");
    // Content first, then the map: a co-op arena on a map pack 1 map with this PC lacking both names the content.
    check(pm::content_check(2, 1, 0, 0) == Refusal::ThisPcPack2, "the content value is checked before the map's pack");
    // Allowed.
    check(pm::content_check(2, 1, 3, 3) == Refusal::None, "everyone has everything: allowed");
    check(pm::content_check(2, 0, 2, 2) == Refusal::None, "co-op arena with map pack 2 everywhere: allowed");
    check(pm::content_check(0, 1, 1, pm::party_content(1, {1, 3})) == Refusal::None, "Ruins with map pack 1 everywhere: allowed");
    check(pm::content_check(0, 0, 0, 0) == Refusal::None, "base map, nobody has a pack: allowed");
    check(pm::content_check(0, -1, 0, 0) == Refusal::None, "map not in the level table (pack -1): no pack test");
    check(pm::content_check(3, 0, 1, 1) == Refusal::None, "a value with two bits needs either (mask, not all bits)");
}

int main() {
    test_net_game_map();
    test_lobby_and_presence();
    test_content();
    if (failures) {
        std::printf("%d of %d checks FAILED\n", failures, checks);
        return 1;
    }
    std::printf("u2mp ps3 match: all %d checks passed\n", checks);
    return 0;
}
