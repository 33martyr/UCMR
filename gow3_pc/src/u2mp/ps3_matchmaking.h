// u2mp matchmaking rules as a PS3 (Uncharted 2 1.10) applies them: the room key and attributes, the search filters of a
// criteria row, when to host and when to search, which room to take, how long a host gathers, the vote and its messages.
// A PC and an RPCS3 player find each other only when both follow the same rules (u2mp/docs/spec/crossplay-ps3.md
// section 14). Written from a behaviour description; every table (playlists, criteria rows) is read from the player's own
// game data. Game-free and header-only, so tests/test_u2mp_ps3_matchmaking.cpp checks it without the game.
#pragma once
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "ps3_session.h"

namespace u2mp::ps3_mm {

constexpr uint32_t kTicks = 300;   // net clock ticks per second

// ---- the player's tables (converted game data: little-endian, 8-byte pointers) -------------------------------------
constexpr uint32_t kPlaylistsId = 0xc1b0be0d, kCriteriaId = 0xb25ab071;

template <typename T> T at(uintptr_t p) {
    T v;
    std::memcpy(&v, reinterpret_cast<const void *>(p), sizeof v);
    return v;
}

struct WeightedGame {
    uint32_t id = 0;       // the net game's name id
    int32_t weight = 0;
};
struct Playlist {
    uint32_t id = 0;
    int32_t min_players = 0, max_players = 0, max_party = 0;
    bool tiered = false;        // co-op: rooms are told apart by the co-op difficulty, not by skill
    int32_t skill_index = -1;   // which of the four skill words counts, -1 none
    std::vector<WeightedGame> games;
};

// The playlists of a data table {s32 count, pointer to the rows}, in the order that gives the playlist index of the room
// key. The rows are packed: 10 words, then two pointers with words behind them, each pointer on its natural alignment.
// Rows this kind of release does not offer are left out (`release` = its availability bits). A table that does not look
// like one gives an empty list.
inline std::vector<Playlist> read_playlists(const uint8_t *symbol, uint32_t release = 3) {
    constexpr int32_t kMaxRows = 32, kMaxGames = 512;
    std::vector<Playlist> out;
    if (!symbol) return out;
    const uintptr_t base = reinterpret_cast<uintptr_t>(symbol);
    const int32_t count = at<int32_t>(base);
    uintptr_t row = uintptr_t(at<uint64_t>(base + 8));
    if (count <= 0 || count > kMaxRows || !row) return out;
    for (int32_t i = 0; i < count; ++i) {
        Playlist p;
        p.id = at<uint32_t>(row);
        p.min_players = at<int32_t>(row + 0x14);
        p.max_players = at<int32_t>(row + 0x18);
        p.max_party = at<int32_t>(row + 0x1c);
        p.tiered = at<int32_t>(row + 0x20) == 0;
        const uint32_t available = at<uint32_t>(row + 0x24);
        const uintptr_t tail = (row + 0x28 + 7) & ~uintptr_t(7);
        p.skill_index = at<int32_t>(tail + 12);
        if (p.max_players < 1 || p.max_players > 10 || p.min_players < 0 || p.min_players > p.max_players ||
            p.skill_index < -1 || p.skill_index > 3)
            return {};
        if (const uintptr_t games = uintptr_t(at<uint64_t>(tail))) {
            const int32_t n = at<int32_t>(games);
            const uintptr_t list = n > 0 && n <= kMaxGames ? uintptr_t(at<uint64_t>(games + 8)) : 0;
            for (int32_t k = 0; list && k < n; ++k)
                p.games.push_back({at<uint32_t>(list + 8 * uintptr_t(k)), at<int32_t>(list + 8 * uintptr_t(k) + 4)});
        }
        if (available & release) out.push_back(std::move(p));
        row = tail + 16 + 12;
    }
    return out;
}

struct Criteria {
    int32_t tolerance = 0;     // degrees around the own location, 0 = anywhere
    bool same_region = false;
    int32_t ping_limit = 0;    // ms, 0 = none
    int32_t skill_window = 0;
};
inline std::vector<Criteria> read_criteria(const uint8_t *symbol) {
    constexpr int32_t kMaxRows = 64;
    constexpr uintptr_t kRow = 0x14;
    std::vector<Criteria> out;
    if (!symbol) return out;
    const uintptr_t base = reinterpret_cast<uintptr_t>(symbol);
    const int32_t count = at<int32_t>(base);
    const uintptr_t rows = uintptr_t(at<uint64_t>(base + 8));
    if (count <= 0 || count > kMaxRows || !rows) return out;
    for (int32_t i = 0; i < count; ++i) {
        const uintptr_t r = rows + kRow * uintptr_t(i);
        out.push_back({at<int32_t>(r), at<uint32_t>(r + 4) != 0, at<int32_t>(r + 8), at<int32_t>(r + 0x10)});
    }
    return out;
}

// ---- room attributes ------------------------------------------------------------------------------------------------
enum : uint16_t { kKey = 0x4c, kPacks = 0x4d, kLatitude = 0x4e, kLongitude = 0x4f, kRegion = 0x50, kSkill = 0x51 };
enum : uint8_t { kEqual = 1, kAtMost = 4, kAtLeast = 6 };   // the room service's comparison operators

// Country (two characters) in the high half, language in the low half: what an RPCS3 set up with its defaults says.
constexpr uint32_t kDefaultRegion = uint32_t('u') << 24 | uint32_t('s') << 16 | 1u;

// 0x4C. `packs`: the party's common map packs in the PS3 form (bit 0 = map pack 1); they are part of the key only when
// the player asked for DLC matchmaking and the playlist has map-pack content (`with_packs`).
constexpr uint32_t room_key(uint32_t version, uint32_t playlist_index, uint32_t packs, bool with_packs) {
    return version | 0x10000u | (playlist_index << 20) | (with_packs ? (packs & 0xffu) << 12 : 0u);
}

// 0x51: the co-op difficulty 1..4 in a tiered playlist, else the whole part of the player's skill word (0 for a player
// who has none, or one that cannot be read).
inline int32_t skill_value(const Playlist &p, int32_t difficulty, const float (&skills)[4], int32_t rank) {
    if (p.tiered) return std::clamp(difficulty, 1, 4);
    if (p.skill_index < 0) return rank;
    const float v = skills[size_t(p.skill_index)];
    return std::isfinite(v) && v > 0.0f && v < 1e6f ? int32_t(v) : 0;
}

struct Filter {
    uint16_t attribute = 0;
    uint8_t op = 0;
    uint32_t value = 0;
};
struct OwnRoomData {
    uint32_t key = 0, region = kDefaultRegion;
    int32_t latitude = 0, longitude = 0, skill = 0;
    bool tiered = false;
};
// The search filters of criteria row `index`. The skill filters are always there: a window of 0 asks for exactly the own
// value, and in a tiered playlist the row's number is the window, downwards only.
// The room service compares unsigned numbers, so a lower location bound under 0 is asked for as 0.
inline std::vector<Filter> search_filters(const OwnRoomData &own, const Criteria &row, int32_t index) {
    const auto floor0 = [](int32_t v) { return uint32_t(std::max(v, 0)); };
    std::vector<Filter> f{{kKey, kEqual, own.key}};
    if (row.tolerance) {
        f.push_back({kLatitude, kAtLeast, floor0(own.latitude - row.tolerance)});
        f.push_back({kLatitude, kAtMost, floor0(own.latitude + row.tolerance)});
        f.push_back({kLongitude, kAtLeast, floor0(own.longitude - row.tolerance)});
        f.push_back({kLongitude, kAtMost, floor0(own.longitude + row.tolerance)});
    }
    if (row.same_region) f.push_back({kRegion, kEqual, own.region});
    if (own.skill >= 0) {
        f.push_back({kSkill, kAtLeast, floor0(own.skill - (own.tiered ? index : row.skill_window))});
        f.push_back({kSkill, kAtMost, uint32_t(own.skill + (own.tiered ? 0 : row.skill_window))});
    }
    return f;
}

// ---- member data 0x59: what a hosting PS3 reads for its vote -----------------------------------------------------------
constexpr size_t kSkillsAt = 0x14, kRecentAt = 0x24, kMemberDataSize = 48;

inline void put_member_history(uint8_t *data, const float (&skills)[4], const int16_t (&recent)[4]) {
    for (size_t i = 0; i < 4; ++i) {
        const uint32_t v = std::bit_cast<uint32_t>(skills[i]);
        for (size_t k = 0; k < 4; ++k) data[kSkillsAt + 4 * i + k] = uint8_t(v >> (24 - 8 * k));
        data[kRecentAt + 2 * i] = uint8_t(uint16_t(recent[i]) >> 8);
        data[kRecentAt + 2 * i + 1] = uint8_t(recent[i]);
    }
}
// The four games a member played last, -1 for none. Four times game 0 is a PC that does not fill the list.
inline std::array<int16_t, 4> member_recent_games(const uint8_t *data, size_t size) {
    std::array<int16_t, 4> out{-1, -1, -1, -1};
    if (!data || size != kMemberDataSize) return out;
    for (size_t i = 0; i < 4; ++i) out[i] = int16_t(uint16_t(data[kRecentAt + 2 * i] << 8 | data[kRecentAt + 2 * i + 1]));
    if (out == std::array<int16_t, 4>{}) out.fill(-1);
    return out;
}

// ---- host or search -------------------------------------------------------------------------------------------------
// Asked each time matchmaking (re)starts and after each search without a usable room: two players who start together
// still meet, because each one now and then hosts instead of searching.
class HostOrSearch {
public:
    int32_t row() const { return row_; }
    void no_room() { ++row_; }   // the pass found nothing: the next criteria row
    // `random`: any number. True: host now.
    bool host(size_t rows, bool can_host, int party, int max_players, uint32_t random) {
        hosted_ = !hosted_ && random % uint32_t(std::max(max_players, 1)) == 0;
        if (row_ >= int32_t(rows)) {
            hosted_ = true;
            row_ = 0;
        }
        if (!can_host) hosted_ = false;
        if (party >= max_players) hosted_ = true;
        return hosted_;
    }

private:
    bool hosted_ = false;
    int32_t row_ = 0;
};
// The pause before the next pass: 1 s plus up to 2 s.
constexpr uint32_t pause_ticks(uint32_t random) { return kTicks + random % (2 * kTicks + 1); }

// ---- picking and checking a room --------------------------------------------------------------------------------------
// The fullest room wins, one whose party has the same map packs before one that shares some.
constexpr int room_score(int members, uint32_t room_packs, uint32_t own_packs) {
    return members + (room_packs == own_packs ? 20 : (room_packs & own_packs) ? 10 : 0);
}
// The ping is half the round trip; a room at or above the row's limit is refused.
constexpr bool ping_refused(uint32_t round_trip_us, int32_t limit_ms) {
    return limit_ms > 0 && round_trip_us / 2000 >= uint32_t(limit_ms);
}
constexpr double kReserveAnswer = 6.0;   // seconds the owner has to answer a slot request

// ---- gathering --------------------------------------------------------------------------------------------------------
constexpr uint32_t kGatherNewRoom = 8 * kTicks, kGatherAfterMatch = 30 * kTicks;   // the reference time from now
// Seconds a host waits past the reference, by the players in the room, itself included; nobody waits in a full room.
constexpr uint8_t kGatherWait[11] = {0, 4, 8, 15, 20, 25, 30, 35, 40, 50, 0};
constexpr uint32_t gather_end(uint32_t reference, int players) {
    return reference + kTicks * kGatherWait[players < 0 ? 0 : players > 10 ? 10 : players];
}

// ---- the vote ----------------------------------------------------------------------------------------------------------
constexpr uint32_t kVoteTicks = 4500, kCountdownTicks = 4500;

// The winner (0 / 1), -1 while undecided: more than half of all players decides at once, a tie with every vote in is
// random, and when the time is up the higher count wins (again random on a tie).
constexpr int vote_winner(int players, int votes_a, int votes_b, bool time_up, uint32_t random) {
    if (votes_a > players / 2) return 0;
    if (votes_b > players / 2) return 1;
    if (!time_up && (votes_a != votes_b || votes_a + votes_b < players)) return -1;
    return votes_a > votes_b ? 0 : votes_b > votes_a ? 1 : int(random % 2);
}

// A game's weight in the draw: each time a member of the room played it lately makes it less likely, never impossible.
constexpr uint32_t kRecentPenaltyId = 0xbddc3008, kLowestWeightId = 0x75c48c5a;   // both numbers are in the game data
constexpr int32_t game_weight(int32_t weight, int times_played, int32_t penalty, int32_t lowest) {
    return std::max(lowest, weight - times_played * penalty);
}
// One draw by weight from `weights` without entry `skip` (-1: none left out); -1 when nothing has a weight.
inline int draw(const std::vector<int32_t> &weights, int skip, uint32_t random) {
    uint64_t total = 0;
    for (size_t i = 0; i < weights.size(); ++i)
        if (int(i) != skip && weights[i] > 0) total += uint64_t(weights[i]);
    if (!total) return -1;
    uint64_t left = random % total;
    for (size_t i = 0; i < weights.size(); ++i) {
        if (int(i) == skip || weights[i] <= 0) continue;
        if (left < uint64_t(weights[i])) return int(i);
        left -= uint64_t(weights[i]);
    }
    return -1;
}

// ---- messages ----------------------------------------------------------------------------------------------------------
// Big-endian payloads of the type 46 message (ps3_session.h); bytes a PS3 leaves unwritten are 0 here and never read.
enum : uint32_t { kVoteResult = 0x109, kVoteCast = 0x10a, kVoteOpen = 0x112 };
using ps3_session::get32;
using ps3_session::get64;
using ps3_session::put32;
using ps3_session::put64;

// 0x112: the two net games (PS3 indexes) and the deadline on the host's net clock.
struct VoteOpen {
    int16_t a = 0, b = 0;
    uint32_t deadline = 0;
};
inline std::vector<uint8_t> vote_open(const VoteOpen &v) {
    std::vector<uint8_t> b;
    put32(b, uint32_t(uint16_t(v.a)) << 16 | uint16_t(v.b));
    put32(b, 0);
    put64(b, v.deadline);
    return b;
}
inline bool parse_vote_open(const uint8_t *d, size_t n, VoteOpen &out) {
    if (n < 0x10) return false;
    out.a = int16_t(uint16_t(d[0] << 8 | d[1]));
    out.b = int16_t(uint16_t(d[2] << 8 | d[3]));
    out.deadline = get32(d + 0xc);
    return true;
}

// 0x10a: one player's vote, from that player to every other one.
inline std::vector<uint8_t> vote_cast(uint64_t room, uint32_t choice) {
    std::vector<uint8_t> b;
    put64(b, room);
    put32(b, choice);
    put32(b, 0);
    return b;
}
inline bool parse_vote_cast(const uint8_t *d, size_t n, uint32_t &choice) {
    if (n < 0x10) return false;
    choice = get32(d + 8);
    return choice <= 1;
}

// 0x109: the chosen net game (PS3 index) and when the match starts, in seconds of network time since 1970.
struct VoteResult {
    uint64_t room = 0;
    int32_t net_game = -1;
    int64_t start = 0;
};
inline std::vector<uint8_t> vote_result(const VoteResult &r) {
    std::vector<uint8_t> b;
    put64(b, r.room);
    put32(b, uint32_t(r.net_game));
    put32(b, 0);
    put64(b, uint64_t(r.start));
    return b;
}
inline bool parse_vote_result(const uint8_t *d, size_t n, VoteResult &out) {
    if (n < 0x18) return false;
    out.room = get64(d);
    out.net_game = int32_t(get32(d + 8));
    out.start = int64_t(get64(d + 0x10));
    return true;
}
// What is left until `start`, in ticks; never more than the full countdown (the two clocks may disagree).
constexpr uint32_t ticks_until(int64_t start, int64_t now) {
    return start <= now ? 0 : uint32_t(std::min<int64_t>((start - now) * int64_t(kTicks), kCountdownTicks));
}
// The deadline of 0x112 on our own clock, in ticks from now: the whole vote while our clock does not follow the host's.
constexpr uint32_t vote_ticks_left(uint32_t deadline, uint32_t now) {
    const int32_t left = int32_t(deadline - now);
    return left > 0 && left <= int32_t(kVoteTicks) ? uint32_t(left) : kVoteTicks;
}

}  // namespace u2mp::ps3_mm
