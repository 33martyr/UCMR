// u2mp PS3 session rules (gow3_pc/src/u2mp/ps3_session.h; its byte vectors,
// u2mp/docs/spec/crossplay-ps3.md sections 10 and 11.5). Build: ninja -C gow3_pc/out/gpu
// u2mp-ps3-session-test. No game needed.
#include "../src/u2mp/ps3_link.h"
#include "../src/u2mp/ps3_session.h"

#include <cstdio>
#include <string>
#include <vector>

namespace ps = u2mp::ps3_session;
namespace pl = u2mp::ps3_link;
using u2mp::BitStream;
using Bytes = std::vector<uint8_t>;

static int failures = 0, checks = 0;

static void check(bool ok, const char *what) {
    ++checks;
    if (!ok) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

// "2e 00000110 | 00 01" -> bytes (spaces and bars ignored).
static Bytes hex(const std::string &s) {
    Bytes out;
    int nibble = -1;
    for (char c : s) {
        int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (v < 0) continue;
        if (nibble < 0) {
            nibble = v;
        } else {
            out.push_back(uint8_t(nibble << 4 | v));
            nibble = -1;
        }
    }
    return out;
}
static Bytes zeros(size_t n) { return Bytes(n, 0); }
static Bytes cat(std::initializer_list<Bytes> parts) {
    Bytes out;
    for (const Bytes &p : parts) out.insert(out.end(), p.begin(), p.end());
    return out;
}
static Bytes npid(const std::string &id) {
    const auto a = ps::npid_bytes(id);
    return Bytes(a.begin(), a.end());
}

// The event body as the PS3 sends it: the type-46 bits of write_message, as bytes.
static Bytes body(uint32_t code, const Bytes &payload) {
    std::vector<uint32_t> words(256, 0);
    BitStream bs{words.data(), 0, uint32_t(words.size() * 32), 0};
    check(ps::write_message(bs, code, payload), "write_message fits");
    Bytes out;
    pl::to_bytes(words.data(), bs.bits, out);
    return out;
}
// The body bytes read back (R1 decoder).
static ps::ReadResult unbody(const Bytes &bytes, ps::Message &m) {
    std::vector<uint32_t> words;
    const uint32_t bits = pl::to_words(bytes.data(), bytes.size(), words);
    BitStream bs{words.data(), 0, bits, 0};
    return ps::read_message(bs, m);
}

constexpr uint64_t kRoom = 0x0000000500000012ull;

static void test_r1() {
    ps::Message m;
    check(unbody(hex("2e 00000110 00000004 00000002"), m) == ps::ReadResult::Ok, "R1 decode ok");
    check(m.code == 0x110 && m.payload == hex("00000002"), "R1 decode: code 0x110, payload 00 00 00 02");
    uint32_t mode = 0;
    check(ps::parse_word(m.payload.data(), m.payload.size(), mode) && mode == 2, "R1 decode: mode 2 (big-endian)");
    check(body(0x110, hex("00000002")) == hex("2e 00000110 00000004 00000002"), "R1 encode 0x110");
    check(unbody(hex("2e 00000114 00000000"), m) == ps::ReadResult::Ok && m.code == 0x114 && m.payload.empty(),
          "R1 empty payload");
    check(unbody(hex("2e 00000104 000001fc"), m) == ps::ReadResult::TooBig, "R1 refuses size 0x1fc");
    check(unbody(cat({hex("2e 00000104 000001fb"), zeros(0x1fb)}), m) == ps::ReadResult::Ok, "R1 takes size 0x1fb");
    check(unbody(hex("2d 00000110 00000004 00000002"), m) == ps::ReadResult::NotMessage, "R1 other type");
    check(unbody(hex("2e 00000110 00000004 0000"), m) == ps::ReadResult::Short, "R1 short payload");
}

static void test_r2_r3() {
    const Bytes payload = ps::reserve_request(kRoom, {"PlayerA", "PlayerB"});
    check(payload.size() == 0x178, "R2 size 0x178");
    const Bytes want = cat({hex("2e 00000100 00000178 0000000500000012 00000002"), npid("PlayerA"), npid("PlayerB"),
                            zeros(8 * 36), hex("00000000")});
    check(want.size() == 385, "R2 vector is 385 bytes");
    check(body(0x100, payload) == want, "R2 0x100 vector");
    check(ps::reserve_request(kRoom, {}).size() == 0x178, "R2 size whatever the count");
    ps::ReserveRequest r;
    check(ps::parse_reserve_request(payload.data(), payload.size(), r) && r.room == kRoom && r.npids.size() == 2 &&
              r.npids[0] == "PlayerA" && r.npids[1] == "PlayerB",
          "R2 decode");
    check(!ps::parse_reserve_request(payload.data(), 0x177, r), "R2 short refused");

    check(body(0x101, ps::reserve_reply(true, kRoom)) == cat({hex("2e 00000101 00000030 01"), zeros(39), hex("0000000500000012")}),
          "R3 granted vector");
    check(body(0x101, ps::reserve_reply(false, kRoom)) == cat({hex("2e 00000101 00000030 00"), zeros(39), hex("0000000500000012")}),
          "R3 refused vector");
    ps::ReserveReply rr;
    const Bytes reply = ps::reserve_reply(true, kRoom);
    check(ps::parse_reserve_reply(reply.data(), reply.size(), rr) && rr.granted && rr.room == kRoom, "R3 decode");
}

static void test_r4_r5() {
    const Bytes f = ps::follow("OwnerO", kRoom);
    check(body(0x102, f) == cat({hex("2e 00000102 00000030"), npid("OwnerO"), hex("00000000 0000000500000012")}), "R4 0x102 vector");
    check(body(0x113, f) == cat({hex("2e 00000113 00000030"), npid("OwnerO"), hex("00000000 0000000500000012")}), "R4 0x113 vector");
    ps::Follow d;
    check(ps::parse_follow(f.data(), f.size(), d) && d.owner == "OwnerO" && d.room == kRoom, "R4 decode");
    check(npid("ABCDEFGHIJKLMNOPQRS").size() == 36 && npid("ABCDEFGHIJKLMNOPQRS")[15] == 'P' &&
              npid("ABCDEFGHIJKLMNOPQRS")[16] == 0,
          "NpId: 16 characters, zeros after");

    check(body(0x110, ps::word(2)) == hex("2e 00000110 00000004 00000002"), "R5 0x110 vector");
    check(body(0x10e, ps::flag(true)) == hex("2e 0000010e 00000001 01"), "R5 0x10e vector");
    check(body(0x10d, ps::flag(true)) == hex("2e 0000010d 00000001 01"), "R5 0x10d vector");
    bool on = false;
    const Bytes zero = ps::flag(false);
    check(ps::parse_flag(zero.data(), zero.size(), on) && !on, "R5 flag 0");
    check(body(0x117, ps::room_block(kRoom)) == hex("2e 00000117 00000008 0000000500000012"), "0x117 vector");
    check(body(0x103, ps::room_block(kRoom)) == hex("2e 00000103 00000008 0000000500000012"), "0x103 vector");
    check(body(0x106, ps::player_info_request()) == cat({hex("2e 00000106 00000010"), zeros(16)}), "0x106 vector");
}

static void test_r9_options() {
    // R9 example: mode 2, net game 7, profile 0x00010203, page P, state 16, options {10, T, 0, 1, 0}.
    ps::LobbyState s;
    s.mode = 2;
    s.net_game = 7;
    s.profile = 0x00010203;
    s.page = 0xb99a3235;   // PAGE_LOBBY
    s.state = 16;
    s.options.score = 10;
    s.options.time_bits = 0x44960000;   // 1200.0
    s.options.friendly_fire = 0;
    s.options.rounds = 1;
    s.options.difficulty = 0;
    const Bytes p = ps::lobby_state(s);
    check(p.size() == 0x28, "R9 size 0x28");
    check(body(0x104, p) == hex("2e 00000104 00000028 00000002 00000007 00010203 b99a3235 00000010 0000000a 44960000 "
                                "00000000 00000001 00000000"),
          "R9 0x104 vector");
    ps::LobbyState r;
    check(ps::parse_lobby_state(p.data(), p.size(), r) && r.mode == 2 && r.net_game == 7 && r.state == 16 &&
              r.options.score == 10 && r.options.time_bits == 0x44960000 && r.options.rounds == 1,
          "R9 decode");
    // A reader takes the low 16 bits of word [1]: -1 stays -1.
    s.net_game = -1;
    const Bytes none = ps::lobby_state(s);
    check(ps::parse_lobby_state(none.data(), none.size(), r) && r.net_game == -1, "R9 net game -1");

    // crossplay-ps3.md 11.5: {score -1, time 180.0, friendly fire 1, rounds 5, difficulty 2}.
    const Bytes pc = hex("ff ff ff ff 00 00 34 43 01 00 00 00 05 00 00 00 02 00 00 00");
    const ps::Options o = ps::options_from_pc(pc.data());
    const auto words = ps::options_to_words(o);
    check(words[0] == 0xffffffffu && words[1] == 0x43340000u && words[2] == 0x01000000u && words[3] == 0x00000005u &&
              words[4] == 0x02000000u,
          "11.5: PC block -> words field by field");
    const auto back = ps::options_to_pc(ps::options_from_words(words.data()));
    check(Bytes(back.begin(), back.end()) == pc, "11.5: round trip gives the same PC block");
    // Not a word swap: the byte fields stay in the first byte of their word.
    check(words[2] != 0x00000001u, "11.5: no whole-word swap");
    check(body(0x104, ps::lobby_state([] {
              ps::LobbyState x;
              x.net_game = 36;
              return x;
          }()))[9 + 7] == 0x24,
          "11.5: index 36 -> word [1] 00000024");
    // Word [1] 0000012c (300): parsed as is; the net game map (test_u2mp_ps3_match.cpp) then finds no PC record.
    ps::LobbyState r300;
    Bytes w = ps::lobby_state(ps::LobbyState{});
    w[4] = 0, w[5] = 0, w[6] = 0x01, w[7] = 0x2c;
    check(ps::parse_lobby_state(w.data(), w.size(), r300) && r300.net_game == 300, "11.5: word [1] 0000012c -> 300");
}

static void test_r12() {
    check(body(0x105, ps::results_done(3, kRoom)) == hex("2e 00000105 00000010 00000003 00000000 0000000500000012"),
          "R12 0x105 vector");
    const Bytes p = ps::results_done(3, kRoom);
    ps::ResultsDone r;
    check(ps::parse_results_done(p.data(), p.size(), r) && r.net_id == 3 && r.room == kRoom, "R12 decode");
    check(p.size() == 16 && p[0] == 0 && p[3] == 3 && p[8] == 0 && p[15] == 0x12, "0x105 encoder: 16 bytes big-endian");

    // The host's 0x105 (results page): a fake tracker array; net ids 1, 13 (a room member id), 7.
    std::vector<uint8_t> t(10 * ps::kTrackerStride, 0);
    const uint32_t ids[3] = {1, 13, 7};
    for (size_t i = 0; i < 3; ++i) std::memcpy(t.data() + i * ps::kTrackerStride + ps::kTrackerNetId, &ids[i], 4);
    auto done = [&](size_t i) { return t[i * ps::kTrackerStride + ps::kTrackerResultsDone]; };
    ps::ResultsDone m{13, kRoom};
    check(ps::mark_results_done(t.data(), 10, m, kRoom) == 1 && done(1) == 1 && done(0) == 0 && done(2) == 0,
          "0x105: the tracker with the message's net id (13) is marked, no other");
    t[1 * ps::kTrackerStride + ps::kTrackerResultsDone] = 0;
    check(ps::mark_results_done(t.data(), 10, m, kRoom + 1) == -1 && done(1) == 0, "0x105 for another room: nothing marked");
    m.net_id = 99;
    check(ps::mark_results_done(t.data(), 10, m, kRoom) == -1 && done(0) == 0 && done(1) == 0 && done(2) == 0,
          "0x105 with an unknown net id: nothing marked");
}

static void test_r6() {
    // Room {1 (PS3 owner), 3 (PC, us)}: the tracker table holds 1 and 3.
    const std::vector<ps::RoomMember> room = {{1, "ps3owner", true}, {3, "pcplayer", false}};
    check(ps::room_ids_needed(room, "pcplayer"), "R6 room ids with a PS3 in the room");
    check(ps::game_id(room, true, "ps3owner", 1) == 1 && ps::game_id(room, true, "pcplayer", 2) == 3, "R6 net ids 1 and 3");
    check(ps::game_id(room, true, "elsewhere", 4) == 0, "R6 a player not in the room is not in the game");
    // ReadyToStart carries our id in 12 bits: 0000 0000 0011.
    std::vector<uint32_t> w(2, 0);
    BitStream bs{w.data(), 0, 64, 0};
    u2mp::write_bits(bs, ps::game_id(room, true, "pcplayer", 2), 12);
    Bytes b;
    pl::to_bytes(w.data(), bs.bits, b);
    check(b == hex("00 30"), "R6 ReadyToStart 12 bits 0000 0000 0011");
    // Without a PS3 the session's own numbers stay (PC <-> PC unchanged).
    const std::vector<ps::RoomMember> pcs = {{1, "host", false}, {2, "pcplayer", false}};
    check(!ps::room_ids_needed(pcs, "host") && ps::game_id(pcs, false, "pcplayer", 2) == 2, "R6 PC-only room keeps ids");
    check(!ps::room_ids_needed({{1, "me", true}}, "me"), "R6 only another member counts");
    // Keys: PCs keep theirs; a PS3's is above every net id.
    check(ps::member_key(3, false) == 3 && ps::member_key(3, true) == 0x1003 && ps::is_ps3_key(0x1003) &&
              !ps::is_ps3_key(3) && !ps::is_ps3_key(0xfff),
          "R6 keys");
}

// 0x104 / 0x110 values: only what a PC lobby itself can hold (crossplay-ps3.md 10.1).
static void test_lobby_values() {
    check(ps::mode_ok(0) && ps::mode_ok(3) && !ps::mode_ok(4) && !ps::mode_ok(-1) && !ps::mode_ok(0x80000000ll),
          "modes 0..3 only");
    check(ps::time_ok(0xbf800000) && ps::time_ok(0) && ps::time_ok(0x47a8c000) && !ps::time_ok(0x47a8c080),
          "time -1.0, 0 .. 86400 s");
    check(!ps::time_ok(0x7fc00000) && !ps::time_ok(0x7f800000) && !ps::time_ok(0xff800000) && !ps::time_ok(0xc0000000),
          "time: NaN, infinities, -2.0 refused");
    ps::Options o;
    o.score = 10, o.time_bits = 0x44960000, o.friendly_fire = 1, o.rounds = 255, o.difficulty = 4;
    check(ps::options_ok(o), "options at their upper bounds");
    o.score = -1, o.rounds = -1, o.difficulty = 0, o.friendly_fire = 0;
    check(ps::options_ok(o), "options 'none' values");
    ps::Options bad = o;
    bad.score = 65536;
    check(!ps::options_ok(bad), "score 65536 refused");
    bad = o, bad.score = -2;
    check(!ps::options_ok(bad), "score -2 refused");
    bad = o, bad.friendly_fire = 2;
    check(!ps::options_ok(bad), "friendly fire 2 refused");
    bad = o, bad.rounds = 256;
    check(!ps::options_ok(bad), "rounds 256 refused");
    bad = o, bad.difficulty = 5;
    check(!ps::options_ok(bad), "difficulty 5 refused");
}

// R6 trackers when the room's ids differ from the session's numbers. A member as tracker_of sees it; `apply` does what
// adding the member's tracker does: find its tracker (else the first free one) and write the id, the key and `tracked`.
struct SimMember {
    bool local;
    int32_t key;      // session number (PC) or 0x1000 + it (PS3); -1 for the local tracker
    uint32_t net_id;  // the id it gets now
    uint32_t tracked;
};
static int apply(ps::TrackerView *t, bool room_ids, SimMember &m, const std::vector<SimMember> &all) {
    std::vector<int32_t> others;
    for (const SimMember &x : all)
        if (&x != &m) others.push_back(x.local ? -1 : x.key);
    int i = ps::find_tracker(t, 10, room_ids, m.local, m.local ? -1 : m.key, m.tracked, m.net_id, others);
    for (int j = 0; j < 10 && i < 0; ++j)
        if (!t[j].used) i = j;
    if (i < 0) return -1;
    t[i] = {true, m.net_id, m.local ? -1 : m.key, m.local};
    m.tracked = m.net_id;
    return i;
}
static bool distinct_ids(const ps::TrackerView *t) {
    for (int i = 0; i < 10; ++i)
        for (int j = i + 1; j < 10; ++j)
            if (t[i].used && t[j].used && t[i].id == t[j].id) return false;
    return true;
}

static void test_tracker_identity() {
    // (a) 2 PCs + 1 PS3. Session: me 1, PS3 2, A 3. Room ids: me 1, PS3 3, A 2 (a permutation). Before the PS3 came,
    // me (slot 0, id 1) and A (slot 1, id 3) had trackers. Slot order: me, PS3, A.
    {
        ps::TrackerView t[10];
        t[0] = {true, 1, -1, true};
        t[1] = {true, 3, 3, false};
        std::vector<SimMember> all = {{true, -1, 1, 1}, {false, int32_t(ps::member_key(2, true)), 3, 0}, {false, 3, 2, 3}};
        const int me = apply(t, true, all[0], all), ps3 = apply(t, true, all[1], all), a = apply(t, true, all[2], all);
        check(me == 0 && ps3 == 2 && a == 1, "R6 reorder: me keeps slot 0, the PS3 gets a new slot, A keeps its own");
        check(t[0].id == 1 && t[1].id == 2 && t[1].key == 3 && t[2].id == 3 && t[2].key == 0x1002 && distinct_ids(t),
              "R6 reorder: every tracker on its own member, ids distinct");
        // The old rule (by the id about to be written) would have given the PS3 A's tracker.
        ps::TrackerView old[10];
        old[0] = {true, 1, -1, true};
        old[1] = {true, 3, 3, false};
        check(ps::find_tracker(old, 10, false, false, 0, 0, 3, {}) == 1, "R6 reorder: by id alone the PS3 lands on A's");
        // Next frame, same ids: nothing moves.
        check(apply(t, true, all[0], all) == 0 && apply(t, true, all[1], all) == 2 && apply(t, true, all[2], all) == 1 &&
                  distinct_ids(t),
              "R6 reorder: stable on the next pass");
    }
    // (b) A full swap: PCs A (session 2) and B (session 3) get room ids 3 and 2, a PS3 (session 4) room id 4.
    {
        ps::TrackerView t[10];
        t[0] = {true, 1, -1, true};
        t[1] = {true, 2, 2, false};
        t[2] = {true, 3, 3, false};
        std::vector<SimMember> all = {{true, -1, 1, 1}, {false, 2, 3, 2}, {false, 3, 2, 3},
                                      {false, int32_t(ps::member_key(4, true)), 4, 0}};
        const int me = apply(t, true, all[0], all), a = apply(t, true, all[1], all), b = apply(t, true, all[2], all),
                  p = apply(t, true, all[3], all);
        check(me == 0 && a == 1 && b == 2 && p == 3, "R6 swap: each member keeps its tracker, the PS3 a new one");
        check(t[1].id == 3 && t[1].key == 2 && t[2].id == 2 && t[2].key == 3 && t[3].id == 4 && distinct_ids(t),
              "R6 swap: A and B ids swapped, keys kept");
    }
    // (c) The id last written is a fallback only: not on the local tracker for another member, not on a tracker whose
    // key another member has.
    {
        ps::TrackerView t[10];
        t[0] = {true, 2, -1, true};
        t[1] = {true, 2, 9, false};
        check(ps::find_tracker(t, 10, true, false, 5, 2, 7, {-1, 9}) == -1,
              "R6 key changed: the tracker of another member's key is not taken");
        check(ps::find_tracker(t, 10, true, false, 5, 2, 7, {-1}) == 1, "R6 key changed: a stale key nobody has is taken");
        t[1].used = false;
        check(ps::find_tracker(t, 10, true, false, 5, 2, 7, {-1}) == -1, "R6: the local tracker is never another member's");
        check(ps::find_tracker(t, 10, true, false, 5, 0, 2, {-1}) == -1, "R6: never by the id about to be written");
    }
    // (d) Without the room's ids: the first tracker in use with the net id, as always.
    {
        ps::TrackerView t[10];
        t[0] = {true, 1, -1, true};
        t[1] = {false, 2, 2, false};
        t[2] = {true, 2, 7, false};
        check(ps::find_tracker(t, 10, false, false, 0, 0, 2, {}) == 2 && ps::find_tracker(t, 10, false, true, 0, 0, 1, {}) == 0 &&
                  ps::find_tracker(t, 10, false, false, 0, 0, 5, {}) == -1,
              "R6 PC-only: by net id, unused trackers skipped");
    }
}

static void test_tally() {
    ps::LinkTally t;
    t.reset({"a", "b"});
    check(!t.done() && !t.failed(), "F23 starts waiting");
    t.note("a", true);
    check(!t.done(), "F23 one linked");
    t.note("b", true);
    check(t.done() && !t.failed(), "F23 all linked");
    t.note("b", false);
    check(t.failed() && !t.done(), "F23 a zero fails");
    check(!t.note("c", true), "F23 unknown member");
}

// R8: scripted sequences.
static void test_r8() {
    using P = ps::HandshakePeer;
    ps::HostHandshake h;
    h.begin(0);
    std::vector<P> peers = {{11, true, true, false, false, false}, {12, true, true, false, false, false}};
    ps::HandshakeStep s = h.step(peers, 0.0);
    check(s.request_info.size() == 2, "R8 0x106 to every member on entry");
    check(s.start_connection == 11 && !s.done, "R8 StartConnection to the first peer only");
    s = h.step(peers, 1.0);
    check(s.start_connection == 0 && s.request_info.empty(), "R8 nothing more while the first is pending");
    peers[0].connected = true;   // its ConnectionDone
    s = h.step(peers, 2.0);
    check(s.start_connection == 12, "R8 the second StartConnection only after the first ConnectionDone");
    peers[1].connected = true;
    peers[0].player_info = true;
    s = h.step(peers, 3.0);
    check(!s.done && s.start_connection == 0, "R8 LoadLevel waits for the second PlayerInfo");
    peers[1].player_info = true;
    s = h.step(peers, 4.0);
    check(s.done, "R8 done once both have connected and sent PlayerInfo");

    // A peer whose link is not up gets no StartConnection; the 10 s retry; the give-up.
    ps::HostHandshake r;
    r.begin(0);
    std::vector<P> one = {{5, true, false, false, false, false}};
    s = r.step(one, 0.0);
    check(s.start_connection == 0 && s.request_info.size() == 1, "R8 no StartConnection before the link is up");
    one[0].linked = true;
    s = r.step(one, 1.0);
    check(s.start_connection == 5, "R8 StartConnection once linked");
    s = r.step(one, 5.0);
    check(s.start_connection == 0, "R8 no repeat before 10 s");
    s = r.step(one, 11.0);
    check(s.start_connection == 5 && s.request_info.size() == 1, "R8 StartConnection and 0x106 again after 10 s");
    s = r.step(one, 31.0);
    check(s.give_up.size() == 1 && s.give_up[0] == 5 && s.done, "R8 given up after 30 s; the others go on");
    s = r.step(one, 32.0);
    check(s.give_up.empty() && s.start_connection == 0 && s.done, "R8 given up once");

    // A member that never comes into the room.
    ps::HostHandshake a;
    a.begin(0);
    std::vector<P> absent = {{7, false, false, false, false, false}, {8, true, true, true, true, false}};
    s = a.step(absent, 1.0);
    check(!s.done && s.request_info.size() == 1 && s.request_info[0] == 8, "R8 waits for a member not in the room yet");
    s = a.step(absent, 26.0);
    check(s.give_up.size() == 1 && s.give_up[0] == 7 && s.done, "R8 an absent member is given up after 25 s");

    // Excluded (left) peers do not hold the start; a pending peer that left frees the slot.
    ps::HostHandshake e;
    e.begin(0);
    std::vector<P> left = {{1, true, true, false, false, false}, {2, true, true, false, false, false}};
    s = e.step(left, 0.0);
    check(s.start_connection == 1, "R8 first pending");
    left[0].excluded = true;
    s = e.step(left, 0.5);
    check(s.start_connection == 2, "R8 an excluded pending peer frees the slot");
    left[1].connected = left[1].player_info = true;
    s = e.step(left, 1.0);
    check(s.done, "R8 the excluded peer does not hold the start");
    check(ps::HostHandshake().step(left, 0).done == false, "R8 not running: nothing");
}

// R10 / R11 tables, one row each.
static void test_tables() {
    check(ps::incoming(0x100) == ps::Incoming::Reserve, "R10 0x100");
    check(ps::incoming(0x101) == ps::Incoming::ReserveReply, "R10 0x101");
    check(ps::incoming(0x102) == ps::Incoming::Follow, "R10 0x102");
    check(ps::incoming(0x113) == ps::Incoming::FollowRoom, "R10 0x113 (matchmaking follow)");
    check(ps::incoming(0x103) == ps::Incoming::LeaveRoom, "R10 0x103");
    check(ps::incoming(0x104) == ps::Incoming::Lobby, "R10 0x104");
    check(ps::incoming(0x105) == ps::Incoming::ResultsDone, "R10 0x105");
    check(ps::incoming(0x106) == ps::Incoming::PlayerInfo, "R10 0x106");
    check(ps::incoming(0x107) == ps::Incoming::ToMatchmaking, "R10 0x107");
    check(ps::incoming(0x108) == ps::Incoming::LeaderLeft, "R10 0x108");
    check(ps::incoming(0x115) == ps::Incoming::LeaderBack, "R10 0x115");
    check(ps::incoming(0x112) == ps::Incoming::VoteOpen && ps::incoming(0x10a) == ps::Incoming::VoteCast &&
              ps::incoming(0x109) == ps::Incoming::VoteResult,
          "R10 the vote codes");
    check(ps::incoming(0x10d) == ps::Incoming::LinkResult, "R10 0x10d");
    check(ps::incoming(0x10e) == ps::Incoming::PartyIn, "R10 0x10e");
    check(ps::incoming(0x110) == ps::Incoming::Mode, "R10 0x110");
    check(ps::incoming(0x114) == ps::Incoming::LeaderStarts, "R10 0x114");
    check(ps::incoming(0x117) == ps::Incoming::LeaderLeaves, "R10 0x117");
    check(ps::incoming(0x118) == ps::Incoming::NotOnPc && ps::incoming(0x119) == ps::Incoming::NotOnPc &&
              ps::incoming(0x11a) == ps::Incoming::NotOnPc,
          "R10 0x118..0x11a (party merge spec)");
    check(ps::incoming(0x10f) == ps::Incoming::Other && ps::incoming(0x11b) == ps::Incoming::Other, "R10 unused codes");

    // R11, each row: the encoder of the PS3 counterpart against the vector.
    using M = ps::PcMessage;
    check(ps::outgoing(M::Info).event_type == ps::kPlayerInfoType, "R11 kInfo -> PlayerInfo event");
    check(ps::outgoing(M::Roster).codes.empty() && ps::outgoing(M::Roster).event_type == 0xff, "R11 kRoster -> none");
    check(ps::outgoing(M::Mode).codes == std::vector<uint32_t>{0x110} &&
              body(ps::outgoing(M::Mode).codes[0], ps::word(2)) == hex("2e 00000110 00000004 00000002"),
          "R11 kMode -> 0x110");
    check(ps::outgoing(M::Follow).codes.size() == 3 &&
              body(ps::outgoing(M::Follow).codes[0], ps::follow("OwnerO", kRoom)) ==
                  cat({hex("2e 00000102 00000030"), npid("OwnerO"), hex("00000000 0000000500000012")}) &&
              ps::outgoing(M::Follow).codes[2] == 0x107 && body(0x107, {}) == hex("2e 00000107 00000000"),
          "R11 kFollow -> 0x102 / 0x113 / 0x107");
    check(ps::outgoing(M::Kick).room_service && ps::outgoing(M::Kick).codes.empty(), "R11 kKick -> room service only");
    check(ps::outgoing(M::Teams).codes.empty(), "R11 kTeams -> none (load / team events)");
    check(ps::outgoing(M::Ids).codes.empty(), "R11 kIds -> none (room member ids)");
    check(ps::outgoing(M::Clock).clock_datagram && ps::outgoing(M::ClockSync).clock_datagram, "R11 clock -> kind 2");
    check(ps::outgoing(M::Lobby).codes == std::vector<uint32_t>{0x104}, "R11 kLobby -> 0x104");
    check(ps::outgoing(M::Tags).codes.empty(), "R11 kTags -> none");
    check(ps::outgoing(M::PartyUp).codes == (std::vector<uint32_t>{0x11a, 0x119, 0x118}) &&
              body(0x11a, {}) == hex("2e 0000011a 00000000") &&
              body(0x118, ps::room_block(kRoom)) == hex("2e 00000118 00000008 0000000500000012"),
          "R11 kPartyUp -> 0x11a / 0x119 / 0x118");
    check(ps::outgoing(M::Reserve).codes == (std::vector<uint32_t>{0x100, 0x101}) &&
              body(0x101, ps::reserve_reply(true, kRoom)).size() == 9 + 0x30,
          "R11 kReserve -> 0x100 / 0x101");
    check(ps::outgoing(M::LeaderLeave).codes == std::vector<uint32_t>{0x117} &&
              body(0x117, ps::room_block(kRoom)) == hex("2e 00000117 00000008 0000000500000012"),
          "R11 kLeaderLeave -> 0x117");
}

int main() {
    test_r1();
    test_r2_r3();
    test_r4_r5();
    test_r9_options();
    test_r12();
    test_r6();
    test_lobby_values();
    test_tracker_identity();
    test_tally();
    test_r8();
    test_tables();
    if (failures) {
        std::printf("%d of %d checks FAILED\n", failures, checks);
        return 1;
    }
    std::printf("u2mp ps3 session: all %d checks passed\n", checks);
    return 0;
}
