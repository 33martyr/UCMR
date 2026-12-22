// Checks the matchmaking rules shared with PS3 players (src/u2mp/ps3_matchmaking.h) without the game.
#include <cstdio>
#include <cstring>
#include <limits>

#include "../src/u2mp/ps3_matchmaking.h"

using namespace u2mp::ps3_mm;

static int failures = 0, checks = 0;
static void check(bool ok, const char *what) {
    ++checks;
    if (ok) return;
    ++failures;
    std::printf("FAILED: %s\n", what);
}

// A made-up playlist table in the converted layout, at an address that is 8-aligned.
struct Table {
    alignas(8) uint8_t bytes[1024] = {};
    size_t end = 16;
    void w32(size_t o, uint32_t v) { std::memcpy(bytes + o, &v, 4); }
    void w64(size_t o, uint64_t v) { std::memcpy(bytes + o, &v, 8); }
    uint64_t address(size_t o) const { return uint64_t(reinterpret_cast<uintptr_t>(bytes + o)); }
};

static void row(Table &t, uint32_t id, int min, int max, int party, uint32_t kind, uint32_t available, int skill,
                size_t games) {
    const size_t r = t.end;
    t.w32(r, id);
    t.w32(r + 0x14, uint32_t(min));
    t.w32(r + 0x18, uint32_t(max));
    t.w32(r + 0x1c, uint32_t(party));
    t.w32(r + 0x20, kind);
    t.w32(r + 0x24, available);
    const size_t tail = (r + 0x28 + 7) & ~size_t(7);
    if (games) t.w64(tail, t.address(games));
    t.w32(tail + 12, uint32_t(skill));
    t.end = tail + 16 + 12;
}

static void test_tables() {
    Table t;
    t.w32(0, 4);
    t.w64(8, t.address(16));
    t.w32(800, 2);
    t.w64(808, t.address(816));
    t.w32(816, 0x11);
    t.w32(820, 5);
    t.w32(824, 0x22);
    t.w32(828, 7);
    row(t, 0xa1, 6, 10, 5, 1, 2, 2, 800);
    row(t, 0xa2, 6, 10, 5, 1, 4, 0, 0);   // not offered by this release
    row(t, 0xa3, 2, 3, 3, 0, 3, -1, 0);
    row(t, 0xa4, 8, 10, 5, 1, 2, 0, 800);
    const auto lists = read_playlists(t.bytes);
    check(lists.size() == 3, "playlists: a row for another release is left out");
    if (lists.size() == 3) {
        check(lists[0].id == 0xa1 && lists[1].id == 0xa3 && lists[2].id == 0xa4, "playlists: order kept");
        check(lists[0].min_players == 6 && lists[0].max_players == 10 && lists[0].max_party == 5, "playlists: limits");
        check(!lists[0].tiered && lists[0].skill_index == 2 && lists[1].tiered && lists[1].skill_index == -1,
              "playlists: skill or tier");
        check(lists[0].games.size() == 2 && lists[0].games[1].id == 0x22 && lists[0].games[1].weight == 7 &&
                  lists[1].games.empty(),
              "playlists: weighted games");
    }
    check(read_playlists(nullptr).empty(), "playlists: none without a table");
    t.w32(16 + 0x18, 900);
    check(read_playlists(t.bytes).empty(), "playlists: a table that is none is refused");

    Table c;
    c.w32(0, 2);
    c.w64(8, c.address(16));
    c.w32(16, 30);
    c.w32(20, 1);
    c.w32(24, 150);
    c.w32(32, 10);
    c.w32(36 + 16, 40);
    const auto rows = read_criteria(c.bytes);
    check(rows.size() == 2 && rows[0].tolerance == 30 && rows[0].same_region && rows[0].ping_limit == 150 &&
              rows[0].skill_window == 10 && rows[1].tolerance == 0 && !rows[1].same_region && rows[1].skill_window == 40,
          "criteria rows");
}

