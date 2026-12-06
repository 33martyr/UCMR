// u2mp peer rule tests (gow3_pc/src/u2mp/peer_rules.h). Build: ninja -C gow3_pc/out/gpu u2mp-peer-rules-test
// The unreachable list (spec parity-i-connection.md I4: 32 slots, oldest overwritten, duplicates kept, cleared on a
// new online session), the "dead before active" rule and the four bar colours of the matchmaking rows (I5); PC or PS3
// (crossplay-ps3.md L1: first-byte rule, silence rule, a PC is never a PS3) and the PS3 ping / pong and log limit
// (ps3_link.h).
#include "../src/u2mp/peer_rules.h"
#include "../src/u2mp/ps3_link.h"

#include <cstdio>
#include <string>
#include <vector>

using u2mp::peer_rules::UnreachableList;

static int failures = 0;

static void check(bool ok, const char *what) {
    if (!ok) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

int main() {
    UnreachableList list;
    check(list.size() == 0 && !list.contains("a"), "a new list is empty");
    check(!list.contains(""), "an empty id is never listed");
    list.add("a");
    list.add("b");
    check(list.contains("a") && list.contains("b") && !list.contains("c"), "listed ids are found, others not");
    list.add("a");
    check(list.size() == 3, "a duplicate takes its own slot");

    // 32 slots: entries 33 and 34 overwrite the two oldest ("a", "b"); the second "a" (entry 3) stays.
    list.clear();
    for (int i = 0; i < 32; ++i) list.add("p" + std::to_string(i));
    check(list.size() == 32 && list.contains("p0") && list.contains("p31"), "32 entries all kept");
    list.add("x");
    check(list.size() == 32 && !list.contains("p0") && list.contains("p1") && list.contains("x"),
          "the 33rd entry overwrites the oldest");
    list.add("y");
    check(!list.contains("p1") && list.contains("p2") && list.contains("y"), "the 34th overwrites the next oldest");
    for (int i = 0; i < 30; ++i) list.add("z");
    check(list.contains("x") && list.contains("y") && !list.contains("p31"), "the ring wraps in order");
    list.clear();
    check(list.size() == 0 && !list.contains("x") && !list.contains("z"), "clear empties the list");

    using u2mp::peer_rules::dead_means_unreachable;
    check(dead_means_unreachable(false, false), "dead before ever active: unreachable");
    check(!dead_means_unreachable(true, false), "dead after being active: not unreachable");
    check(!dead_means_unreachable(false, true), "ended by us: not unreachable");

    using u2mp::peer_rules::bars_colour;
    check(bars_colour(U2O_PEER_INACTIVE) == 0x800000FFu, "inactive colour");
    check(bars_colour(U2O_PEER_PENDING) == 0x80FF0000u, "pending colour");
    check(bars_colour(U2O_PEER_ACTIVE) == 0x8000FF00u, "active colour");
    check(bars_colour(U2O_PEER_DEAD) == 0x80808080u, "dead is grey");
    check(bars_colour(-1) == 0x80808080u, "no record is grey");

    // Bars from half the round trip (a PS3 peer's latency is already half): round trips 98..400 ms.
    using u2mp::peer_rules::bars_of;
    const uint32_t rtt[9] = {98, 99, 100, 158, 160, 238, 240, 398, 400}, want[9] = {5, 5, 4, 4, 3, 3, 2, 2, 1};
    bool bars_ok = true;
    for (int i = 0; i < 9; ++i) bars_ok = bars_ok && bars_of(rtt[i] / 2) == want[i];
    check(bars_ok, "bars of rtt / 2: 98 99 100 158 160 238 240 398 400 ms -> 5 5 4 4 3 3 2 2 1");

    // PC or PS3 (crossplay-ps3.md L1): the first byte of a PS3 datagram is the packet kind 0..5, a PC's datagrams
    // start with "U2MP" (0x55 ...).
    using u2mp::peer_rules::datagram_origin;
    using u2mp::peer_rules::Origin;
    using u2mp::peer_rules::PeerKind;
    const uint8_t pc_hello[] = {0x55, 0x32, 0x4d, 0x50, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    const uint8_t ps3_ping[] = {4, 0x41, 0x20, 0x00, 0x00};
    const uint8_t ps3_data[] = {0, 0x80, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00};
    const uint8_t other[] = {0x99, 1, 2};
    const uint8_t u_only[] = {0x55, 0x00};
    check(datagram_origin(pc_hello, sizeof pc_hello) == Origin::Pc, "a U2MP datagram is a PC's");
    check(datagram_origin(ps3_ping, sizeof ps3_ping) == Origin::Ps3, "kind 4 first: a PS3's");
    check(datagram_origin(ps3_data, sizeof ps3_data) == Origin::Ps3, "kind 0 first: a PS3's");
    for (uint8_t k = 0; k <= 5; ++k) check(datagram_origin(&k, 1) == Origin::Ps3, "kinds 0..5 are PS3 kinds");
    const uint8_t six = 6;
    check(datagram_origin(&six, 1) == Origin::Unknown, "kind 6 is nobody's");
    check(datagram_origin(other, sizeof other) == Origin::Unknown, "other bytes: unknown");
    check(datagram_origin(u_only, sizeof u_only) == Origin::Unknown, "0x55 without the whole magic: unknown, never PS3");
    check(datagram_origin(pc_hello, 0) == Origin::Unknown, "an empty datagram: unknown");

    PeerKind pc;
    check(pc.on_datagram(pc_hello, sizeof pc_hello) == 0 && pc.pc && !pc.ps3, "a PC hello makes a PC");
    check(pc.on_datagram(ps3_ping, sizeof ps3_ping) == 0 && !pc.ps3, "a PC is never made a PS3 by a datagram");
    check(!pc.on_silence(true, 1.0, 100.0) && !pc.ps3, "a PC is never made a PS3 by silence");

    PeerKind ps3;
    check(ps3.on_datagram(ps3_ping, sizeof ps3_ping) == 1 && ps3.ps3 && !ps3.pc, "a PS3 ping makes a PS3");
    check(ps3.on_datagram(ps3_data, sizeof ps3_data) == 0 && ps3.ps3, "reported once");
    check(*ps3.why != 0, "the reason is named");

    PeerKind quiet;
    check(!quiet.on_silence(true, 0.0, 100.0), "silence counts only while the link is active");
    check(!quiet.on_silence(false, 1.0, 100.0), "silence counts only for a watched party member");
    check(!quiet.on_silence(true, 10.0, 12.9), "under 3 s of silence: nothing yet");
    check(quiet.on_silence(true, 10.0, 13.0) && quiet.ps3, "3 s of silence after the link came up: a PS3");
    check(!quiet.on_silence(true, 10.0, 20.0), "made a PS3 once");
    check(quiet.on_datagram(pc_hello, sizeof pc_hello) == -1 && quiet.pc && !quiet.ps3,
          "a PC hello after the silence guess: a PC after all");
    check(!quiet.on_silence(true, 10.0, 30.0) && !quiet.ps3, "and it stays a PC");

    // The game link: only a PS3 heard in PS3 form or named by presence, never by silence alone, never a PC.
    using u2mp::peer_rules::ps3_game_link;
    PeerKind silent;
    silent.on_silence(true, 10.0, 13.0);
    check(silent.ps3 && !ps3_game_link(silent, false, false), "a PS3 by silence alone: no game link (still listed)");
    check(ps3_game_link(silent, true, false), "a PS3 heard in PS3 form: game link");
    check(ps3_game_link(silent, false, true), "a PS3 by presence: game link");
    check(ps3_game_link(ps3, false, false) == false && ps3_game_link(ps3, true, false), "a PS3 by datagram: link once heard");
    check(!ps3_game_link(pc, true, true), "a PC never gets a game link");
    silent.on_datagram(pc_hello, sizeof pc_hello);
    check(!ps3_game_link(silent, true, true), "a silence PS3 that turned out a PC: no game link");

    PeerKind early;
    check(early.on_datagram(other, sizeof other) == 0 && !early.ps3 && !early.pc, "unknown data decides nothing");
    check(early.on_datagram(pc_hello, sizeof pc_hello) == 0 && early.pc, "then the PC hello decides");

    // PS3 ping / pong (TRANSPORT-INTERFACE.md 2: 4 {f32 now} -> 5 {f32 echo}), byte 0 is the kind.
    using u2mp::ps3_link::pong_for;
    std::vector<uint8_t> pong;
    check(pong_for(ps3_ping, sizeof ps3_ping, pong) && pong.size() == 5 && pong[0] == 5 && pong[1] == 0x41 &&
              pong[2] == 0x20 && pong[3] == 0 && pong[4] == 0,
          "the pong is kind 5 with the ping's f32 echoed");
    const uint8_t ping_words[] = {4, 0x3f, 0x80, 0x00, 0x00, 0, 0, 0};
    check(pong_for(ping_words, sizeof ping_words, pong) && pong.size() == 8 && pong[0] == 5 && pong[1] == 0x3f &&
              pong[2] == 0x80,
          "a word-padded ping gets a pong of the same size");
    check(!pong_for(ps3_data, sizeof ps3_data, pong), "no pong for data");
    check(!pong_for(ps3_ping, 4, pong), "no pong for a ping without its f32");
    const uint8_t pong_in[] = {5, 0x41, 0x20, 0, 0};
    check(!pong_for(pong_in, sizeof pong_in, pong), "no pong for a pong");

    using u2mp::ps3_link::hex;
    check(hex(ps3_ping, sizeof ps3_ping) == "04 41 20 00 00", "hex dump");
    check(hex(ps3_ping, sizeof ps3_ping, 2) == "04 41 ...", "hex dump cut after max bytes");
    check(hex(ps3_ping, 0).empty(), "empty hex dump");
    check(std::string(u2mp::ps3_link::kind_name(4)) == "ping" && std::string(u2mp::ps3_link::kind_name(9)) == "unknown",
          "kind names");

    // The log limit: the first datagrams of a kind dumped, then one summary per period.
    using u2mp::ps3_link::Trace;
    Trace trace(2, 10.0);
    Trace::Count c;
    check(trace.note(4, 5, 0.0, c) == Trace::Dump && trace.note(4, 5, 0.1, c) == Trace::Dump, "the first two dumped");
    check(trace.note(0, 40, 0.2, c) == Trace::Dump, "each kind has its own dumps");
    check(trace.note(4, 5, 1.0, c) == Trace::None && trace.note(4, 8, 5.0, c) == Trace::None, "then quiet");
    check(trace.note(4, 5, 11.0, c) == Trace::Summary && c.n == 3 && c.min == 5 && c.max == 8 && c.since == 1.0,
          "a summary after the period: count and sizes");
    check(trace.note(4, 5, 12.0, c) == Trace::None, "counting starts again");
    Trace wide;
    int dumps = 0;
    for (int i = 0; i < 20; ++i) dumps += wide.note(0, 10, 0.0, c) == Trace::Dump;
    check(dumps == 8, "8 dumps per kind by default");

    // A party room owned by a PS3 (stretch 1b): who counts as a PS3 owner, when its party is left, the list order.
    using u2mp::peer_rules::owner_is_ps3;
    using u2mp::peer_rules::party_order;
    using u2mp::peer_rules::ps3_owner_unreachable;
    check(!owner_is_ps3(PeerKind{}, false), "an unknown owner is no PS3");
    check(owner_is_ps3(PeerKind{}, true), "PS3 presence: a PS3 owner");
    check(owner_is_ps3(ps3, false), "PS3 datagrams: a PS3 owner");
    check(!owner_is_ps3(pc, true), "a PC (U2MP heard) is never a PS3 owner, whatever its presence");
    check(!owner_is_ps3(quiet, false), "nor one that was a PS3 by silence and then sent U2MP");
    check(!ps3_owner_unreachable(0, 20.0, 20.0, false, false, false), "the limit itself: not yet");
    check(ps3_owner_unreachable(0, 20.1, 20.0, false, false, true), "no link in 20 s: left, even with PS3 presence");
    check(!ps3_owner_unreachable(0, 60.0, 20.0, true, true, false), "link up and PS3 packets: stays");
    check(!ps3_owner_unreachable(0, 60.0, 20.0, true, false, true), "link up, PS3 presence, no packets yet: stays");
    check(ps3_owner_unreachable(0, 20.1, 20.0, true, false, false),
          "a silent owner taken for a PS3 by silence alone: left after the limit (a PC that turned us away)");
    check((party_order(5, {7, 5, 2, 9}) == std::vector<uint16_t>{5, 2, 7, 9}), "owner first, then by member id");
    check((party_order(1, {1}) == std::vector<uint16_t>{1}), "the owner alone");
    check((party_order(3, {4, 4, 3}) == std::vector<uint16_t>{3, 4}), "no member twice");
    check((party_order(2, {}) == std::vector<uint16_t>{2}), "an owner not yet in the member list still comes first");

    if (failures) return 1;
    std::printf("u2mp peer rules: all tests passed\n");
    return 0;
}
