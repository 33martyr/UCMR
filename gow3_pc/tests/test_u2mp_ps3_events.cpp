// u2mp PS3 event form tests (gow3_pc/src/u2mp/ps3_events.h, ps3_anim.h). Build: ninja -C gow3_pc/out/gpu
// u2mp-ps3-events-test. Vectors: u2mp/docs/spec/crossplay-ps3-events.md sections 2 to 4 (the anim vectors V1..V4);
// skin and booster maps: crossplay-ps3.md 11.5. No game needed.
#include "../src/u2mp/ps3_anim.h"
#include "../src/u2mp/ps3_anim_groups.h"
#include "../src/u2mp/ps3_events.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <vector>

using namespace u2mp;
using ps3_events::Bits;
using ps3_events::get_bits;

static int failures = 0, checks = 0;

static void check(bool ok, const char *what) {
    ++checks;
    if (!ok) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

// A stream holding the first `bits` bits of `words` (MSB-first u32 values), every later bit zero. Written: cursor at
// `bits`, room 2048. Read (`reader`): cursor 0, limit `bits`, as a received packet.
struct Stream {
    std::vector<uint32_t> w;
    BitStream bs{};
    Stream(std::initializer_list<uint32_t> words, uint32_t bits, bool reader = false) : w(words) {
        w.resize(2048 / 32 + 2, 0);
        for (uint32_t p = bits; p < uint32_t(w.size()) * 32; ++p) ps3_events::put_bits(w.data(), p, 0, 1);
        bs = reader ? BitStream{w.data(), 0, bits, 0} : BitStream{w.data(), bits, 2048, 0};
    }
};

// The first n bits of the stream equal the vector, and every later bit up to the end of that word is 0.
static bool same(const BitStream &bs, std::initializer_list<uint32_t> words, uint32_t n, bool tail_zero = true) {
    std::vector<uint32_t> v(words);
    for (uint32_t p = 0; p < (tail_zero ? (n + 31) / 32 * 32 : n); ++p) {
        const uint32_t want = p < n ? get_bits(v.data(), p, 1) : 0;
        if (get_bits(bs.data, p, 1) != want) return false;
    }
    return true;
}
static bool same_bits(const Bits &a, const Bits &b) {
    if (a.n != b.n) return false;
    for (uint32_t p = 0; p < a.n; ++p)
        if (a.get(p, 1) != b.get(p, 1)) return false;
    return true;
}
static Bits bits_of(std::initializer_list<uint32_t> words, uint32_t n) {
    std::vector<uint32_t> v(words);
    Bits b;
    b.copy(v.data(), 0, n);
    return b;
}

// ---- events ---------------------------------------------------------------------------------------------------------

static void test_grenade() {
    // R3: PC today = the game's 170 bits + the appended settings id; PS3 = settings id before the weapon number.
    Stream pc({0x802c4488, 0xcd10fe00, 0x00010000, 0x00000200, 0x01003fe0, 0x056aaef3, 0x37400000}, 170);
    check(ps3_events::grenade_to_ps3(pc.bs, 0xaabbccdd), "type 8 to PS3 fits");
    check(pc.bs.bits == 202 && same(pc.bs, {0x802c4488, 0xcd10fe00, 0x00010000, 0x00000200, 0x01003fe0, 0x0aabbccd, 0xd5400000}, 202),
          "type 8 to PS3 = the PS3 layout");

    Stream ps3({0x802c4488, 0xcd10fe00, 0x00010000, 0x00000200, 0x01003fe0, 0x0aabbccd, 0xd5400000}, 202, true);
    check(ps3_events::grenade_from_ps3(ps3.bs), "type 8 from PS3 fits");
    check(ps3.bs.bits == 0 && same(ps3.bs, {0x802c4488, 0xcd10fe00, 0x00010000, 0x00000200, 0x01003fe0, 0x056aaef3, 0x37400000}, 202),
          "type 8 from PS3 = the PC form (weapon, then settings)");

    // R10: weapon number 50 reads as 0.
    Stream bad({0x802c4488, 0xcd10fe00, 0x00010000, 0x00000200, 0x01003fe0, 0x0aabbccd, 0xd5400000}, 202, true);
    ps3_events::put_bits(bad.w.data(), 196, 50, 6);
    ps3_events::grenade_from_ps3(bad.bs);
    check(get_bits(bad.w.data(), 164, 6) == 0, "type 8 from PS3: weapon 50 -> 0");
    check(ps3_events::clamp_weapon(21) == 21 && ps3_events::clamp_weapon(45) == 45 && ps3_events::clamp_weapon(46) == 0,
          "weapon clamp keeps 0..45");

    Stream short_ps3({0x802c4488, 0xcd10fe00}, 64, true);
    check(!ps3_events::grenade_from_ps3(short_ps3.bs) && short_ps3.w[0] == 0x802c4488, "type 8 short stream untouched");
}

static void test_explode() {
    // R4: the game's 138 bits (PC today minus its three words) -> PS3 202 bits.
    Stream pc({0x80394000, 0x00000000, 0x00080180, 0x00003200, 0x25804080, 0xc1014181, 0xc20fe000}, 138);
    check(ps3_events::explode_to_ps3(pc.bs, 0, 0x01020304, 0x05060708), "type 9 to PS3 fits");
    check(pc.bs.bits == 202 && same(pc.bs, {0x80380810, 0x18202830, 0x38414000, 0x00000000, 0x00080180, 0x00003200, 0x25800000}, 202),
          "type 9 to PS3 = the PS3 layout");

    Stream ps3({0x80380810, 0x18202830, 0x38414000, 0x00000000, 0x00080180, 0x00003200, 0x25800000}, 202, true);
    check(ps3_events::explode_from_ps3(ps3.bs), "type 9 from PS3 fits");
    // The PC form's first 202 bits: game fields, attack, settings (no raw time word from a PS3).
    check(same(ps3.bs, {0x80394000, 0x00000000, 0x00080180, 0x00003200, 0x25804080, 0xc1014181, 0xc2000000}, 202),
          "type 9 from PS3 = game fields + attack + settings");
}

static void test_kill_info() {
    // R6 type 16: PC 205 bits + trailing word = PS3 237 bits.
    Stream t16({0x02000000, 0x54006246, 0x8acf0280, 0x00000000, 0x00000000, 0x00000000, 0x0006f56d, 0xf7780000}, 205);
    check(ps3_events::kill_info_has_trailer(t16.w.data(), 0), "type 16 flags 1: trailing word");
    Bits word;
    word.push(0xdeadbeef, 32);
    check(ps3_events::replace(t16.bs, 205, 205, word) &&
              same(t16.bs, {0x02000000, 0x54006246, 0x8acf0280, 0x00000000, 0x00000000, 0x00000000, 0x0006f56d, 0xf7780000}, 237),
          "type 16 to PS3 = R6 vector");
    Stream t17({0x02000000, 0x54006246, 0x8acf0280, 0, 0, 0, 0x00100800, 0x0004cef5, 0x6df77800}, 245);
    check(ps3_events::replace(t17.bs, 245, 245, word) && t17.bs.bits == 277 &&
              same(t17.bs, {0x02000000, 0x54006246, 0x8acf0280, 0, 0, 0, 0x00100800, 0x0004cef5, 0x6df77800}, 277),
          "type 17 to PS3 = R6 vector");
    Stream flags3({0x06000000}, 7);
    check(!ps3_events::kill_info_has_trailer(flags3.w.data(), 0), "flags bit 1 set: no trailing word");
}

// crossplay-ps3-events.md section 5: guards on a PS3's packets before the game's Read.
static void test_guards() {
    using ps3_events::put_bits;
    std::vector<uint32_t> w(32, 0);
    put_bits(w.data(), 0, 0xffffffffu, 32);
    put_bits(w.data(), 32, 0xffffffffu, 32);
    check(ps3_events::peek_bits(w.data(), 28, 8, 32) == 0xf0, "peek: bits at or past the limit read 0");
    std::fill(w.begin(), w.end(), 0);

    // 16, flags 1 (killer 12 bits, victim 32): the count follows 197 bits + the 1-bit extension.
    uint32_t count = 0;
    put_bits(w.data(), 0, 1, 7);
    put_bits(w.data(), 198, 8, 7);
    check(ps3_events::kill_info_count_ok(w.data(), 0, 400, false, count) && count == 8, "type 16: 8 entries fit");
    put_bits(w.data(), 198, 9, 7);
    check(!ps3_events::kill_info_count_ok(w.data(), 0, 400, false, count) && count == 9, "type 16: 9 entries refused");
    put_bits(w.data(), 198, 127, 7);
    check(!ps3_events::kill_info_count_ok(w.data(), 0, 200, false, count) && count == 96,
          "type 16: count cut by the packet end reads its bits past the end as 0");
    // 17: one more byte before the extension.
    std::fill(w.begin(), w.end(), 0);
    put_bits(w.data(), 0, 1, 7);
    put_bits(w.data(), 206, 100, 7);
    check(!ps3_events::kill_info_count_ok(w.data(), 0, 400, true, count) && count == 100, "type 17: count after the byte");
    // flags 3 (both ids 12 bits), extension set (8 bits): count at 177 + 8.
    std::fill(w.begin(), w.end(), 0);
    put_bits(w.data(), 0, 3, 7);
    put_bits(w.data(), 177, 1, 1);
    put_bits(w.data(), 185, 2, 7);
    check(ps3_events::kill_info_count_ok(w.data(), 0, 400, false, count) && count == 2, "type 16: 12-bit ids + extension");
    // flags 0 (both 32 bits), event not at bit 0.
    std::fill(w.begin(), w.end(), 0);
    put_bits(w.data(), 10 + 7 + 32 + 32 + 32 + 6 + 108 + 1, 127, 7);
    check(!ps3_events::kill_info_count_ok(w.data(), 10, 600, false, count) && count == 127, "type 16: 32-bit ids, offset start");

    // 12: the 11-bit count after the 11-bit time.
    std::fill(w.begin(), w.end(), 0);
    uint32_t bits = 0;
    put_bits(w.data(), 11, 1376, 11);
    check(ps3_events::move_count_ok(w.data(), 0, 64, bits) && bits == 1376, "type 12: 1376 bits fit");
    put_bits(w.data(), 11, 1377, 11);
    check(!ps3_events::move_count_ok(w.data(), 0, 64, bits) && bits == 1377, "type 12: 1377 bits refused");

    // 46: size below 0x1fc and within the packet.
    std::fill(w.begin(), w.end(), 0);
    uint32_t size = 0;
    check(ps3_events::message_size_ok(w.data(), 0, 64, size) && size == 0, "type 46: empty message");
    put_bits(w.data(), 32, 0x1fb, 32);
    check(ps3_events::message_size_ok(w.data(), 0, 64 + 0x1fb * 8, size) && size == 0x1fb, "type 46: 0x1fb bytes fit");
    check(!ps3_events::message_size_ok(w.data(), 0, 64 + 0x1fb * 8 - 1, size), "type 46: more bytes than the packet has");
    put_bits(w.data(), 32, 0x1fc, 32);
    check(!ps3_events::message_size_ok(w.data(), 0, 64 + 0x1fc * 8, size) && size == 0x1fc, "type 46: 0x1fc refused");
    put_bits(w.data(), 32, 1, 32);
    check(!ps3_events::message_size_ok(w.data(), 0, 64, size) && size == 1, "type 46: header only, its byte missing");

    check(ps3_events::kLargestEventBits == 7084 && ps3_events::kUnpackSpareBits == 8192,
          "spare words: 8192 bits after a PS3 packet cover type 18's 7084");
}

static void test_dropped_pickup() {
    // R7: PC 166 bits -> spawner id before the last flag -> PS3 198 bits, and back.
    Stream pc({0x0040000b, 0xeef04000, 0x00040000, 0x00000000, 0x001fff40, 0x00000000}, 166);
    check(ps3_events::dropped_pickup_to_ps3(pc.bs, 0xcafef00d) &&
              same(pc.bs, {0x0040000b, 0xeef04000, 0x00040000, 0x00000000, 0x001fff40, 0x0657f780, 0x68000000}, 198),
          "type 24 to PS3 = R7 vector");
    Stream ps3({0x0040000b, 0xeef04000, 0x00040000, 0x00000000, 0x001fff40, 0x0657f780, 0x68000000}, 198, true);
    check(ps3_events::dropped_pickup_from_ps3(ps3.bs), "type 24 from PS3 fits");
    check(same(ps3.bs, {0x0040000b, 0xeef04000, 0x00040000, 0x00000000, 0x001fff40, 0x00000000}, 166, false) &&
              get_bits(ps3.w.data(), 166, 32) == 0xcafef00d,
          "type 24 from PS3 = PC form + spawner id after it");
}

static void test_ownership_and_framing() {
    // R8: type 43 is U32 then 1 bit; reading both keeps the next event aligned.
    Stream s({0x00000123, 0x80000000}, 33, true);
    uint32_t a = 0, b = 0;
    check(read_bits(s.bs, a, 32) && read_bits(s.bs, b, 1) && a == 0x123 && b == 1 && s.bs.bits == 33, "type 43 R8 vector");
    // R2: types a PS3 knows.
    check(ps3_events::may_send(0) && ps3_events::may_send(61) && ps3_events::may_send(79), "types 0..79 but 62 go to a PS3");
    check(!ps3_events::may_send(62) && !ps3_events::may_send(80) && !ps3_events::may_send(255), "62 and >= 80 never");
}

static void test_anim_index_layouts() {
    // R11 type 64: locator, net id, has-anim, group, index.
    const uint32_t with[] = {0x00800040, 0x0ff8007f, 0xfc00b448, 0xc0000000};
    ps3_events::Cursor c{with, 0, 98};
    ps3_events::skip_locator(c);
    const uint32_t id = c.take(12), has = c.take(1), group = c.take(3), index = c.take(11);
    check(c.ok && c.pos == 98 && id == 5 && has == 1 && group == 2 && index == 0x123, "type 64 R11 vector with anim");
    const uint32_t without[] = {0x00800040, 0x0ff8007f, 0xfc00a000};
    ps3_events::Cursor d{without, 0, 84};
    ps3_events::skip_locator(d);
    check(d.take(12) == 5 && d.take(1) == 0 && d.ok && d.pos == 84, "type 64 R11 vector without anim");
    const uint32_t bullet[] = {0x80280000, 0x00000000, 0x03ffe2a7, 0xff800000};
    ps3_events::Cursor e{bullet, 0, 105};
    const uint32_t sel = e.take(1), shooter = e.take(sel ? 12 : 32);
    ps3_events::skip_locator(e);
    const uint32_t weapon = e.take(6), has7 = e.take(1), g7 = e.take(3), i7 = e.take(11);
    check(e.ok && e.pos == 105 && shooter == 5 && weapon == 10 && has7 == 1 && g7 == 1 && i7 == 0x7ff, "type 7 R11 vector");

    // Mapping (fixture): slot 2, PC {0x10, 0x20, 0x30}, PS3 {0x10, 0x30}.
    std::vector<ps3_anim::Row> rows;
    ps3_anim::add_group_rows(rows, ps3_anim::kFormPlayer, 2, 0, {0x10, 0x20, 0x30}, {0x10, 0x30}, {5, 5}, 0);
    const ps3_anim::RowTables t(rows.data(), rows.size());
    check(ps3_anim::event_anim_to_ps3(t, 2, 2) == 1 && ps3_anim::event_anim_to_ps3(t, 2, 0) == 0, "PC 2 -> PS3 1, PC 0 -> 0");
    check(ps3_anim::event_anim_to_ps3(t, 2, 1) == -1, "PC 1 (PS3 lacks it) -> none");
    check(ps3_anim::event_anim_to_ps3(t, 1, 0) == -1 && ps3_anim::event_anim_to_ps3(t, 7, 0) == -1, "other slots -> none");
    check(ps3_anim::event_anim_to_pc(t, 2, 1) == 2 && ps3_anim::event_anim_to_pc(t, 2, 2) == -1, "PS3 1 -> PC 2, PS3 2 -> none");
    const ps3_anim::RowTables empty;
    check(ps3_anim::event_anim_to_ps3(empty, 2, 0) == -1 && ps3_anim::event_anim_to_pc(empty, 2, 0) == -1,
          "empty table: no anim crosses");
}

// ---- index tables ---------------------------------------------------------------------------------------------------

struct SkinRow {
    uint32_t id;
    uint8_t side;
    int pc;
};
// Skin positions in the PS3 order (net-patch9) with today's merged PC table (crossplay-ps3.md 11.5): PS3 position,
// id, side, PC position.
static const SkinRow kAppendixB[] = {
    {0xb095d270, 0, 0}, {0x76474d48, 0, 2}, {0x357f631b, 0, 3}, {0x258034ff, 0, 4}, {0x5b5a178f, 0, 5},
    {0xaaf447b7, 0, 6}, {0x1236551a, 0, 7}, {0x0981d712, 0, 8}, {0x7fe83011, 0, 9}, {0x25b427e5, 0, 10},
    {0x099aa831, 0, 11}, {0x8b78521e, 0, 12}, {0x49b9cb30, 0, 13}, {0x5bc011a5, 0, 14}, {0xa550b8d6, 0, 15},
    {0xf4b2e219, 0, 16}, {0xa8d7f06f, 0, 17}, {0x615bdeb3, 0, 18}, {0xd563941a, 1, 1}, {0x111d2614, 1, 19},
    {0xcc05f151, 1, 20}, {0x9ad1dbea, 1, 21}, {0xfeefa34f, 1, 22}, {0x60339e81, 1, 23}, {0xe2088535, 1, 24},
    {0x52b663af, 1, 25}, {0xdd2431ca, 1, 26}, {0xfb62976c, 1, 27}, {0x5a2e4839, 1, 28}, {0x5e6f5696, 1, 29},
    {0x532c704f, 1, 30}, {0x2c840945, 1, 31}, {0x21c72f9c, 1, 32}, {0xfe9dc899, 1, 33}, {0x337c250f, 1, 34},
    {0x96d4454d, 1, 35}, {0xf1307a1d, 1, 36}, {0xeaa9daee, 1, 37}, {0x30811233, 1, 38}, {0xe5f8fd00, 1, 39},
    {0x96d4454d, 1, 35}, {0x96d4454d, 1, 35}, {0x96d4454d, 1, 35}, {0x96d4454d, 1, 35}, {0x96d4454d, 1, 35},
    {0x96d4454d, 1, 35}, {0xf1307a1d, 0, 36}, {0xf1307a1d, 0, 36}, {0xf1307a1d, 0, 36}, {0xf1307a1d, 0, 36},
    {0xf1307a1d, 0, 36}, {0xf1307a1d, 0, 36}, {0xa13b2879, 0, 40}, {0xa18f849c, 1, 41}, {0x345329d1, 1, 42},
    {0x2c85bf45, 0, 43}, {0x37172fe5, 1, 44}, {0xf0d8079a, 0, 45}, {0x6628af6b, 1, 46}, {0xecba2f55, 0, 47},
    {0xb11a3e6c, 1, 48}, {0xcb2207fd, 0, 49}, {0xc89f374d, 1, 50}, {0xc4add317, 0, 51}, {0x65715ff7, 1, 52},
    {0x1960f0de, 1, 53}, {0xafcbbb19, 0, 54}, {0x8bcab63c, 0, 55}, {0xeb3d1e42, 0, 56}, {0x52ddbd37, 0, 57},
    {0xa9814d6d, 0, 58}, {0xf29d8390, 0, 59}, {0xa1796ab6, 1, 60}, {0x179a0024, 1, 61}, {0xb095d270, 0, 0},
    {0xb095d270, 0, 0}, {0xb095d270, 0, 0}, {0xb095d270, 0, 0}, {0xb095d270, 0, 0}, {0xb095d270, 0, 0},
    {0xb095d270, 0, 0}, {0xb095d270, 0, 0}, {0xb095d270, 0, 0}, {0xb095d270, 0, 0}, {0xb095d270, 0, 0},
    {0xb095d270, 0, 0}, {0xb095d270, 0, 0}, {0xb095d270, 0, 0}, {0xb095d270, 0, 0}, {0xb095d270, 0, 0},
    {0xfeefa34f, 1, 22}, {0xfeefa34f, 1, 22}, {0xfeefa34f, 1, 22}, {0xfeefa34f, 1, 22}, {0xfeefa34f, 1, 22},
    {0xfeefa34f, 1, 22}, {0xfeefa34f, 1, 22}, {0xfeefa34f, 1, 22}, {0xfeefa34f, 1, 22}, {0xfeefa34f, 1, 22},
    {0xfeefa34f, 1, 22}, {0xfeefa34f, 1, 22}, {0xfeefa34f, 1, 22}, {0xfeefa34f, 1, 22}, {0xfeefa34f, 1, 22},
    {0xfeefa34f, 1, 22}, {0x85251952, 0, 62}, {0x7a66b9bb, 0, 63}, {0xd8f8cbb4, 1, 64},
};

static void test_skins() {
    ps3_events::TableIds ps3, pc;
    for (const SkinRow &r : kAppendixB) ps3.id.push_back(r.id), ps3.side.push_back(r.side);
    // The PC's merged table as unlocks.cpp builds it: the PS4 stub (Drake, the villain default), then net-patch9 in
    // order without repeated ids, then PC extras.
    pc.id = {0xb095d270, 0xd563941a};
    pc.side = {0, 1};
    for (const SkinRow &r : kAppendixB) {
        bool have = false;
        for (uint32_t id : pc.id) have = have || id == r.id;
        if (!have) pc.id.push_back(r.id), pc.side.push_back(r.side);
    }
    pc.id.push_back(0x12340001), pc.side.push_back(0);   // a PC-only extra at 65
    check(pc.id.size() == 66, "merged PC table: 65 shared ids + 1 extra");
    bool all = true;
    for (const SkinRow &r : kAppendixB) all = all && ps3_events::first_with_id(pc, r.id, -1) == r.pc;
    check(all, "merged PC positions = the PC column");

    ps3_events::SkinMaps m;
    m.build(pc, ps3);
    check(m.to_pc(18, 1) == 1 && m.to_pc(75, 0) == 0 && m.to_pc(41, 1) == 35, "PS3 18 -> PC 1, 75 -> 0, 41 -> 35");
    check(m.to_ps3(2, 0) == 1 && m.to_ps3(1, 1) == 18 && m.to_ps3(40, 0) == 52, "PC 2 -> PS3 1, 1 -> 18, 40 -> 52");
    check(m.to_ps3(65, 0) == 0 && m.to_ps3(65, 1) == 18, "PC extra 65 -> PS3 0 (hero field) / 18 (villain field)");
    check(m.to_pc(200, 0) == 0 && m.to_pc(200, 1) == 1, "unknown PS3 position -> PC 0 / 1");

    // R12 vector, wire equal with identity maps; with the appendix maps hero PC 2 -> PS3 1, villain PC 5 -> PS3 4.
    Stream s({0x0010205f, 0xf0312345, 0x678ff000, 0x0000b000}, 124);
    ps3_events::BoosterMaps same_order;
    same_order.build({{1, 2, 3, 4}, {}}, {{1, 2, 3, 4}, {}});
    check(same_order.identity(), "same booster order: identity");
    ps3_events::SkinMaps ident;
    ident.build(ps3, ps3);
    check(ps3_events::map_player_info(
              s.w.data(), 0, 124, [&](uint32_t i, int side) { return ident.to_ps3(i, side); },
              [&](uint32_t b) { return same_order.to_ps3(b); }) &&
              same(s.bs, {0x0010205f, 0xf0312345, 0x678ff000, 0x0000b000}, 124),
          "type 45 R12 vector unchanged by identity maps");
    ps3_events::map_player_info(
        s.w.data(), 0, 124, [&](uint32_t i, int side) { return m.to_ps3(i, side); },
        [&](uint32_t b) { return same_order.to_ps3(b); });
    check(get_bits(s.w.data(), 12, 8) == 1 && get_bits(s.w.data(), 20, 8) == 4 && get_bits(s.w.data(), 28, 8) == 0xff &&
              get_bits(s.w.data(), 36, 8) == 3 && get_bits(s.w.data(), 44, 32) == 0x12345678,
          "type 45 skins translated, boosters and the rest kept");
}

static void test_boosters() {
    ps3_events::BoosterMaps m;
    m.build({{0xa, 0xb}, {}}, {{0x1, 0xb, 0xa, 0x2}, {}});   // the PC fell back to a 2-record table
    check(!m.identity(), "other order: not identity");
    check(m.to_ps3(0) == 2 && m.to_ps3(1) == 1 && m.to_ps3(0xff) == 0xff && m.to_ps3(5) == 0xff, "PC -> PS3 by id");
    check(m.to_pc(2) == 0 && m.to_pc(0) == 0xff && m.to_pc(3) == 0xff, "PS3 -> PC by id, unknown -> -1");
    ps3_events::BoosterMaps none;
    none.build({{0xa, 0xb}, {}}, {});
    check(none.to_ps3(0) == 0xff && none.to_pc(0) == 0xff, "no PS3 table: every booster none");

    // Type 18: two entries, boosters at +384 / +392 of each 472-bit entry.
    std::vector<uint32_t> w(40, 0);
    ps3_events::put_bits(w.data(), 0, 2, 4);
    for (uint32_t i = 0; i < 2; ++i) {
        const uint32_t at = 4 + i * ps3_events::kAssignTeamEntryBits + 384;
        ps3_events::put_bits(w.data(), at, i, 8);
        ps3_events::put_bits(w.data(), at + 8, 0xff, 8);
        ps3_events::put_bits(w.data(), at + 16, 0x77, 8);
    }
    check(ps3_events::map_assign_team(w.data(), 0, 4 + 2 * ps3_events::kAssignTeamEntryBits, [&](uint32_t b) { return m.to_ps3(b); }),
          "type 18 fits");
    const uint32_t e1 = 4 + ps3_events::kAssignTeamEntryBits + 384;
    check(get_bits(w.data(), 388, 8) == 2 && get_bits(w.data(), 396, 8) == 0xff && get_bits(w.data(), 404, 8) == 0x77 &&
              get_bits(w.data(), e1, 8) == 1 && get_bits(w.data(), e1 + 16, 8) == 0x77,
          "type 18 boosters translated, third byte kept");
    check(!ps3_events::map_assign_team(w.data(), 0, 100, [&](uint32_t b) { return b; }), "type 18 short stream refused");
}


// ---- animation data -------------------------------------------------------------------------------------------------

// V1: object form, root (1, 2, -0.5), N 2, S 1, indices 0x123 / 0x045, G 1 slot 1, leaf A (31 frames,
// 8-bit 127), leaf B (100 frames, 16-bit 21845), blend, end. 148 bits.
static Bits v1() { return bits_of({0x00800040, 0x0ffc007f, 0xfc292308, 0xb33fcaaa, 0xa080d000}, 148); }

// The same tree in the PC form: 10-bit phases (frame 15 of 31 -> 511, frame 33 of 100 -> 341). 144 bits.
static Bits v1_pc(uint32_t phase_a = 511, uint32_t phase_b = 341) {
    const Bits ps3 = v1();
    Bits b;
    b.copy(ps3.w.data(), 0, 103);   // root locator (71), N, S, indices, G, slot: up to the first leaf
    b.push(2, 2), b.push(phase_a, 10);
    b.push(2, 2), b.push(phase_b, 10);
    b.copy(ps3.w.data(), 131, 17);   // blend and end
    return b;
}

struct Fixture {
    std::vector<ps3_anim::Row> rows;
    ps3_anim::RowTables t;
    Fixture(bool with_bind = true) {
        // Object form, slot 1: the two V1 anims (same index both sides); slot 0: the bind pose (1 frame) at 4 on the
        // PS3 and 6 on the PC; slot 2: one PS3-only anim (index 9, 40 frames).
        rows.push_back({ps3_anim::kFormObject | ps3_anim::kFormPlayer, 1, 0, 0x123, 0x123, 31, 0});
        rows.push_back({ps3_anim::kFormObject | ps3_anim::kFormPlayer, 1, 0, 0x045, 0x045, 100, 0});
        if (with_bind) rows.push_back({ps3_anim::kFormObject | ps3_anim::kFormPlayer, 0, 0, 6, 4, 1, 1});
        rows.push_back({ps3_anim::kFormObject | ps3_anim::kFormPlayer, 2, 0, ps3_anim::kNoTwin, 9, 40, 0});
        // Code 7 group 0xabcd0001: PC 3 <-> PS3 5 (200 frames).
        rows.push_back({ps3_anim::kFormObject | ps3_anim::kFormPlayer, 7, 0xabcd0001, 3, 5, 200, 0});
        t = ps3_anim::RowTables(rows.data(), rows.size());
    }
};

static void test_phase_rules() {
    check(ps3_anim::ps3_width(1).bits == 4 && ps3_anim::ps3_width(8).bits == 4 && ps3_anim::ps3_width(9).bits == 8 &&
              ps3_anim::ps3_width(64).bits == 8 && ps3_anim::ps3_width(65).bits == 16,
          "PS3 widths 4 / 8 / 16 by frame count");
    check(ps3_anim::phase_to_ps3(511, 255) == 127 && ps3_anim::phase_to_ps3(341, 65535) == 21845 &&
              ps3_anim::phase_to_ps3(1023, 15) == 15 && ps3_anim::phase_to_ps3(0, 65535) == 0,
          "10-bit phase -> PS3 widths");
    check(ps3_anim::phase_to_pc(127, 255) == 509 && ps3_anim::phase_to_pc(21845, 65535) == 341 &&
              ps3_anim::phase_to_pc(15, 15) == 1023 && ps3_anim::phase_to_pc(0, 15) == 0,
          "PS3 phase -> 10 bits");
    bool exact = true;
    for (uint32_t q = 0; q <= 255; ++q) exact = exact && ps3_anim::phase_to_ps3(ps3_anim::phase_to_pc(q, 255), 255) == q;
    for (uint32_t q = 0; q <= 15; ++q) exact = exact && ps3_anim::phase_to_ps3(ps3_anim::phase_to_pc(q, 15), 15) == q;
    for (uint32_t q = 0; q <= 1023; ++q)
        exact = exact && ps3_anim::phase_to_pc(ps3_anim::phase_to_ps3(q, 65535), 65535) == q;
    check(exact, "PS3 4 / 8-bit phases and PC phases through 16 bits survive a round trip");
}

static void test_v1_v4() {
    const Fixture f;
    // V1 / V2: the PC tree goes to the PS3 as V1 exactly.
    Bits out;
    check(ps3_anim::pc_to_ps3(v1_pc(), false, f.t, out) == ps3_anim::Outcome::same_tree && same_bits(out, v1()),
          "PC form -> PS3 form = V1 (148 bits)");
    // V2: V1's words in little-endian memory, and its PC wire bits are its logical bits with 4-byte groups reversed.
    Bits padded = v1();
    ps3_anim::pad_to_words(padded);
    uint8_t mem[20];
    ps3_anim::blob_to_memory(padded, mem, sizeof mem);
    const uint8_t v2[20] = {0x40, 0x00, 0x80, 0x00, 0x7f, 0x00, 0xfc, 0x0f, 0x08, 0x23,
                            0x29, 0xfc, 0xaa, 0xca, 0x3f, 0xb3, 0x00, 0xd0, 0x80, 0xa0};
    check(std::memcmp(mem, v2, 20) == 0, "V2 memory bytes");
    const Bits wire = ps3_anim::swap_groups(padded.w.data(), 0, 160);
    bool bytes_ok = true;
    for (unsigned j = 0; j < 20; ++j) bytes_ok = bytes_ok && wire.get(8 * j, 8) == v2[j];
    check(bytes_ok && same_bits(ps3_anim::swap_groups(wire.w.data(), 0, 160), padded), "PC wire order = memory bytes, involution");

    // V3: a PS3 blob read on the PC: 10-bit phases 509 / 341, count 160 (20 bytes), little-endian words.
    Bits pc;
    check(ps3_anim::ps3_to_pc(v1(), false, f.t, pc) == ps3_anim::Outcome::same_tree && pc.n == 160, "V3: PS3 -> PC, count 160");
    Bits want = v1_pc(509, 341);
    ps3_anim::pad_to_words(want);
    check(same_bits(pc, want), "V3: PC form with phases 509 / 341, zero tail");

    // V4: the whole body. Today's PC body: stamp 664, count 160, blob in PC wire order, then V4's rest (flags 0 ...).
    const uint8_t v4[35] = {0x53, 0x02, 0x50, 0x02, 0x00, 0x01, 0x00, 0x3f, 0xf0, 0x01, 0xff, 0xf0,
                            0xa4, 0x8c, 0x22, 0xcc, 0xff, 0x2a, 0xaa, 0x82, 0x03, 0x40, 0x00, 0x09,
                            0x1a, 0x28, 0x80, 0x7f, 0x80, 0xff, 0x7f, 0xc0, 0x80, 0x01, 0x80};
    std::vector<uint32_t> v4w(12, 0);
    for (unsigned j = 0; j < 35; ++j) ps3_events::put_bits(v4w.data(), 8 * j, v4[j], 8);
    Bits pc_blob = v1_pc();
    ps3_anim::pad_to_words(pc_blob);
    const Bits pc_wire = ps3_anim::swap_groups(pc_blob.w.data(), 0, 160);
    Stream body({}, 0);
    BitStream &bs = body.bs;
    write_bits(bs, 664, 11);
    write_bits(bs, 160, 11);
    for (uint32_t i = 0; i < 160; ++i) write_bits(bs, pc_wire.get(i, 1), 1);
    for (uint32_t i = 22 + 148; i < 275; ++i) write_bits(bs, get_bits(v4w.data(), i, 1), 1);
    check(bs.bits == 287, "today's PC body: 287 bits");
    const uint8_t today[10] = {0x53, 0x02, 0x81, 0x00, 0x02, 0x00, 0x01, 0xfc, 0x03, 0xf0};
    bool today_ok = true;
    for (unsigned j = 0; j < 10; ++j) today_ok = today_ok && get_bits(bs.data, 8 * j, 8) == today[j];
    check(today_ok, "today's PC body starts 53 02 81 00 02 00 01 fc 03 f0 (V4 contrast)");
    bool ok = false;
    const ps3_anim::Outcome o = ps3_anim::body_to_ps3(bs, 0, f.t, ok);
    bool v4_ok = ok && o == ps3_anim::Outcome::same_tree && bs.bits == 275;
    for (unsigned j = 0; v4_ok && j < 34; ++j) v4_ok = get_bits(bs.data, 8 * j, 8) == v4[j];
    v4_ok = v4_ok && get_bits(bs.data, 272, 3) == (v4[34] >> 5);
    for (uint32_t p = 275; v4_ok && p < 288; ++p) v4_ok = get_bits(bs.data, p, 1) == 0;
    check(v4_ok, "PC body -> PS3 body = V4 (275 bits), stale bits after it cleared");

    // The read side finds V4's blob and form.
    ps3_anim::BodyBlob b;
    check(ps3_anim::find_blob(v4w.data(), 0, 275, b) && b.n == 148 && b.blob_at == 22 && !b.player, "V4 blob found, object form");
}

// A PC-form tree: header (player or object), the entries, S, G, and leaves / nodes in order.
static Bits pc_tree(bool player, const std::vector<ps3_anim::Entry> &entries, bool sequential, bool one_group,
                    const std::vector<ps3_anim::Node> &nodes) {
    ps3_anim::Tree t;
    const Bits root = v1();
    t.header.copy(root.w.data(), 0, 71);   // V1's root locator
    if (player) t.header.copy(root.w.data(), 0, 71), t.header.push(0x5a, 8);
    t.sequential = sequential;
    t.one_group = one_group;
    t.entries = entries;
    t.common = entries.empty() ? ps3_anim::Entry{1, 0, 0} : entries[0];
    t.nodes = nodes;
    return ps3_anim::emit(t, std::vector<unsigned>(entries.size(), 10));
}
static ps3_anim::Node leaf(uint32_t list, uint32_t phase) {
    ps3_anim::Node n;
    n.kind = 2, n.list = list, n.phase = phase;
    return n;
}
static ps3_anim::Node node(uint32_t kind, uint32_t sub, uint32_t arg, unsigned bits) {
    ps3_anim::Node n;
    n.kind = kind, n.sub = sub, n.arg = arg, n.arg_bits = bits;
    return n;
}
static const ps3_anim::Node kEnd = node(3, 1, 0, 0);

static void test_round_trips() {
    const Fixture f;
    using ps3_anim::Entry;
    // Entries with 16-bit PS3 widths (100 and 200 frames) keep 10-bit phases exactly.
    const Entry b1{1, 0x045, 0}, g7{7, 3, 0xabcd0001};
    struct Case {
        const char *what;
        bool player, sequential, one_group;
        std::vector<Entry> entries;
        std::vector<ps3_anim::Node> nodes;
    };
    const Case cases[] = {
        {"0 leaves", false, true, true, {}, {kEnd}},
        {"1 leaf, sequential", true, true, true, {b1}, {leaf(0, 700), kEnd}},
        {"2 leaves + weighted blend, listed", false, false, true, {b1, b1}, {leaf(1, 3), leaf(0, 1023), node(0, 0, 0x4ff, 11), kEnd}},
        {"3 leaves, code 7, per-entry codes, all node kinds", true, false, false, {b1, g7, b1},
         {leaf(2, 5), leaf(1, 999), node(1, 0, 5, 3), leaf(0, 0), node(3, 0, 2, 2), node(3, 2, 0, 0), node(3, 3, 0, 0),
          node(0, 0, 0x123, 11), kEnd}},
        {"group code 7 alone", false, true, true, {g7}, {leaf(0, 512), kEnd}},
    };
    for (const Case &c : cases) {
        const Bits pc = pc_tree(c.player, c.entries, c.sequential, c.one_group, c.nodes);
        Bits ps3, back;
        const bool to = ps3_anim::pc_to_ps3(pc, c.player, f.t, ps3) == ps3_anim::Outcome::same_tree;
        const bool from = ps3_anim::ps3_to_pc(ps3, c.player, f.t, back) == ps3_anim::Outcome::same_tree;
        Bits want = pc;
        ps3_anim::pad_to_words(want);
        char what[160];
        std::snprintf(what, sizeof what, "round trip PC -> PS3 -> PC: %s", c.what);
        check(to && from && same_bits(back, want), what);
    }
    // PS3 -> PC -> PS3 with 4 / 8-bit widths (V1 has 8 and 16; a 4-bit one through the bind pose row).
    Bits pc, again;
    ps3_anim::ps3_to_pc(v1(), false, f.t, pc);
    pc.n = 144;   // drop the padding (the PC wire count is padded; the tree ends at the end code)
    check(ps3_anim::pc_to_ps3(pc, false, f.t, again) == ps3_anim::Outcome::same_tree && same_bits(again, v1()),
          "round trip PS3 -> PC -> PS3: V1");
}

static void test_fallbacks() {
    using ps3_anim::Entry;
    const Fixture f, no_bind(false);
    // An entry the PS3 lacks (slot 1 index 7): with the bind-pose row it becomes the PS3 bind-pose entry, 4 zero bits.
    const Bits pc = pc_tree(false, {Entry{1, 0x045, 0}, Entry{1, 7, 0}}, true, true, {leaf(0, 341), leaf(1, 800), kEnd});
    Bits out;
    check(ps3_anim::pc_to_ps3(pc, false, f.t, out) == ps3_anim::Outcome::bind_leaves, "unknown PC anim -> bind-pose leaf");
    ps3_events::Cursor c{out.w.data(), 71, out.n};
    const uint32_t n = c.take(5), s = c.take(1), i0 = c.take(11), i1 = c.take(11), g = c.take(1);
    const uint32_t c0 = c.take(3), c1 = c.take(3);
    const uint32_t l0 = c.take(2), p0 = c.take(16), l1 = c.take(2), p1 = c.take(4), end = c.take(4);
    check(c.ok && n == 2 && s == 1 && i0 == 0x045 && i1 == 4 && g == 0 && c0 == 1 && c1 == 0 && l0 == 2 && p0 == 21845 &&
              l1 == 2 && p1 == 0 && end == 0xd && c.pos == out.n,
          "bind-pose entry (slot 0, PS3 index 4), per-entry codes, 4 zero phase bits");

    // Without a bind-pose row: header only, no list, no leaf.
    check(ps3_anim::pc_to_ps3(pc, false, no_bind.t, out) == ps3_anim::Outcome::no_leaves && out.n == 71 + 5 + 1 + 1 + 4 &&
              out.get(71, 7) == 0x02 && out.get(78, 4) == 0xd,
          "no PS3 bind-pose entry: header + N 0, S 1, G 0, end");
    const ps3_anim::RowTables empty;
    check(ps3_anim::pc_to_ps3(v1_pc(), false, empty, out) == ps3_anim::Outcome::no_leaves && out.n == 82,
          "empty table: header only");

    // A PC tree cut short: bind pose only, the sender's header kept.
    Bits cut = v1_pc();
    cut.n = 120;
    check(ps3_anim::pc_to_ps3(cut, false, f.t, out) == ps3_anim::Outcome::bind_only && out.get(0, 32) == 0x00800040 &&
              out.get(71, 5) == 1 && out.get(77, 11) == 4 && out.n == 71 + 5 + 1 + 11 + 1 + 3 + 2 + 4 + 4,
          "cut PC tree -> header + one bind-pose leaf");
    check(ps3_anim::pc_to_ps3(v1_pc(), false, f.t, out, false) == ps3_anim::Outcome::bind_only, "PC form unknown: header only");
    Bits tiny;
    tiny.push(0, 20);
    check(ps3_anim::pc_to_ps3(tiny, true, f.t, out) == ps3_anim::Outcome::bind_only && out.get(54, 4) == 1 &&
              out.get(58, 13) == 8190,
          "no header: origin, unrotated");

    // From the PS3: a leaf naming an entry of unknown frame count cannot be read: PC bind pose (index 0x7ff).
    Bits ps3 = v1();
    ps3_events::put_bits(ps3.w.data(), 77, 0x100, 11);   // first index 0x123 -> 0x100 (not in the table)
    Bits back;
    check(ps3_anim::ps3_to_pc(ps3, false, f.t, back) == ps3_anim::Outcome::bind_only && back.n % 32 == 0 &&
              back.get(71, 5) == 1 && back.get(77, 11) == ps3_anim::kPcNoAnim && back.get(88, 1) == 1 &&
              back.get(89, 3) == 0 && back.get(92, 2) == 2 && back.get(94, 10) == 0 && back.get(104, 4) == 0xd,
          "unknown PS3 anim -> PC header + bind-pose leaf");
    // A PS3-only anim with a known frame count: its leaf shows the bind pose, the rest of the tree stays.
    const Bits only = []() {
        ps3_anim::Tree t;
        const Bits root = v1();
        t.header.copy(root.w.data(), 0, 71);
        t.entries = {Entry{2, 9, 0}, Entry{2, 9, 0}};
        t.one_group = true;
        t.common = t.entries[0];
        t.nodes = {leaf(0, 200), leaf(1, 3), node(1, 0, 0, 3), kEnd};
        return ps3_anim::emit(t, {8, 8});
    }();
    check(ps3_anim::ps3_to_pc(only, false, f.t, back) == ps3_anim::Outcome::bind_leaves && back.get(77, 11) == 0x7ff &&
              back.get(88, 11) == 0x7ff,
          "PS3-only anim (frames known) -> PC index 0x7ff, phase 0, tree kept");
    // A list entry the tables do not know and no leaf names: "no PC animation" too, never the PS3 index.
    const Bits unnamed = []() {
        ps3_anim::Tree t;
        const Bits root = v1();
        t.header.copy(root.w.data(), 0, 71);
        t.entries = {Entry{1, 0x123, 0}, Entry{1, 0x100, 0}};
        t.sequential = false;
        t.one_group = true;
        t.common = t.entries[0];
        t.nodes = {leaf(0, 100), kEnd};
        return ps3_anim::emit(t, {8, 8});
    }();
    check(ps3_anim::ps3_to_pc(unnamed, false, f.t, back) == ps3_anim::Outcome::bind_leaves &&
              back.get(77, 11) == 0x123 && back.get(88, 11) == ps3_anim::kPcNoAnim,
          "unknown PS3 entry no leaf names -> PC index 0x7ff, known entry kept");
    // A blob that is not converted: the PS3 header when readable, else the origin; one leaf naming no PC anim.
    const Bits bp = ps3_anim::pc_bind_pose(v1(), false);
    check(bp.n % 32 == 0 && bp.get(0, 32) == 0x00800040 && bp.get(71, 5) == 1 && bp.get(77, 11) == ps3_anim::kPcNoAnim,
          "bind pose from a readable PS3 blob: its header + bind-pose leaf");
    const Bits bp0 = ps3_anim::pc_bind_pose(Bits{}, false);
    check(bp0.n == bp.n && bp0.get(71, 5) == 1 && bp0.get(77, 11) == ps3_anim::kPcNoAnim,
          "bind pose from no blob: origin header + bind-pose leaf");
    // R5 fixture rows from name lists.
    std::vector<ps3_anim::Row> rows;
    ps3_anim::add_group_rows(rows, ps3_anim::kFormPlayer, 0, 0, {0x10, 0x20, 0x30}, {0x10, 0x30}, {1, 1}, 0x30);
    const ps3_anim::RowTables t(rows.data(), rows.size());
    Entry e;
    uint32_t frames = 0;
    check(t.to_ps3(true, Entry{0, 2, 0}, e, frames) && e.index == 1 && !t.to_ps3(true, Entry{0, 1, 0}, e, frames) &&
              t.ps3_bind_pose(true, e, frames) && e.index == 1 && !t.ps3_bind_pose(false, e, frames),
          "rows by name: PC 2 -> PS3 1, PC 1 not proven, bind pose by name id");
}

// crossplay-ps3-events.md section 3: identity over the PC's own tables, guarded by count and fingerprint.
static void test_anim_groups() {
    using ps3_anim::Entry;
    using ps3_anim::GroupTable;
    // R1: the player row's slot order; every named group of rows 0..6 that exists is one of the PS3's 13.
    const char *row0[8] = {"proto", "anim-proto-multiplayer", "anim-fight-soldier", "anim-proto-carry-objects",
                           "anim-proto-shield", "anim-shield", "anim-heavy", ""};
    bool order = true;
    for (unsigned s = 0; s < 8; ++s) order = order && std::strcmp(ps3_anim::kNetAnimRows[0][s], row0[s]) == 0;
    unsigned known = 0;
    for (const auto &row : ps3_anim::kNetAnimRows)
        for (const char *name : row)
            for (const auto &g : ps3_anim::kPs3Groups) known += std::strcmp(name, g.name) == 0 ? 1 : 0;
    check(order && known == 29, "R1: row 0 order, 29 named slots of rows 0..6 are PS3 groups (rows 5 / 6 name none)");

    // R3 vectors.
    const GroupTable npc = ps3_anim::make_group(ps3_anim::name_id("npc-normal-base"),
                                                {0x1a1c52d3, 0x298449e7, 0x55c118a9, 0xc490458f}, {1, 10, 101, 1});
    check(npc.count() == 4 && npc.fingerprint == 0xddded5a9 && npc.proven, "R3: npc-normal-base 4, ddded5a9, proven");
    const GroupTable child = ps3_anim::make_group(ps3_anim::name_id("anim-civilian-child"), {}, {});
    check(child.fingerprint == 0x811c9dc5 && child.proven, "R3: empty table 811c9dc5 (anim-civilian-child proven)");
    const GroupTable changed = ps3_anim::make_group(npc.id, npc.ids, {1, 10, 100, 1});
    const GroupTable other = ps3_anim::make_group(0x12345678, npc.ids, npc.frames);
    check(!changed.proven && changed.ps3 && !other.proven && !other.ps3, "R3: changed frame count / unknown group: not proven");

    // R2: widths from the PC's own frame counts.
    check(ps3_anim::ps3_width(15).bits == 8 && ps3_anim::ps3_width(1).bits == 4 && ps3_anim::ps3_width(10).bits == 8 &&
              ps3_anim::ps3_width(101).bits == 16 && ps3_anim::ps3_width(4).bits == 4,
          "R2 widths: 15 -> 8, 1 -> 4, 10 -> 8, 101 -> 16, 4 -> 4");

    // R7 and the object bind pose: npc-normal-base in object slot 1.
    ps3_anim::SlotGroups objects;
    objects.object[1] = &npc;
    Entry e;
    uint32_t frames = 0;
    check(objects.to_ps3(false, Entry{1, 1, 0}, e, frames) && e.index == 1 && frames == 10 &&
              !objects.to_ps3(false, Entry{1, 3, 0}, e, frames) && !objects.to_ps3(true, Entry{1, 1, 0}, e, frames),
          "R7: npc-normal-base 0..2 sent, null-base (3) not; player form has no such slot");
    check(objects.ps3_bind_pose(false, e, frames) && e.code == 1 && e.index == 0 && frames == 1 &&
              !objects.ps3_bind_pose(true, e, frames),
          "object bind pose = npc-normal-base 0");

    // A proven 235-entry group (anim-proto-multiplayer's count) in player slot 1; slot 0 holds the player bind pose.
    GroupTable mp;
    mp.id = ps3_anim::name_id("anim-proto-multiplayer");
    for (uint32_t i = 0; i < 235; ++i) mp.ids.push_back(0x1000 + i), mp.frames.push_back(uint16_t(i == 184 ? 15 : 100));
    mp.proven = true;
    GroupTable proto;
    proto.id = ps3_anim::name_id("proto");
    proto.ids = {0x10, 0x20, ps3_anim::kPlayerBindPose};
    proto.frames = {5, 5, 1};
    proto.proven = true;
    ps3_anim::SlotGroups players;
    players.player[0] = &proto, players.player[1] = &mp;
    check(ps3_anim::event_anim_to_ps3(players, 1, 184) == 184 && ps3_anim::event_anim_to_pc(players, 1, 184) == 184 &&
              ps3_anim::event_anim_to_pc(players, 1, 234) == 234,
          "R1 / R6: (slot, index) unchanged both ways");
    check(ps3_anim::event_anim_to_pc(players, 1, 235) == -1 && ps3_anim::event_anim_to_ps3(players, 1, 235) == -1 &&
              ps3_anim::event_anim_to_pc(players, 7, 0) == -1 && ps3_anim::event_anim_to_pc(players, 2, 0) == -1,
          "R4 / R6: index 235 of 235, slot 7, slot without a group -> none");
    check(players.to_ps3(true, Entry{1, 184, 0}, e, frames) && frames == 15 && ps3_anim::ps3_width(frames).bits == 8,
          "R2: phase width from the PC's frame count (15 -> 8 bits)");
    mp.proven = false;
    check(ps3_anim::event_anim_to_ps3(players, 1, 184) == -1 && ps3_anim::event_anim_to_pc(players, 1, 184) == -1,
          "R3: group not proven -> no anim both ways");
    mp.proven = true;

    // CharacterMove through the groups: same tree both ways (100 frames: 16-bit phase keeps the 10-bit value).
    const Bits pc =
        pc_tree(true, {Entry{1, 7, 0}, Entry{0, 1, 0}}, false, false, {leaf(0, 700), leaf(1, 1023), node(1, 0, 2, 3), kEnd});
    Bits ps3, back;
    const bool to = ps3_anim::pc_to_ps3(pc, true, players, ps3) == ps3_anim::Outcome::same_tree;
    const bool from = ps3_anim::ps3_to_pc(ps3, true, players, back) == ps3_anim::Outcome::same_tree;
    Bits want = pc;
    ps3_anim::pad_to_words(want);
    check(to && from && same_bits(back, want), "CharacterMove PC -> PS3 -> PC over proven groups");
    // An entry of a group that is not proven goes as the player bind pose (proto 2, 1 frame).
    mp.proven = false;
    check(ps3_anim::pc_to_ps3(pc, true, players, ps3) == ps3_anim::Outcome::bind_leaves, "unproven group -> bind-pose leaf");
    ps3_events::Cursor c{ps3.w.data(), 71 + 71 + 8, ps3.n};
    const uint32_t n = c.take(5), s = c.take(1), i0 = c.take(11);
    check(c.ok && n == 2 && s == 0 && i0 == 2, "bind-pose entry = proto index 2");
    // From a PS3: an entry of a group that is not proven cannot be read: header + PC bind-pose leaf.
    check(ps3_anim::ps3_to_pc(ps3, true, players, back) == ps3_anim::Outcome::same_tree, "PS3 tree on proven slot 0 read");
    const Bits ps3_mp = [&]() {
        mp.proven = true;
        Bits out;
        ps3_anim::pc_to_ps3(pc, true, players, out);
        mp.proven = false;
        return out;
    }();
    check(ps3_anim::ps3_to_pc(ps3_mp, true, players, back) == ps3_anim::Outcome::bind_only, "R4: PS3 entry of an unproven group -> bind only");
}

// ---- the character's own group list (crossplay-ps3-events.md section 3, "whose groups") ------------------------------

// Fake game memory: host buffers registered as readable; anything else (null, unregistered) is not.
static std::vector<std::pair<const uint8_t *, size_t>> g_readable;
static bool fake_read(uint64_t at, void *out, size_t n) {
    for (const auto &r : g_readable) {
        const uint64_t b = reinterpret_cast<uint64_t>(r.first);
        if (at >= b && at + n <= b + r.second) {
            std::memcpy(out, reinterpret_cast<const void *>(at), n);
            return true;
        }
    }
    return false;
}
template <typename T> static void put_at(std::vector<uint8_t> &m, size_t off, T v) { std::memcpy(m.data() + off, &v, sizeof v); }
static uint64_t addr(const std::vector<uint8_t> &m, size_t off = 0) { return reinterpret_cast<uint64_t>(m.data() + off); }

// Group tables by address for ListGroups (the tests' "run-time tables").
struct FakeGroup {
    uint64_t at;
    std::vector<uint32_t> ids;
    std::vector<uint16_t> frames;
};
static std::vector<FakeGroup> g_groups;
static int g_table_reads = 0;
static bool fake_table(uint64_t g, std::vector<uint32_t> &ids, std::vector<uint16_t> &frames) {
    ++g_table_reads;
    for (const FakeGroup &f : g_groups)
        if (f.at == g) return ids = f.ids, frames = f.frames, true;
    return false;
}
static uint64_t g_stamp = 0;
static uint64_t fake_stamp(uint64_t) { return g_stamp; }
static int32_t fake_count(uint64_t g) {
    for (const FakeGroup &f : g_groups)
        if (f.at == g) return int32_t(f.ids.size());
    return -1;
}

static void test_character_lists() {
    namespace L = ps3_anim::layout;
    using ps3_anim::Entry;
    using ps3_anim::GroupList;
    g_readable.clear();
    const uint64_t image_base = 0x400000;

    // Characters (processes) with a pid at +0x44, their slots, an NPC generator.
    std::vector<uint8_t> npc(0x3000, 0), gen(0x970, 0), other(0x100, 0), slots(0x40, 0);
    put_at<uint32_t>(npc, L::kProcessPid, 77);
    put_at<uint32_t>(other, L::kProcessPid, 5);
    put_at<uint64_t>(slots, 0, addr(npc));
    put_at<uint64_t>(slots, 8, addr(other));
    put_at<uint64_t>(slots, 16, 0);   // an empty slot
    put_at<uint64_t>(npc, L::kNpcGenerator, addr(gen));
    put_at<uint64_t>(gen, 0, image_base + L::kGeneratorVtable);
    put_at<uint32_t>(gen, L::kGeneratorRow, 1);
    for (uint64_t s = 0; s < 8; ++s) put_at<uint64_t>(gen, L::kGeneratorList + 8 * s, s == 7 ? 0 : 0x10000 + s);

    // The net manager: 4 buckets + the sentinel entry; one chain bucket -> n1 -> n2 -> sentinel.
    std::vector<uint8_t> mgr(0x2000, 0), buckets(5 * 8, 0), n1(0x28, 0), n2(0x28, 0), n3(0x28, 0), n4(0x28, 0),
        sentinel(0x28, 0);
    put_at<uint64_t>(mgr, L::kHandleBuckets, addr(buckets));
    put_at<int32_t>(mgr, L::kHandleCount, 4);
    for (int b = 0; b <= 4; ++b) put_at<uint64_t>(buckets, size_t(8 * b), addr(sentinel));
    auto node = [&](std::vector<uint8_t> &n, uint32_t key, uint64_t slot, uint32_t pid) {
        put_at<uint32_t>(n, L::kNodeKey, key);
        put_at<uint64_t>(n, L::kNodeValue, slot);
        put_at<uint32_t>(n, L::kNodeValue + 8, pid);
        const uint32_t b = ps3_anim::handle_hash(key) % 4;
        uint64_t head = 0;
        std::memcpy(&head, buckets.data() + 8 * b, 8);
        put_at<uint64_t>(n, L::kNodeNext, head);   // pushed in front of its bucket's chain
        put_at<uint64_t>(buckets, 8 * b, addr(n));
    };
    node(n1, 0x1234, addr(slots, 0), 77);   // the NPC
    node(n2, 0x5678, addr(slots, 8), 6);    // pid mismatch (the process has 5)
    node(n3, 0x9abc, addr(slots, 16), 9);   // the slot holds no process
    node(n4, 0xdef0, 0, 9);                 // null slot
    for (auto *m : {&npc, &gen, &other, &slots, &mgr, &buckets, &n1, &n2, &n3, &n4, &sentinel})
        g_readable.emplace_back(m->data(), m->size());

    check(ps3_anim::handle_hash(0) == 0x4b95f515u, "handle hash: FNV-1a over 4 zero bytes");
    const uint64_t m = addr(mgr);
    check(ps3_anim::character_of_handle(fake_read, m, 0x1234) == addr(npc), "handle map: present handle -> its character");
    check(ps3_anim::character_of_handle(fake_read, m, 0x4321) == 0, "handle map: absent handle -> none");
    check(ps3_anim::character_of_handle(fake_read, m, 0x5678) == 0, "handle map: pid mismatch -> none");
    check(ps3_anim::character_of_handle(fake_read, m, 0x9abc) == 0 && ps3_anim::character_of_handle(fake_read, m, 0xdef0) == 0,
          "handle map: empty slot / null slot -> none");
    check(ps3_anim::character_of_handle(fake_read, addr(other), 0x1234) == 0, "handle map: no map (unreadable buckets) -> none");

    // The generator's list.
    GroupList l = ps3_anim::npc_list(fake_read, addr(npc), image_base);
    bool order = l.known && l.row == 1;
    for (uint64_t s = 0; s < 8; ++s) order = order && l.slot[s] == (s == 7 ? 0 : 0x10000 + s);
    check(order, "generator: generator row 1, its 8 pointers in slot order (null = no group)");
    put_at<uint64_t>(gen, 0, image_base + L::kGeneratorVtable + 8);
    check(!ps3_anim::npc_list(fake_read, addr(npc), image_base).known, "generator: wrong vtable -> no list");
    put_at<uint64_t>(gen, 0, image_base + L::kGeneratorVtable);
    put_at<uint32_t>(gen, L::kGeneratorRow, 7);
    check(!ps3_anim::npc_list(fake_read, addr(npc), image_base).known, "generator: row 7 -> no list");
    put_at<uint32_t>(gen, L::kGeneratorRow, 1);
    put_at<uint64_t>(npc, L::kNpcGenerator, 0);
    check(!ps3_anim::npc_list(fake_read, addr(npc), image_base).known && !ps3_anim::npc_list(fake_read, 0, image_base).known,
          "generator: no generator / no character -> no list");
    put_at<uint64_t>(npc, L::kNpcGenerator, addr(gen));

    // Players. Tracker 2 holds net id 13 (a room member id) whose player is `pl`; the local tracker pointer is mgr+0.
    std::vector<uint8_t> pl(0x2800, 0), block(0x40, 0), pslot(8, 0);
    put_at<uint32_t>(pl, L::kProcessPid, 41);
    put_at<uint64_t>(pslot, 0, addr(pl));
    for (uint64_t s = 0; s < 8; ++s) {
        put_at<uint64_t>(pl, L::kPlayerList + 8 * s, 0x20000 + s);
        put_at<uint64_t>(block, 8 * s, 0x30000 + s);
    }
    put_at<uint64_t>(pl, L::kWriterList, addr(block));
    const size_t t2 = L::kTrackers + 2 * L::kTrackerStride;
    put_at<uint32_t>(mgr, t2 + L::kTrackerNetId, 13);
    put_at<uint64_t>(mgr, t2 + L::kTrackerSlot, addr(pslot));
    put_at<uint32_t>(mgr, t2 + L::kTrackerPid, 41);
    put_at<uint64_t>(mgr, 0, addr(mgr, t2));   // our own player
    g_readable.emplace_back(pl.data(), pl.size());
    g_readable.emplace_back(block.data(), block.size());
    g_readable.emplace_back(pslot.data(), pslot.size());
    const GroupList w = ps3_anim::player_list(fake_read, m, 13, true), r = ps3_anim::player_list(fake_read, m, 13, false);
    check(w.known && w.row == 0 && w.slot[0] == 0x30000 && w.slot[6] == 0x30006, "player list: Write of our own player -> its writer block (+0x2730)");
    check(r.known && r.row == 0 && r.slot[0] == 0x20000 && r.slot[6] == 0x20006, "player list: Read -> the row-0 list (+0x338)");
    put_at<uint64_t>(mgr, 0, addr(mgr, L::kTrackers));   // another player is ours: tracker 2's events are relays
    check(ps3_anim::player_list(fake_read, m, 13, true).slot[0] == 0x20000, "player list: Write of a relayed player -> the receiver's list");
    check(!ps3_anim::player_list(fake_read, m, 14, false).known && !ps3_anim::player_list(fake_read, m, 0, false).known,
          "player list: unknown net id -> no list");

    // Rows 1..6 over ListGroups: a group counts only under the name its row gives that slot.
    g_groups = {{0x10001, {0x1a1c52d3, 0x298449e7, 0x55c118a9, 0xc490458f}, {1, 10, 101, 1}}};   // npc-normal-base
    g_table_reads = 0;
    ps3_anim::ListGroups lg;
    lg.read_table = fake_table;
    lg.count_of = fake_count;
    Entry e;
    uint32_t frames = 0;
    lg.object = ps3_anim::npc_list(fake_read, addr(npc), image_base);   // row 1: slot 1 = npc-normal-base
    check(lg.ps3_bind_pose(false, e, frames) && e.code == 1 && e.index == 0 && frames == 1,
          "row 1: object bind pose = npc-normal-base (slot 1) index 0");
    check(lg.to_ps3(false, Entry{1, 2, 0}, e, frames) && frames == 101 && !lg.to_ps3(false, Entry{1, 3, 0}, e, frames),
          "row 1: npc-normal-base 0..2 cross, null-base (3) not");
    check(!lg.to_ps3(true, Entry{1, 2, 0}, e, frames), "the player form does not use the object's list");
    lg.object.row = 2;   // row 2 names npc-normal-base in slot 1 too
    check(lg.ps3_bind_pose(false, e, frames) && e.code == 1, "row 2: npc-normal-base in slot 1");
    check(g_table_reads == 1, "a group's table is read once per (address, name, count)");
    // A group loaded anew at the same address with the same count: its stamp differs, so its table is read again.
    lg.stamp_of = fake_stamp;
    g_stamp = 7;
    lg.ps3_bind_pose(false, e, frames);
    check(g_table_reads == 2, "stamp given: the first look reads the table again");
    lg.ps3_bind_pose(false, e, frames);
    check(g_table_reads == 2, "same stamp: no new read");
    g_stamp = 8;
    check(lg.ps3_bind_pose(false, e, frames) && e.code == 1 && g_table_reads == 3,
          "same address and count, new stamp: the table is read again");
    lg.stamp_of = nullptr;
    lg.object.row = 3;   // row 3: slot 1 is anim-fight-soldier: this table is not that group
    check(!lg.ps3_bind_pose(false, e, frames) && !lg.to_ps3(false, Entry{1, 0, 0}, e, frames),
          "row 3: the slot's group is not the row's name -> not proven, no bind pose");
    lg.object.row = 4;   // row 4: slot 1 is npc-normal-base again
    check(lg.ps3_bind_pose(false, e, frames) && e.code == 1, "row 4: npc-normal-base in slot 1");
    for (uint32_t row : {5u, 6u}) {
        lg.object.row = row;   // rows 5 / 6: only slot 0 is named, by a group neither side has
        check(!lg.ps3_bind_pose(false, e, frames) && !lg.to_ps3(false, Entry{1, 1, 0}, e, frames),
              row == 5 ? "row 5: no group the PS3 knows" : "row 6: no group the PS3 knows");
    }
    lg.object.row = 1;

    // An unknown handle: no list, so a PC -> PS3 blob carries no group-bound content, and a PS3 blob becomes the PC
    // bind pose; never another row's groups.
    lg.object = ps3_anim::npc_list(fake_read, ps3_anim::character_of_handle(fake_read, m, 0x4321), image_base);
    const Bits pc = pc_tree(false, {Entry{1, 1, 0}}, true, true, {leaf(0, 341), kEnd});
    Bits out, back;
    check(!lg.object.known && ps3_anim::pc_to_ps3(pc, false, lg, out) == ps3_anim::Outcome::no_leaves,
          "fallback: unknown handle -> header only, not a converted blob");
    lg.object = ps3_anim::npc_list(fake_read, addr(npc), image_base);
    check(ps3_anim::pc_to_ps3(pc, false, lg, out) == ps3_anim::Outcome::same_tree, "known handle -> converted blob");
    lg.object = GroupList{};
    check(ps3_anim::ps3_to_pc(out, false, lg, back) == ps3_anim::Outcome::bind_only, "fallback: unknown handle on Read -> bind pose only");
    g_readable.clear();
}

int main() {
    test_anim_groups();
    test_character_lists();
    test_grenade();
    test_explode();
    test_kill_info();
    test_guards();
    test_dropped_pickup();
    test_ownership_and_framing();
    test_anim_index_layouts();
    test_skins();
    test_boosters();
    test_phase_rules();
    test_v1_v4();
    test_round_trips();
    test_fallbacks();
    std::printf("%d of %d checks passed\n", checks - failures, checks);
    return failures ? 1 : 0;
}