static const Filter *find(const std::vector<Filter> &f, uint16_t attribute, uint8_t op) {
    for (const Filter &x : f)
        if (x.attribute == attribute && x.op == op) return &x;
    return nullptr;
}

static void test_search() {
    check(room_key(0x0009004e, 1, 3, false) == 0x0019004e, "key: Deathmatch as seen from an RPCS3 player");
    check(room_key(0x0009004e, 1, 3, true) == 0x0019304e, "key: with map packs");

    Playlist skill, tier;
    skill.skill_index = 2;
    tier.tiered = true;
    const float words[4] = {1.5f, 0.0f, 12.9f, std::numeric_limits<float>::quiet_NaN()};
    check(skill_value(skill, 3, words, 40) == 12, "skill: the whole part of the playlist's word");
    skill.skill_index = 3;
    check(skill_value(skill, 3, words, 40) == 0, "skill: an unreadable word is 0");
    check(skill_value(tier, 0, words, 40) == 1 && skill_value(tier, 3, words, 40) == 3 && skill_value(tier, 9, words, 40) == 4,
          "tier: 1 to 4");

    OwnRoomData own;
    own.key = 7;
    own.skill = 5;
    auto f = search_filters(own, {0, false, 0, 10}, 0);
    check(f.size() == 3, "filters: key and both skill bounds only");
    check(find(f, kKey, kEqual) && find(f, kKey, kEqual)->value == 7, "filters: key");
    check(find(f, kSkill, kAtLeast) && find(f, kSkill, kAtLeast)->value == 0 && find(f, kSkill, kAtMost) &&
              find(f, kSkill, kAtMost)->value == 15,
          "filters: skill window, not under 0");
    f = search_filters(own, {0, false, 0, 0}, 4);
    check(find(f, kSkill, kAtLeast)->value == 5 && find(f, kSkill, kAtMost)->value == 5, "filters: window 0 is exact");
    own.tiered = true;
    own.skill = 3;
    f = search_filters(own, {30, true, 0, 40}, 1);
    check(f.size() == 8, "filters: at most eight");
    check(find(f, kSkill, kAtLeast)->value == 2 && find(f, kSkill, kAtMost)->value == 3, "filters: tier downwards only");
    check(find(f, kRegion, kEqual)->value == 0x75730001u, "filters: region");
    check(find(f, kLatitude, kAtMost)->value == 30 && find(f, kLatitude, kAtLeast)->value == 0, "filters: location");
}

static void test_host_or_search() {
    HostOrSearch h;
    check(!h.host(5, true, 1, 10, 3), "search first");
    check(h.host(5, true, 1, 10, 20), "host by chance");
    check(!h.host(5, true, 1, 10, 20), "after hosting: search");
    for (int i = 0; i < 5; ++i) h.no_room();
    check(h.host(5, true, 1, 10, 3) && h.row() == 0, "host after the last row, then from the first row");
    check(h.host(5, true, 3, 3, 1), "a full party always hosts");
    HostOrSearch n;
    for (int i = 0; i < 5; ++i) n.no_room();
    check(!n.host(5, false, 1, 10, 0) && n.row() == 0, "a player who cannot host searches again");
    check(pause_ticks(0) == 300 && pause_ticks(600) == 900 && pause_ticks(601) == 300, "pause of 1 to 3 s");
}

static void test_room() {
    check(room_score(4, 3, 3) == 24 && room_score(4, 1, 3) == 14 && room_score(4, 0, 3) == 4 && room_score(4, 0, 0) == 24,
          "score: map packs");
    check(ping_refused(300000, 150) && !ping_refused(299999, 150) && !ping_refused(900000, 0), "ping: half the round trip");
    check(gather_end(1000, 1) == 1000 + 4 * 300 && gather_end(1000, 10) == 1000 && gather_end(1000, 12) == 1000,
          "gathering ends");
}

