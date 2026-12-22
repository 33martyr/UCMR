// u2mp frontend3: matchmaking on the PC session layer.
//
// The PS4 build lost the matchmaking page handler (it is a bare ret), the vote broadcast and the party
// mailboxes, but kept the page's widgets: the status line, the two vote rows and the player rows, all
// of which read game memory. This file drives that memory from a small state machine:
//   - the party leader starts matchmaking and tells the members (session messages),
//   - the host gathers players (on LAN a short wait; online it first finds or makes a room with
//     strangers through online.cpp),
//   - the host picks two net games of the chosen playlist, runs a vote, sends the winner,
//   - counts down and creates the match.
// Members follow the host's messages. It also replaces the vote row callback and the two "leader backs
// out" callbacks, and asks "Leave Matchmaking?" when the player presses back.
//
// Reimplemented from the behaviour description u2mp/docs/spec/frontend.md.

#include <algorithm>
#include <bit>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "frontend3.h"
#include "frontend6.h"
#include "online.h"
#include "ps3_matchmaking.h"
#include "ps3_session.h"
#include "session_api.h"
#include "start_rules.h"
#include "u2mp_internal.h"
#include "voice.h"

namespace u2mp {
namespace {

// ---- where things are in the image ----
constexpr uint64_t kNetSm = 0x14ce97c;          // s32 network state machine state
constexpr uint64_t kNetInfo = 0x104f1c8;
constexpr uint64_t kInfoCreatedByMe = 0x08;     // u8: host text vs member tips on the status line
constexpr uint64_t kInfoError = 0x1c;           // u8: host gone / kicked
constexpr uint64_t kInfoDeadline = 0x20;        // u32 clock ticks, the status line countdown
constexpr uint64_t kInfoPhase = 0x34;           // s32: 0 none, 1 gathering, 2 voting, 3 starting
constexpr uint64_t kNgm = 0x113b760;
constexpr uint64_t kNgmCurrentGame = 0x1ca0;    // s16, -1 none
constexpr uint64_t kVote = 0x113db50;           // 0x18-byte block the vote rows read
constexpr uint64_t kTipIndex = 0x113ddac;
constexpr uint64_t kNetPlayerData = 0x11474f8;
constexpr uint64_t kPlaylistId = 0x104;         // u32 in NetPlayerData

constexpr uint64_t kMenuTopIndex = 0x1010;
constexpr uint64_t kMenuPageStack = 0x9d0;
constexpr uint64_t kMenuMessageBox = 0x17d0;
constexpr uint64_t kMenuCallbackCount = 0x18ec;
constexpr uint64_t kMenuCallbacks = 0x18f0;
constexpr uint32_t kMenuCallbackMax = 128;

// Guest functions.
constexpr uint64_t kPopPage = 0x5cc6f0;
constexpr uint64_t kSetNetGame = 0x63dc30;
constexpr uint64_t kDcLookup = 0xa15e70;
constexpr uint64_t kStartMatchmaking = 0x5eba40;
constexpr uint64_t kPublishPlayerInfo = 0x64e810;

// Hooked entry points.
constexpr uint64_t kPageHandler = 0x64e910;
constexpr uint64_t kVoteRow = 0x64e8e0;
constexpr uint64_t kLeaderBackA = 0x5eba80;
constexpr uint64_t kLeaderBackB = 0x5eba30;

// Ids.
constexpr uint32_t kMatchmakingPage = 0xe35f0f1a;
constexpr uint32_t kMessageBoxPage = 0x719e9fec;
constexpr uint32_t kNetGamesTable = 0x3b9a067d;
constexpr uint32_t kTipsTable = 0xb25ab071;
constexpr uint32_t kLeaveYesId = sid("U2MP_MATCHMAKING_LEAVE");
static_assert(kLeaveYesId == 0x7d1ecad7u, "leave callback id");

// NET_SM values.
constexpr int32_t kSmServerLobby = 16;
constexpr int32_t kSmClientLobby = 17;
constexpr int32_t kSmChooseHostJoin = 18;
constexpr int32_t kSmStartMatchmaking = 19;
constexpr int32_t kSmServerVote = 20;
constexpr int32_t kSmClientVote = 21;

// Clock ticks (300 per second).
constexpr uint32_t kGatherMin = 900;          // LAN (no strangers can come): 3 s with everyone ready
constexpr uint32_t kGatherMax = 3000;         // LAN: 10 s
constexpr uint32_t kVoteTime = ps3_mm::kVoteTicks;
constexpr uint32_t kStartCountdown = ps3_mm::kCountdownTicks;   // the match is created when it reaches 0
constexpr uint32_t kTipPeriod = 2400;
constexpr uint32_t kRetryAfterFailure = 900;
constexpr uint32_t kPartyBackWait = 3000;     // a leader waits up to 10 s for its party to come back before searching
constexpr uint32_t kLeaveDelay = 90;          // a leader in a stranger's room leaves 0.3 s after telling its party

// Session message types.
enum : uint8_t {
    kMsgStart = 0x10,
    kMsgReady = 0x11,
    kMsgVoteOptions = 0x12,
    kMsgVote = 0x13,
    kMsgResult = 0x14,
    kMsgLeave = 0x15,
    kMsgLeaderBack = 0x16,
    // 0x17 is frontend6's "starting"
    kMsgBalanceKick = 0x18,   // host -> a stranger: removed to balance the teams (PS3 KickoutRoomMember); sent only
                              // by older hosts (0.10.173 and earlier), still obeyed
    kMsgNoMatchmaking = 0x1a, // leader -> a party member that comes back: we are not in matchmaking any more
    kMsgPartyLeave = 0x19,    // {u64 party room id}: that party's leader left matchmaking (PS3 0x108); the host relays it
};

// ---- game memory, little-endian and unaligned-safe ----
template <typename T> T get(uint64_t offset) {
    T v;
    std::memcpy(&v, image.base + offset, sizeof v);
    return v;
}
template <typename T> void put(uint64_t offset, T v) { std::memcpy(image.base + offset, &v, sizeof v); }
template <typename T> T get_at(uintptr_t address) {
    T v;
    std::memcpy(&v, reinterpret_cast<const void *>(address), sizeof v);
    return v;
}
template <typename T> void put_at(uintptr_t address, T v) {
    std::memcpy(reinterpret_cast<void *>(address), &v, sizeof v);
}

// Message bodies: little-endian fields appended after the type byte.
void append_s16(std::vector<uint8_t> &b, int16_t v) {
    b.push_back(uint8_t(uint16_t(v)));
    b.push_back(uint8_t(uint16_t(v) >> 8));
}
void append_u32(std::vector<uint8_t> &b, uint32_t v) {
    for (int i = 0; i < 4; ++i) b.push_back(uint8_t(v >> (8 * i)));
}
int16_t read_s16(const uint8_t *p) { return int16_t(uint16_t(p[0] | (p[1] << 8))); }
uint32_t read_u32(const uint8_t *p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

// ---- guest calls ----
void pop_page() {
    using Fn = void(U2MP_GUEST *)(void *);
    reinterpret_cast<Fn>(image.base + kPopPage)(image.base + addr::menu_manager);
}
void set_net_game(int16_t index) {
    using Fn = void(U2MP_GUEST *)(void *, int16_t, const void *, int32_t);
    reinterpret_cast<Fn>(image.base + kSetNetGame)(image.base + kNgm, index, nullptr, 10);
}
// A DC table: {s32 count, s32 pad, u8 *records}.
const uint8_t *dc_lookup(uint32_t id) {
    using Fn = void *(U2MP_GUEST *)(uint32_t);
    return static_cast<const uint8_t *>(reinterpret_cast<Fn>(image.base + kDcLookup)(id));
}
// ---- the PS3 tables ----
uint32_t random_number() { return uint32_t(std::rand()) << 15 ^ uint32_t(std::rand()); }

// A table of the server's net data (as every PS3 player on it has), else the game's own.
const uint8_t *ps3_table(uint32_t id) {
    const uint8_t *t = netpatch_value(id);
    return t ? t : dc_lookup(id);
}
int32_t data_number(uint32_t id, int32_t otherwise) {
    const uint8_t *v = ps3_table(id);
    return v ? get_at<int32_t>(uintptr_t(v)) : otherwise;
}
void start_matchmaking_page(void *call) {
    using Fn = void(U2MP_GUEST *)(void *, void *, void *);
    reinterpret_cast<Fn>(image.base + kStartMatchmaking)(call, nullptr, nullptr);
}
void publish_player_info() {
    using Fn = void(U2MP_GUEST *)();
    reinterpret_cast<Fn>(image.base + kPublishPlayerInfo)();
}

// ---- the machine (host memory) ----
struct Machine {
    bool running = false;
    bool leave_requested = false;
    bool ready_sent = false;
    bool created = false;
    uint32_t gather_start = 0;   // LAN gather
    int gather_players = 0;
    uint32_t ready_bits = 0;     // bit n: transport slot n said it is ready
    uint32_t next_tip = 0;
    int32_t logged_sm = -1;      // NET_SM the last log line showed
    int32_t seen_phase = 0;
    bool online_room = false;    // online: we host a room and gather strangers in it
    uint32_t gather_ref = 0;     // online: room creation + 8 s, after a match + 30 s (0: not set yet)
    int gather_seen = -1;        // online: the player count the last "Game starting in" line showed
    uint32_t retry_at = 0;
    uint32_t party_wait = 0;     // leader: since when it waits for its party to come back (0 none)
    uint32_t leave_at = 0;       // leader in a stranger's room: leave then (0 none)
    bool follow_leader_out = false;   // our party's leader left matchmaking: go back to it
};
Machine m;
// Host or search, and the criteria row: kept while we go from room to room, new when the leader starts matchmaking.
ps3_mm::HostOrSearch host_or_search;
bool after_match = false;        // the next gathering follows a match in the same room
bool page_installed = false;

void reset_machine() { m = Machine{}; }

uint32_t clock_now() { return session::net_ticks(); }

int32_t net_sm() { return get<int32_t>(kNetSm); }
void set_net_sm(int32_t v) { put<int32_t>(kNetSm, v); }
int32_t phase() { return get<int32_t>(kNetInfo + kInfoPhase); }
void set_phase(int32_t v) { put<int32_t>(kNetInfo + kInfoPhase, v); }
int16_t current_net_game() { return get<int16_t>(kNgm + kNgmCurrentGame); }

uint32_t top_page() {
    const uintptr_t menu = uintptr_t(image.base + addr::menu_manager);
    const int32_t top = get_at<int32_t>(menu + kMenuTopIndex);
    if (top < 0 || top > 0x40) return 0;
    const uint64_t page = get_at<uint64_t>(menu + kMenuPageStack + 8 * uint64_t(top));
    if (!page) return 0;
    return get_at<uint32_t>(uintptr_t(page) + 0x10);
}

uint32_t ticks_left() {
    const int32_t left = int32_t(get<uint32_t>(kNetInfo + kInfoDeadline) - clock_now());
    return left > 0 ? uint32_t(left) : 0;
}
void set_deadline(uint32_t ticks) { put<uint32_t>(kNetInfo + kInfoDeadline, clock_now() + ticks); }

void clear_vote() { std::memset(image.base + kVote, 0, 0x18); }

// Vote block fields.
uint8_t vote_active() { return get<uint8_t>(kVote + 0x00); }
uint8_t vote_closed() { return get<uint8_t>(kVote + 0x01); }
int32_t vote_mine() { return get<int32_t>(kVote + 0x04); }
int32_t vote_game(int option) { return get<int32_t>(kVote + 0x08 + 4 * option); }
int32_t vote_count(int option) { return get<int32_t>(kVote + 0x10 + 4 * option); }
void add_vote(int option) { put<int32_t>(kVote + 0x10 + 4 * option, vote_count(option) + 1); }

// Members only see the matchmaking page through START_MATCHMAKING; it is shown once.
void ensure_page() {
    if (top_page() != kMatchmakingPage) start_matchmaking_page(nullptr);
}

int reply_target() { return session::is_host() ? -1 : 0; }

void begin(bool host) {
    reset_machine();
    const uint32_t now = clock_now();
    m.running = true;
    m.gather_start = now;
    m.gather_players = session::member_count();
    m.ready_bits = 1;   // slot 0, the host itself, counts as ready from the start
    m.next_tip = now + kTipPeriod;
    clear_vote();
    set_phase(1);
    // Online the host searches first: the status line shows the criteria row's text until it has a room of its own
    // (then "created by me" picks the host text).
    const bool online = online::mm_online();
    put<uint8_t>(kNetInfo + kInfoCreatedByMe, host && !online ? 1 : 0);
    m.seen_phase = 1;
    log("matchmaking: started (%s)", host ? "host" : "member");
}

void open_vote(int16_t a, int16_t b, uint32_t ticks) {
    // PS3 0x4b0700 (client) / 0x4b0868 (host): the vote opening unmutes every player outside our party (spec
    // parity-j-voice-medals.md J3: the one mute flag, set when they connected).
    voice::unmute_strangers();
    put<uint8_t>(kVote + 0x00, 1);
    put<uint8_t>(kVote + 0x01, 0);
    put<uint8_t>(kVote + 0x02, 0);
    put<uint8_t>(kVote + 0x03, 0);
    put<int32_t>(kVote + 0x04, -1);
    put<int32_t>(kVote + 0x08, int32_t(a));
    put<int32_t>(kVote + 0x0c, int32_t(b));
    put<int32_t>(kVote + 0x10, 0);
    put<int32_t>(kVote + 0x14, 0);
    set_phase(2);
    set_deadline(ticks);
    // Both options start loading so the winner is ready sooner.
    frontend6::preload_net_game(true, true, true);
}

void apply_result(int16_t game, uint32_t ticks) {
    put<uint8_t>(kVote + 0x01, 1);
    set_net_game(game);
    set_phase(3);
    set_deadline(ticks);
    frontend6::preload_net_game(true, true, false);
}

// ---- host: choosing and running the vote ----

// Every player of the room can play net game `i`: the PCs load the same map, a PS3 knows it.
bool playable(int32_t i) { return session::net_game_same_map(i) && (!session::ps3_in_room() || session::ps3_game_ok(i)); }

// Two net games of the chosen playlist whose maps every PC of the session loads alike (this PC has them; a map pack
// map only when every member has the pack: session::net_game_same_map, PS3 0x49bdb8). False when none qualifies.
bool pick_two_games(int16_t &a, int16_t &b) {
    const uint8_t *table = dc_lookup(kNetGamesTable);
    if (!table) return false;
    const int32_t count = get_at<int32_t>(uintptr_t(table));
    const uint64_t records = get_at<uint64_t>(uintptr_t(table) + 8);
    if (!records || count <= 0) return false;

    // The PS3 way: the playlist's own games by their weights, less for games the room played lately.
    const ps3_mm::Playlist list = matchmaking::playlist(get<uint32_t>(kNetPlayerData + kPlaylistId));
    const std::vector<int32_t> recent = online::room_recent_games();
    const int32_t penalty = data_number(ps3_mm::kRecentPenaltyId, 1), lowest = data_number(ps3_mm::kLowestWeightId, 1);
    std::vector<int32_t> games, weights;
    for (const ps3_mm::WeightedGame &g : list.games)
        for (int32_t i = 0; i < count; ++i) {
            if (get_at<uint32_t>(uintptr_t(records) + 0x90 * uint64_t(i)) != g.id) continue;
            if (playable(i)) {
                const int32_t shared = net_game_to_ps3(i);
                const int times = shared < 0 ? 0 : int(std::count(recent.begin(), recent.end(), shared));
                games.push_back(i);
                weights.push_back(ps3_mm::game_weight(g.weight, times, penalty, lowest));
            }
            break;
        }
    if (const int first = ps3_mm::draw(weights, -1, random_number()); first >= 0) {
        const int second = ps3_mm::draw(weights, first, random_number());
        a = int16_t(games[size_t(first)]);
        b = second >= 0 ? int16_t(games[size_t(second)]) : a;
        return true;
    }

    // Without the playlist's list: every net game of its game types alike.
    std::vector<int32_t> types;
    const bool any_type = !playlist_game_types(types);
    std::vector<int32_t> pool;
    for (int32_t i = 0; i < count; ++i) {
        const int32_t type = get_at<int32_t>(uintptr_t(records) + 0x90 * uint64_t(i) + 0x0c);
        bool accepted = any_type;
        for (int32_t t : types)
            if (t == type) accepted = true;
        if (accepted && playable(i)) pool.push_back(i);
    }
    if (pool.empty()) return false;

    const size_t n = pool.size();
    a = int16_t(pool[size_t(std::rand()) % n]);
    b = a;
    if (n > 1) {
        do b = int16_t(pool[size_t(std::rand()) % n]);
        while (b == a);
    }
    return true;
}

void start_vote() {
    int16_t a = 0, b = 0;
    if (!pick_two_games(a, b)) {
        const int16_t current = current_net_game();
        a = b = current >= 0 ? current : 0;
        log("matchmaking: no game of the playlist found, voting on net game %d", a);
    }
    open_vote(a, b, kVoteTime);
    set_net_sm(kSmServerVote);
    std::vector<uint8_t> body{kMsgVoteOptions};
    append_s16(body, a);
    append_s16(body, b);
    append_u32(body, kVoteTime);
    session::send_message(-1, body);
    session::ps3_send_room(ps3_mm::kVoteOpen, ps3_mm::vote_open({int16_t(net_game_to_ps3(a)), int16_t(net_game_to_ps3(b)),
                                                                 get<uint32_t>(kNetInfo + kInfoDeadline)}));
    log("matchmaking: vote between net games %d and %d (%d players)", a, b, session::room_players());
}

// The game the votes decide on (ps3_mm::vote_winner), -1 none yet.
int majority_winner() {
    return ps3_mm::vote_winner(session::room_players(), vote_count(0), vote_count(1), false, random_number());
}

// The host takes the early end only while no net game has been chosen yet: the current net-game index is
// none (-1) or outside the *net-games* table (spec F7 clarification). Once the vote has a winner it stops.
bool early_vote_allowed() {
    const uint8_t *table = dc_lookup(kNetGamesTable);
    const int32_t count = table ? get_at<int32_t>(uintptr_t(table)) : 0;
    const uint64_t records = table ? get_at<uint64_t>(uintptr_t(table) + 8) : 0;
    const int16_t game = current_net_game();
    return !(records && game >= 0 && game < count);
}

// winner: 0 / 1 decided by the majority, -1 at the deadline (the higher count, a tie at random).
void end_vote(int winner = -1) {
    const int32_t c0 = vote_count(0), c1 = vote_count(1);
    if (winner >= 0) log("matchmaking: the vote is decided by a majority (%d / %d of %d players)", c0, c1, session::room_players());
    else winner = ps3_mm::vote_winner(session::room_players(), c0, c1, true, random_number());
    const int16_t game = int16_t(vote_game(winner));
    apply_result(game, kStartCountdown);
    std::vector<uint8_t> body{kMsgResult};
    append_s16(body, game);
    append_u32(body, kStartCountdown);
    session::send_message(-1, body);
    session::ps3_send_room(ps3_mm::kVoteResult,
                           ps3_mm::vote_result({online::match_room(), net_game_to_ps3(game),
                                                int64_t(std::time(nullptr)) + kStartCountdown / ps3_mm::kTicks}));
    log("matchmaking: votes %d / %d, net game %d wins", c0, c1, game);
}

// ---- leaving ----

// How this PC leaves: back to the party lobby (the rooms of matchmaking are left), back to our party's leader
// (it left matchmaking, PS3 0x108), or out of the party (a member's own Leave Matchmaking).
enum class Exit { Lobby, ToLeader, DropOut };

void leave(bool tell, Exit how = Exit::Lobby) {
    if (tell) {
        session::send_message(reply_target(), {kMsgLeave});
        online::ps3_party_send(ps3_session::kLeaveFlag, {});
    }
    log("matchmaking: leaving%s", how == Exit::DropOut ? " and leaving the party" : how == Exit::ToLeader ? " (our leader left)"
                                  : tell ? "" : " (the party left)");
    put<uint8_t>(kNetInfo + kInfoError, 0);
    if (how == Exit::DropOut) session::leave_party();
    else if (how == Exit::ToLeader) online::mm_leave_to_leader();
    else online::mm_leave();
    clear_vote();
    set_phase(0);
    put<uint32_t>(kNetInfo + kInfoDeadline, 0);
    set_net_sm(kSmChooseHostJoin);
    // Close the question box if it is still up, then the matchmaking page under it.
    if (top_page() == kMessageBoxPage) pop_page();
    if (top_page() == kMatchmakingPage) pop_page();
    reset_machine();
}

// The box's "Yes": only flags the request; the next update does the leaving.
U2MP_GUEST void leave_yes(void *) { m.leave_requested = true; }

// Adds the Yes callback to the menu's callback table once, so the box's answer reaches us.
void register_leave_yes() {
    const uintptr_t menu = uintptr_t(image.base + addr::menu_manager);
    const uint32_t count = get_at<uint32_t>(menu + kMenuCallbackCount);
    const uint32_t seen = count < kMenuCallbackMax ? count : kMenuCallbackMax;
    for (uint32_t i = 0; i < seen; ++i)
        if (get_at<uint32_t>(menu + kMenuCallbacks + 0x18 * uint64_t(i)) == kLeaveYesId) return;
    if (count >= kMenuCallbackMax) {
        log("matchmaking: menu callback table full, Leave Matchmaking answers are not seen");
        return;
    }
    const uintptr_t entry = menu + kMenuCallbacks + 0x18 * uint64_t(count);
    put_at<uint32_t>(entry + 0x00, kLeaveYesId);
    put_at<uint64_t>(entry + 0x08, uint64_t(reinterpret_cast<uintptr_t>(&leave_yes)));
    put_at<uint64_t>(entry + 0x10, 0);
    put_at<uint32_t>(menu + kMenuCallbackCount, count + 1);
}

void ask_leave() {
    register_leave_yes();
    const uintptr_t menu = uintptr_t(image.base + addr::menu_manager);
    const uint64_t box = get_at<uint64_t>(menu + kMenuMessageBox);
    if (!box) {
        // No box to ask with: take the back press as the answer.
        m.leave_requested = true;
        return;
    }
    const uintptr_t d = uintptr_t(box);
    put_at<uint32_t>(d + 0x08, 0xcca090f2);   // "Leave Matchmaking?"
    put_at<uint32_t>(d + 0x40, 1);
    put_at<uint32_t>(d + 0x44, 0x0260a263);   // "Yes"
    put_at<uint32_t>(d + 0x48, 0x11d8e78a);
    put_at<uint32_t>(d + 0x4c, 0x075bc82d);   // "No"
    put_at<uint32_t>(d + 0x50, 0x1519fa3d);
    put_at<uint32_t>(d + 0x54, kLeaveYesId);
    put_at<uint32_t>(d + 0x58, 0x2a2d147e);   // "No": an id nobody registers, so it does nothing
    show_page(kMessageBoxPage);
}

// ---- per-frame update (page event 6) ----

// The players a matchmaking room needs before the vote starts (owner rule, issue 104 and 2026-11-25: PS3 timing,
// our minimum, for matchmaking only): 2 in every game mode; a playlist of co-op games only (types 4, 8, 9, 12)
// starts with 1 (start_rules.h). Custom games have no such minimum.
// UNCHARTED_U2MP_MM_MIN (1..10) overrides it for tests of small online rooms.
// TODO: (Tha14): attention to this as matchmaking was not fully tested at this point in time
int matchmaking_min_players() {
    static const int forced = [] {
        const char *s = std::getenv("UNCHARTED_U2MP_MM_MIN");
        const int v = s ? std::atoi(s) : 0;
        return v >= 1 && v <= 10 ? v : 0;
    }();
    if (forced) return forced;
    std::vector<int32_t> types;
    if (!playlist_game_types(types)) types.clear();
    return start::playlist_min_players(types.data(), types.size());
}

// The criteria rows, one per search pass; one row without limits when the data has none.
std::vector<ps3_mm::Criteria> criteria_rows() {
    std::vector<ps3_mm::Criteria> rows = ps3_mm::read_criteria(ps3_table(ps3_mm::kCriteriaId));
    if (rows.empty()) rows.push_back({0, false, 0, 100});
    return rows;
}

// PS3 state 19: a room of our own or a search with the current criteria row; the status line shows that row's text (tip
// index = the row).
void host_or_search_step() {
    if (online::mm_resume()) return;   // after a match: the same room gathers again
    const uint32_t id = get<uint32_t>(kNetPlayerData + kPlaylistId);
    const uint32_t index = uint32_t(std::max(playlist_index(id), 0));
    const std::vector<ps3_mm::Criteria> rows = criteria_rows();
    const int party = session::member_count(), most = matchmaking::playlist(id).max_players;
    if (host_or_search.host(rows.size(), true, party, most, random_number())) {
        log("matchmaking: hosting (playlist 0x%x, index %u, party of %d of %d)", id, index, party, most);
        online::mm_create(id, index);
        return;
    }
    const int32_t row = host_or_search.row();
    const uint8_t *texts = dc_lookup(kTipsTable);
    if (texts && row < get_at<int32_t>(uintptr_t(texts))) put<int32_t>(kTipIndex, row);
    put<uint8_t>(kNetInfo + kInfoCreatedByMe, 0);
    log("matchmaking: Searching Game with Criteria %d of %zu (playlist 0x%x, index %u)", row, rows.size(), id, index);
    online::mm_begin(id, index, {row, rows[size_t(row)]});
}

void host_start_matchmaking_step() {
    if (!online::mm_online()) {
        put<uint8_t>(kNetInfo + kInfoCreatedByMe, 1);
        set_net_sm(kSmServerLobby);
        return;
    }
    const uint32_t now = clock_now();
    switch (online::mm_step()) {
    case online::kMmIdle:
        if (int32_t(now - m.retry_at) < 0) break;
        if (const int missing = online::party_missing()) {   // after a lost host: the party comes back to us first
            if (!m.party_wait) {
                m.party_wait = now | 1;
                log("matchmaking: waiting for %d party member(s) to come back before searching", missing);
            }
            // signed: party_wait may be now + 1 (now | 1 on an even clock), which must still count as waiting
            if (int32_t(now - m.party_wait) < int32_t(kPartyBackWait)) break;
        }
        m.party_wait = 0;
        host_or_search_step();
        break;
    case online::kMmNoRoom:
        // PS3 state 6 found nothing: a random 1..3 s, then the next criteria; after the last one GATHER
        online::mm_reset();
        host_or_search.no_room();
        m.retry_at = now + ps3_mm::pause_ticks(random_number());
        log("matchmaking: next criteria %d in %u ms", host_or_search.row(), (m.retry_at - now) * 10 / 3);
        break;
    case online::kMmHosting:
        m.online_room = true;
        if (!m.gather_ref) m.gather_ref = now + (after_match ? ps3_mm::kGatherAfterMatch : ps3_mm::kGatherNewRoom);
        after_match = false;
        m.gather_seen = -1;
        put<uint8_t>(kNetInfo + kInfoCreatedByMe, 1);
        set_net_sm(kSmServerLobby);
        break;
    case online::kMmJoined:
        break;
    case online::kMmFailed:
        online::mm_reset();
        m.retry_at = now + kRetryAfterFailure;
        break;
    default:
        break;
    }
}

void search_again() {
    online::mm_research();
    m.online_room = false;
    m.gather_ref = 0;
    m.retry_at = clock_now();
    set_net_sm(kSmStartMatchmaking);
}

// Online gather (PS3 0x4b0a58 state 16): wait by the number of connected players, us included, from the fixed
// reference, then enough players -> the vote (no team balance kick); too few -> "time out", leave the room, search again.
void host_gather_online() {
    const uint32_t now = clock_now();
    const int n = session::room_players();
    const uint32_t at = ps3_mm::gather_end(m.gather_ref, n);
    if (n != m.gather_seen) {
        m.gather_seen = n;
        const int32_t left = int32_t(at - now);
        log("matchmaking: %d player(s) connected: Game starting in %d seconds", n, left > 0 ? left / 300 : 0);
    }
    if (int32_t(now - at) < 0) return;
    if (online::mm_pending_members() > 0 || session::reservations_open()) return;   // players on their way: wait for them
    // KEPT: our minimum (issue 104), PS3 timing. Owner's rule: the minimum is 2, but every player who joined plays,
    // an odd number included (3 players in Team Deathmatch: 2 v 1). PS3's team balance (tunable +0x7f) removed the
    // last player who came alone, which with few players kept friends from playing together, so the host never kicks
    // to balance; a member still obeys message 0x18 from an older host.
    if (n >= matchmaking_min_players()) {
        start_vote();
        return;
    }
    log("matchmaking: time out %d players: leaving the room, searching again", n);
    search_again();
}

void host_gather_step() {
    if (m.online_room) {
        host_gather_online();
        return;
    }
    // LAN (no rooms, no strangers can come): a short wait for the party.
    const uint32_t now = clock_now();
    const int ready = std::popcount(m.ready_bits);
    const uint32_t waited = now - m.gather_start;
    const int players = session::member_count();
    const int minimum = matchmaking_min_players();
    if (players != m.gather_players) {
        if (players > m.gather_players) {
            m.gather_start = now;
            log("matchmaking: %d player(s) joined: gather timer restarted", players);
        }
        m.gather_players = players;
    }
    if (players < minimum) {
        if (online::mm_online()) {
            log("matchmaking: %d player(s) after %u s: searching again", players, waited / 300);
            m.retry_at = now;
            set_net_sm(kSmStartMatchmaking);
        }
        return;
    }
    if (waited >= kGatherMax || (waited >= kGatherMin && ready >= players)) start_vote();
}

void host_vote_step() {
    const int32_t p = phase();
    const int early = p == 2 && early_vote_allowed() ? majority_winner() : -1;
    if (early >= 0) {
        end_vote(early);
    } else if (p == 2 && ticks_left() == 0) {
        end_vote();
    } else if (p == 3 && ticks_left() == 0) {
        m.created = true;
        log("matchmaking: starting net game %d", current_net_game());
        session::create_match();
        set_phase(3);   // create_match may have cleared it; the status line keeps "starting"
    }
}

void member_tip_step() {
    const uint32_t now = clock_now();
    if (int32_t(now - m.next_tip) < 0) return;
    m.next_tip = now + kTipPeriod;
    const uint8_t *tips = dc_lookup(kTipsTable);
    if (!tips) return;
    const int32_t count = get_at<int32_t>(uintptr_t(tips));
    if (count <= 0) return;
    const int32_t next = int32_t(uint32_t(get<int32_t>(kTipIndex)) + 1u);
    put<int32_t>(kTipIndex, next % count);
}

void update() {
    const int32_t st = net_sm();
    const int32_t ph = phase();
    if (st != m.logged_sm) {
        log("matchmaking: NET_SM %d, phase %d", st, ph);
        m.logged_sm = st;
    }
    if (m.running && m.seen_phase == 3 && ph == 1) {
        log("matchmaking: back from the match, next round");
        reset_machine();
        after_match = true;
    }
    m.seen_phase = ph;
    if (m.created) return;
    if (get<uint8_t>(kNetInfo + kInfoError)) {
        leave(false);
        return;
    }
    if (m.follow_leader_out) {   // PS3 0x108 from our leader: back to its party lobby with it
        leave(false, Exit::ToLeader);
        return;
    }
    if (m.leave_at) {
        if (int32_t(clock_now() - m.leave_at) >= 0) leave(true);
        return;
    }
    if (m.leave_requested) {
        // PS3 events 2/3 + state 19: the leader takes its party back to the lobby (0x108); a member that pressed
        // back itself also leaves the party; a player alone just leaves.
        if (session::is_host()) {
            leave(true);
        } else if (!online::active() || online::host_in_party() || online::party_member()) {
            leave(true, Exit::DropOut);   // a member: only this member goes, out of its party (LAN too)
        } else if (const uint64_t party = online::own_party_id()) {
            // we lead a party inside a stranger's room: tell the party through the host, then go
            std::vector<uint8_t> body{kMsgPartyLeave};
            for (int i = 0; i < 8; ++i) body.push_back(uint8_t(party >> (8 * i)));
            session::send_message(0, body);
            log("matchmaking: the party leader leaves matchmaking: the party is told (0x108)");
            m.leave_requested = false;
            m.leave_at = clock_now() + kLeaveDelay;
        } else {
            leave(true);
        }
        return;
    }
    const bool host = session::is_host();
    if (!m.running) begin(host);

    if (!host) {
        if (!m.ready_sent && (st == kSmStartMatchmaking || st == kSmClientLobby)) {
            session::send_message(0, {kMsgReady});
            m.ready_sent = true;
        }
        if (phase() == 1) member_tip_step();
        if (phase() == 3 && ticks_left() == 0 && online::ps3_hosts_matchmaking()) {   // a PC host tells us itself
            m.created = true;
            session::ps3_match_go();
            set_phase(3);
        }
        return;
    }
    switch (st) {
    case kSmStartMatchmaking: host_start_matchmaking_step(); break;
    case kSmServerLobby: host_gather_step(); break;
    case kSmServerVote: host_vote_step(); break;
    default: break;
    }
}

// ---- hooked entry points ----

U2MP_GUEST void page_handler(uint8_t *ev) {
    if (!ev) return;
    switch (get_at<uint32_t>(uintptr_t(ev))) {
    case 0:   // closed
        if (m.created || phase() == 3 || top_page() == kMessageBoxPage) return;
        reset_machine();
        clear_vote();
        set_net_game(-1);
        publish_player_info();
        break;
    case 1:   // shown
        register_leave_yes();
        break;
    case 2:
    case 3: {   // back: hold it while we ask, let it through once leaving is under way
        const int32_t st = net_sm();
        if (!m.leave_requested && !m.leave_at) {
            ask_leave();
            ev[0x10] = 1;
        } else {
            ev[0x10] = (st == kSmStartMatchmaking || st == kSmChooseHostJoin) ? 0 : 1;
        }
        break;
    }
    case 6:
        update();
        break;
    default:
        break;
    }
}

U2MP_GUEST void vote_row(uint8_t *arg) {
    if (!arg) return;
    if (!vote_active() || vote_closed()) return;
    const int32_t mine = vote_mine();
    if (mine == 0 || mine == 1) return;
    const int choice = get_at<uint32_t>(uintptr_t(arg) + 4) ? 1 : 0;
    put<int32_t>(kVote + 0x04, choice);
    add_vote(choice);
    session::send_message(reply_target(), {kMsgVote, uint8_t(choice)});
    session::ps3_send_room(ps3_mm::kVoteCast, ps3_mm::vote_cast(online::match_room(), uint32_t(choice)));
    log("matchmaking: voted for net game %d", vote_game(choice));
}

// The leader cancels the "Starting in" countdown (PS3 0x439a88 / 0x439b04): tell the party, show the party
// room again, back one page.
U2MP_GUEST void leader_back(void *, void *, void *) {
    if (session::is_host()) {
        session::send_message(-1, {kMsgLeaderBack});
        online::ps3_party_send(ps3_session::kLeaderBack, {});
        online::hide_for_start(false);
    }
    pop_page();
}

// ---- install checks ----

// s32 from the image, false when it lies outside the image.
bool image_s32(uint64_t offset, int32_t &v) {
    if (offset > image.size || 4 > image.size - offset) return false;
    v = get<int32_t>(offset);
    return true;
}
bool image_u32(uint64_t offset, uint32_t &v) {
    int32_t s;
    if (!image_s32(offset, s)) return false;
    v = uint32_t(s);
    return true;
}

bool vote_row_intact() {
    static const unsigned char head[] = {0x83, 0x7f, 0x04, 0x00, 0x0f, 0x95, 0xc0,
                                         0x0f, 0xb6, 0xc0, 0x48, 0x8d, 0x0d};
    int32_t d;
    return image.matches(kVoteRow, head, sizeof head) && image_s32(kVoteRow + 13, d) &&
           kVoteRow + 17 + uint64_t(int64_t(d)) == kVote;
}

// lea rdi,[menu]; jmp PopPage
bool leader_back_intact(uint64_t at) {
    static const unsigned char lea[] = {0x48, 0x8d, 0x3d};
    static const unsigned char jmp[] = {0xe9};
    int32_t lea_d, jmp_d;
    return image.matches(at, lea, sizeof lea) && image.matches(at + 7, jmp, sizeof jmp) &&
           image_s32(at + 3, lea_d) && at + 7 + uint64_t(int64_t(lea_d)) == addr::menu_manager &&
           image_s32(at + 8, jmp_d) && at + 12 + uint64_t(int64_t(jmp_d)) == kPopPage;
}

bool start_matchmaking_intact() {
    static const unsigned char head[] = {0x55, 0x48, 0x89, 0xe5, 0x53, 0x50, 0x48, 0x8d, 0x1d};
    uint32_t state, page;
    return image.matches(kStartMatchmaking, head, sizeof head) && image_u32(kStartMatchmaking + 0x1b, state) &&
           state == 0x13 && image_u32(kStartMatchmaking + 0x20, page) && page == kMatchmakingPage;
}

}  // namespace

namespace matchmaking {

bool installed() { return page_installed; }

ps3_mm::Playlist playlist(uint32_t id) {
    const int32_t index = playlist_index(id);
    const std::vector<ps3_mm::Playlist> lists = ps3_mm::read_playlists(ps3_table(ps3_mm::kPlaylistsId));
    if (index >= 0 && size_t(index) < lists.size()) return lists[size_t(index)];
    ps3_mm::Playlist p;
    p.id = id;
    p.max_players = playlist_max_players(id) > 0 ? playlist_max_players(id) : 10;
    std::vector<int32_t> types;
    p.tiered = playlist_game_types(types) && start::playlist_min_players(types.data(), types.size()) == 1;   // co-op only
    p.skill_index = 0;
    return p;
}

void leader_start() {
    if (!session::is_host()) return;
    log("matchmaking: the leader starts matchmaking (%d players)", session::member_count());
    session::send_message(-1, {kMsgStart});
    online::ps3_party_send(ps3_session::kToMatchmaking, {});
    reset_machine();
    host_or_search = {};
    after_match = false;
    start_matchmaking_page(nullptr);
}

void on_peer_joined(uint8_t slot) {
    if (!m.running && session::is_host() && online::active() && top_page() != kMatchmakingPage)
        session::send_message(slot, {kMsgNoMatchmaking});
    if (!m.running || !session::is_host() || top_page() != kMatchmakingPage) return;
    // Bring the newcomer to where the room is: the page, then the vote or its result.
    session::send_message(slot, {kMsgStart});
    const int32_t p = phase();
    if (p == 2 && vote_active()) {
        std::vector<uint8_t> body{kMsgVoteOptions};
        append_s16(body, int16_t(vote_game(0)));
        append_s16(body, int16_t(vote_game(1)));
        append_u32(body, ticks_left());
        session::send_message(slot, body);
    } else if (p == 3) {
        std::vector<uint8_t> body{kMsgResult};
        append_s16(body, current_net_game());
        append_u32(body, ticks_left());
        session::send_message(slot, body);
    }
    log("matchmaking: slot %u joined the room (phase %d)", unsigned(slot), p);
}

void on_migrated(bool host) {
    log("matchmaking: the room has a new host (%s)", host ? "this PC" : "another player");
    reset_machine();
    clear_vote();
    set_phase(1);
    online::mm_reset();
    set_net_sm(host ? kSmStartMatchmaking : kSmClientLobby);
}

void on_host_left(bool host) {
    log("matchmaking: left the room (35 -> 19): %s", host ? "searching again" : "waiting for our leader");
    reset_machine();
    clear_vote();
    set_phase(1);
    put<uint32_t>(kNetInfo + kInfoDeadline, 0);
    set_net_sm(kSmStartMatchmaking);
    ensure_page();
}

void on_ps3_room() {
    reset_machine();
    clear_vote();
    ensure_page();
    set_phase(1);
}

void on_ps3_vote(int32_t a, int32_t b, uint32_t ticks) {
    if (a < 0 && b < 0) {
        log("matchmaking: this PC has neither game of the vote: leaving the room");
        online::mm_host_gone("this PC has neither game of the vote", true);
        return;
    }
    ensure_page();
    if (m.created) reset_machine();   // the match before this vote
    if (!m.running) begin(false);
    // A game this PC does not have shows as the other one; the votes still count by position.
    open_vote(int16_t(a < 0 ? b : a), int16_t(b < 0 ? a : b), ticks);
    set_net_sm(kSmClientVote);
}

void on_ps3_vote_cast(int choice) {
    if (vote_active() && !vote_closed()) add_vote(choice);
    if (session::is_host()) session::send_message(-1, {kMsgVote, uint8_t(choice)});   // the PCs count what we pass on
}

void on_ps3_result(int32_t game, uint32_t ticks) {
    if (game < 0) {
        log("matchmaking: this PC does not have the chosen game: leaving the room");
        online::mm_host_gone("this PC does not have the chosen game", true);
        return;
    }
    if (!m.running) begin(false);
    apply_result(int16_t(game), ticks);
    session::ps3_match_setup();
    set_phase(3);
}

void on_leader_starts() {
    if (top_page() == kMatchmakingPage && m.running && phase() == 1) return;
    reset_machine();
    ensure_page();
}

void on_leader_left() {
    if (m.running || top_page() == kMatchmakingPage) m.follow_leader_out = true;
}

void on_leader_back() {
    if (frontend6::popup_up() || top_page() == kMessageBoxPage) pop_page();
}

void on_party_member_failed() {
    if (!m.online_room || net_sm() != kSmServerLobby) return;
    log("matchmaking: a member of our party cannot reach our room: leaving it, searching again");
    search_again();
}

void on_message(uint8_t from, const uint8_t *data, size_t size) {
    if (size == 0) return;
    const bool host = session::is_host();
    switch (data[0]) {
    case kMsgStart:
        if (host) return;
        reset_machine();
        ensure_page();
        break;
    case kMsgReady:
        if (host && from <= 31) m.ready_bits |= 1u << from;
        break;
    case kMsgVoteOptions: {
        if (host || size < 9) return;
        const int16_t a = read_s16(data + 1), b = read_s16(data + 3);
        ensure_page();
        if (!m.running) begin(false);
        open_vote(a, b, read_u32(data + 5));
        set_net_sm(kSmClientVote);
        log("matchmaking: vote between net games %d and %d", a, b);
        break;
    }
    case kMsgVote: {
        if (size < 2 || data[1] > 1) return;
        const uint8_t choice = data[1];
        if (vote_active() && !vote_closed()) add_vote(choice);
        // The host passes every vote on, so each member's rows show the same counts.
        if (host) session::send_message(-1, {kMsgVote, choice}, from);
        break;
    }
    case kMsgResult: {
        if (host || size < 7) return;
        const int16_t game = read_s16(data + 1);
        apply_result(game, read_u32(data + 3));
        log("matchmaking: net game %d chosen", game);
        break;
    }
    case kMsgLeave:
        if (!m.running && top_page() != kMatchmakingPage) return;
        if (host) {
            // a member that leaves goes out of the party by itself (F9); strangers come and go
            log("matchmaking: a player left matchmaking (slot %u)", unsigned(from));
        } else if (from == 0 && !online::host_in_party()) {
            // PS3 "Host Asked to leave the room": a stranger's room is over for us, search again
            log("matchmaking: Host Asked to leave the room %llx", (unsigned long long)online::match_room());
            online::mm_host_gone("the host left matchmaking", false);
        } else if (from == 0) {
            leave(false);   // our leader left matchmaking (PS3 0x108): back to the lobby with it
        }
        break;
    case kMsgBalanceKick:
        if (host || from != 0) return;
        log("matchmaking: removed to balance the teams");
        online::mm_host_gone("removed to balance the teams", true);
        break;
    case kMsgPartyLeave: {
        if (size < 9) return;
        uint64_t party = 0;
        for (int i = 0; i < 8; ++i) party |= uint64_t(data[1 + i]) << (8 * i);
        if (host) session::send_message(-1, std::vector<uint8_t>(data, data + size), from);   // relay to the room
        if (!host && from == 0 && party && party == online::own_party_id() && online::party_member()) {
            log("matchmaking: our party leader left matchmaking: following it back");
            m.follow_leader_out = true;
        }
        break;
    }
    case kMsgLeaderBack:
        if (!host && from == 0) on_leader_back();
        break;
    case kMsgNoMatchmaking:
        if (!host && from == 0 && top_page() == kMatchmakingPage && !m.created && online::host_in_party()) leave(false);
        break;
    case frontend6::kStartingMessage:
        if (!host && from == 0) frontend6::member_starting();
        break;
    default:
        break;
    }
}

}  // namespace matchmaking

void install_frontend3(int &installed) {
    if (!is_ret_stub(kPageHandler)) {
        log("PAGE_MULTIPLAYER_MATCHMAKING at 0x%llx: not the stripped handler this port expects, left alone",
            static_cast<unsigned long long>(kPageHandler));
    } else if (replace_function(kPageHandler, 5, reinterpret_cast<void *>(&page_handler),
                                "PAGE_MULTIPLAYER_MATCHMAKING")) {
        installed += 1;
        page_installed = true;
    }

    if (!vote_row_intact()) {
        log("LIST_MATCHMAKING_VOTE at 0x%llx: not the function this port expects, left alone",
            static_cast<unsigned long long>(kVoteRow));
    } else if (replace_function(kVoteRow, 5, reinterpret_cast<void *>(&vote_row), "LIST_MATCHMAKING_VOTE")) {
        installed += 1;
    }

    const struct { uint64_t at; const char *name; } backs[] = {
        {kLeaderBackA, "leader back (bbb649ef)"},
        {kLeaderBackB, "leader back (bf6ce4d5)"},
    };
    for (const auto &b : backs) {
        if (!leader_back_intact(b.at)) {
            log("%s at 0x%llx: not the function this port expects, left alone", b.name,
                static_cast<unsigned long long>(b.at));
        } else if (replace_function(b.at, 5, reinterpret_cast<void *>(&leader_back), b.name)) {
            installed += 1;
        }
    }

    // We call START_MATCHMAKING but do not patch it: it must still set NET_SM 19 and show our page.
    if (!start_matchmaking_intact()) {
        log("START_MATCHMAKING at 0x%llx differs: matchmaking off (Start Match plays the party's game)",
            static_cast<unsigned long long>(kStartMatchmaking));
        page_installed = false;
    }
}

}  // namespace u2mp