static void test_vote() {
    check(vote_winner(4, 3, 0, false, 0) == 0 && vote_winner(4, 0, 3, false, 0) == 1, "vote: majority at once");
    check(vote_winner(4, 2, 1, false, 0) == -1 && vote_winner(4, 2, 1, true, 0) == 0, "vote: time up");
    check(vote_winner(4, 2, 2, false, 0) == 0 && vote_winner(4, 2, 2, false, 1) == 1, "vote: a tie is random");
    check(vote_winner(4, 0, 0, false, 1) == -1 && vote_winner(4, 0, 0, true, 1) == 1, "vote: nobody voted");
    const std::vector<int32_t> w{5, 0, 7};
    check(draw(w, -1, 0) == 0 && draw(w, -1, 4) == 0 && draw(w, -1, 5) == 2 && draw(w, -1, 11) == 2, "draw by weight");
    check(draw(w, 2, 9) == 0 && draw({3}, 0, 1) == -1 && draw({0, 0}, -1, 1) == -1, "draw without one entry");
    check(vote_ticks_left(5000, 2000) == 3000 && vote_ticks_left(900000, 2000) == kVoteTicks &&
              vote_ticks_left(1000, 2000) == kVoteTicks,
          "vote: the deadline on our clock");
}

static void test_member_data() {
    uint8_t d[kMemberDataSize] = {};
    const float skills[4] = {1.0f, 0.0f, 12.5f, 0.0f};
    const int16_t recent[4] = {283, 0, -1, -1};
    put_member_history(d, skills, recent);
    check(d[0x14] == 0x3f && d[0x15] == 0x80 && d[0x1c] == 0x41 && d[0x1d] == 0x48, "0x59: skill words big-endian");
    check(d[0x24] == 1 && d[0x25] == 27 && d[0x28] == 0xff && d[0x2b] == 0xff && d[0x2c] == 0, "0x59: recent games");
    const auto back = member_recent_games(d, sizeof d);
    check(back[0] == 283 && back[1] == 0 && back[2] == -1, "0x59: recent games read back");
    const uint8_t old_pc[kMemberDataSize] = {};
    check(member_recent_games(old_pc, sizeof old_pc)[0] == -1 && member_recent_games(d, 10)[0] == -1, "0x59: no list");
    check(game_weight(10, 3, 2, 1) == 4 && game_weight(3, 4, 1, 1) == 1 && game_weight(0, 0, 1, 1) == 1, "weights");
}

static void test_messages() {
    const auto open = vote_open({12, 283, 0x01020304});
    VoteOpen o;
    check(open.size() == 0x10 && open[1] == 12 && open[2] == 1 && open[3] == 27 && open[0xc] == 1 && open[0xf] == 4,
          "0x112 layout");
    check(parse_vote_open(open.data(), open.size(), o) && o.a == 12 && o.b == 283 && o.deadline == 0x01020304,
          "0x112 read back");
    check(!parse_vote_open(open.data(), 0xf, o), "0x112 too short");

    const auto cast = vote_cast(0x1122334455667788ull, 1);
    uint32_t choice = 9;
    check(cast.size() == 0x10 && cast[0] == 0x11 && cast[0xb] == 1, "0x10a layout");
    check(parse_vote_cast(cast.data(), cast.size(), choice) && choice == 1, "0x10a read back");
    const auto bad = vote_cast(1, 2);
    check(!parse_vote_cast(bad.data(), bad.size(), choice), "0x10a: a choice above 1 is ignored");

    const auto result = vote_result({5, 77, 1800000000});
    VoteResult r;
    check(result.size() == 0x18 && result[7] == 5 && result[0xb] == 77, "0x109 layout");
    check(parse_vote_result(result.data(), result.size(), r) && r.room == 5 && r.net_game == 77 && r.start == 1800000000,
          "0x109 read back");
    check(ticks_until(110, 100) == 3000 && ticks_until(100, 100) == 0 && ticks_until(500, 100) == kCountdownTicks,
          "0x109: the time left");
}

int main() {
    test_tables();
    test_search();
    test_host_or_search();
    test_room();
    test_vote();
    test_member_data();
    test_messages();
    std::printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
