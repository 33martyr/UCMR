// u2mp PS3 session rules: the game-link session messages, identity and the connection handshake between a PC and a
// PS3 (Uncharted 2 1.10 on RPCS3), u2mp/docs/spec/crossplay-ps3.md section 10 (the options and the
// net game index: section 11). Game-free and header-only, so tests/test_u2mp_ps3_session.cpp checks every byte vector
// and the handshake without the game; session.cpp and online.cpp only glue these rules to the game.
//
// A PS3 sends its session messages as one event type, 46 (NetEventMessage): a code 0x100..0x11a and a payload that is
// raw PS3 memory, so every integer in it is big-endian and every payload has a fixed size per code. Bytes a PS3 leaves
// unwritten are sent as 0 and never read (open point O7).
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "bitstream.h"

namespace u2mp::ps3_session {

// ---- codes and sizes (crossplay-ps3.md section 10) -------------------------------------------------------------------
enum : uint32_t {
    kReserve = 0x100,          // {u64 room, u32 count, 10 x NpId, 4 pad}: the leader / a solo joiner asks the owner
    kReserveReply = 0x101,     // {u8 granted, 39 pad, u64 room}
    kFollowCustom = 0x102,     // {NpId owner, 4 pad, u64 room}: the party follows the leader into its custom game room
    kLeaveRoom = 0x103,        // {u64 room}
    kLobbyState = 0x104,       // 10 words: mode, net game, profile word, page, NET_SM, 5 option words
    kResultsDone = 0x105,      // {u32 net id, 4 pad, u64 room}: a client finished the results
    kPlayerInfoRequest = 0x106,// 16 bytes of nothing: answer with PlayerInfo
    kToMatchmaking = 0x107,    // no payload
    kLeaveFlag = 0x108,        // no payload (matchmaking page)
    kLinkResult = 0x10d,       // {u8}: member -> leader, 0 = could not reach the game host
    kPartyIn = 0x10e,          // {u8}: leader -> party, the party is in (1) or goes back (0)
    kMode = 0x110,             // {u32 mode}
    kVoteResult = 0x109,       // the matchmaking vote (ps3_matchmaking.h): the game and the start time
    kVoteCast = 0x10a,         // one player's vote
    kVoteOpen = 0x112,         // the two games and the deadline
    kFollowMatchmaking = 0x113,// as 0x102, from matchmaking
    kLeaderStarts = 0x114,     // no payload: the leader pressed Start Match
    kLeaderBack = 0x115,       // no payload: the leader cancelled its Start Match
    kLeaderLeaves = 0x117,     // {u64 room}
    kGoBack = 0x118,           // {u64 group}
    kJoinTarget = 0x119,       // 0x30 bytes
    kPartyUp = 0x11a,          // no payload
};
constexpr uint8_t kMessageType = 46;   // NetEventMessage
constexpr uint8_t kStartConnectionType = 0, kConnectionDoneType = 1, kPlayerInfoType = 0x2d;
constexpr size_t kNpIdSize = 36, kMaxNpIds = 10;
constexpr size_t kReserveSize = 0x178, kRoomBlockSize = 0x30, kLobbySize = 0x28, kResultsSize = 0x10,
                 kRequestSize = 0x10;
// The mailbox takes a payload only while size + 4 < 0x200 (F5): a decoder refuses 0x1fc and more.
constexpr uint32_t kMaxPayload = 0x1fb;

// ---- big-endian helpers ----------------------------------------------------------------------------------------
inline void put32(std::vector<uint8_t> &b, uint32_t v) {
    for (int i = 3; i >= 0; --i) b.push_back(uint8_t(v >> (8 * i)));
}
inline void put64(std::vector<uint8_t> &b, uint64_t v) {
    for (int i = 7; i >= 0; --i) b.push_back(uint8_t(v >> (8 * i)));
}
inline uint32_t get32(const uint8_t *p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
inline uint64_t get64(const uint8_t *p) { return uint64_t(get32(p)) << 32 | get32(p + 4); }
inline uint32_t le32(const uint8_t *p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }
inline void put_le32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; ++i) p[i] = uint8_t(v >> (8 * i));
}

// ---- R1: the event body of type 46 -----------------------------------------------------------------------------
// Bits, MSB first (TRANSPORT-INTERFACE 3): 8 type (46), 32 code, 32 size, then the payload bytes in memory order,
// 8 bits each. The game's own Write / Read produce and take these bits; this pair is the reference the tests hold the
// vectors against.
inline bool write_message(BitStream &bs, uint32_t code, const std::vector<uint8_t> &payload) {
    bool ok = write_bits(bs, kMessageType, 8) && write_bits(bs, code, 32) && write_bits(bs, uint32_t(payload.size()), 32);
    for (uint8_t byte : payload) ok = write_bits(bs, byte, 8) && ok;
    return ok;
}
struct Message {
    uint32_t code = 0;
    std::vector<uint8_t> payload;
};
enum class ReadResult { Ok, NotMessage, TooBig, Short };
// From the type byte on. TooBig: a size the mailbox would never take (F5); the payload is not read then.
inline ReadResult read_message(BitStream &bs, Message &out) {
    uint32_t type = 0, code = 0, size = 0;
    if (!read_bits(bs, type, 8) || !read_bits(bs, code, 32) || !read_bits(bs, size, 32)) return ReadResult::Short;
    if (type != kMessageType) return ReadResult::NotMessage;
    if (size > kMaxPayload) return ReadResult::TooBig;
    out.code = code;
    out.payload.assign(size, 0);
    for (uint32_t i = 0; i < size; ++i) {
        uint32_t v = 0;
        if (!read_bits(bs, v, 8)) return ReadResult::Short;
        out.payload[i] = uint8_t(v);
    }
    return ReadResult::Ok;
}

// ---- NpIds -----------------------------------------------------------------------------------------------------
// The 36-byte NpId as it sits in a payload: the online id (at most 16 characters, NUL-padded), then zeros for the
// terminator, the padding and the opt / reserved words (the room service gives the PC only the online id).
inline std::array<uint8_t, kNpIdSize> npid_bytes(const std::string &online_id) {
    std::array<uint8_t, kNpIdSize> out{};
    std::memcpy(out.data(), online_id.data(), online_id.size() < 16 ? online_id.size() : 16);
    return out;
}
inline std::string npid_text(const uint8_t *npid) {
    size_t n = 0;
    while (n < 16 && npid[n]) ++n;
    return std::string(reinterpret_cast<const char *>(npid), n);
}

// ---- payloads (R2..R5, R9, R12), each built field by field -----------------------------------------------------
// R2, 0x100: always 0x178 bytes; NpId slots past the count stay zero.
inline std::vector<uint8_t> reserve_request(uint64_t room, const std::vector<std::string> &npids) {
    std::vector<uint8_t> b;
    put64(b, room);
    const size_t n = npids.size() < kMaxNpIds ? npids.size() : kMaxNpIds;
    put32(b, uint32_t(n));
    for (size_t i = 0; i < kMaxNpIds; ++i) {
        const auto id = npid_bytes(i < n ? npids[i] : std::string());
        b.insert(b.end(), id.begin(), id.end());
    }
    b.resize(kReserveSize, 0);
    return b;
}
struct ReserveRequest {
    uint64_t room = 0;
    std::vector<std::string> npids;
};
inline bool parse_reserve_request(const uint8_t *d, size_t n, ReserveRequest &out) {
    if (n < kReserveSize) return false;
    out.room = get64(d);
    uint32_t count = get32(d + 8);
    if (count > kMaxNpIds) count = kMaxNpIds;   // entries past 10 do not exist
    out.npids.clear();
    for (uint32_t i = 0; i < count; ++i) out.npids.push_back(npid_text(d + 0xc + i * kNpIdSize));
    return true;
}
// R3, 0x101: granted at +0, the owner's room at +0x28.
inline std::vector<uint8_t> reserve_reply(bool granted, uint64_t room) {
    std::vector<uint8_t> b(0x28, 0);
    b[0] = granted ? 1 : 0;
    put64(b, room);
    return b;
}
struct ReserveReply {
    bool granted = false;
    uint64_t room = 0;
};
inline bool parse_reserve_reply(const uint8_t *d, size_t n, ReserveReply &out) {
    if (n < kRoomBlockSize) return false;
    out.granted = d[0] != 0;
    out.room = get64(d + 0x28);
    return true;
}
// R4, 0x102 / 0x113: the owner's NpId, 4 unwritten bytes, the room at +0x28. No count field.
inline std::vector<uint8_t> follow(const std::string &owner, uint64_t room) {
    const auto id = npid_bytes(owner);
    std::vector<uint8_t> b(id.begin(), id.end());
    b.resize(0x28, 0);
    put64(b, room);
    return b;
}
struct Follow {
    std::string owner;
    uint64_t room = 0;
};
inline bool parse_follow(const uint8_t *d, size_t n, Follow &out) {
    if (n < kRoomBlockSize) return false;
    out.owner = npid_text(d);
    out.room = get64(d + 0x28);
    return true;
}
// R5: 0x110 {u32}; 0x10d / 0x10e {u8}.
inline std::vector<uint8_t> word(uint32_t v) {
    std::vector<uint8_t> b;
    put32(b, v);
    return b;
}
inline bool parse_word(const uint8_t *d, size_t n, uint32_t &out) {
    if (n < 4) return false;
    out = get32(d);
    return true;
}
inline std::vector<uint8_t> flag(bool on) { return {uint8_t(on ? 1 : 0)}; }
inline bool parse_flag(const uint8_t *d, size_t n, bool &out) {
    if (n < 1) return false;
    out = d[0] != 0;
    return true;
}
// 0x103 / 0x117 {u64 room}; 0x118 {u64 group}.
inline std::vector<uint8_t> room_block(uint64_t room) {
    std::vector<uint8_t> b;
    put64(b, room);
    return b;
}
inline bool parse_room_block(const uint8_t *d, size_t n, uint64_t &out) {
    if (n < 8) return false;
    out = get64(d);
    return true;
}
// R12, 0x105: {u32 net id, 4 unwritten bytes, u64 room}.
inline std::vector<uint8_t> results_done(uint32_t net_id, uint64_t room) {
    std::vector<uint8_t> b;
    put32(b, net_id);
    put32(b, 0);
    put64(b, room);
    return b;
}
struct ResultsDone {
    uint32_t net_id = 0;
    uint64_t room = 0;
};
inline bool parse_results_done(const uint8_t *d, size_t n, ResultsDone &out) {
    if (n < kResultsSize) return false;
    out.net_id = get32(d);
    out.room = get64(d + 8);
    return true;
}
// 0x105 on the host (crossplay-ps3.md 10.1): what the game's results page does with it. When its room is the local
// net info room, the tracker whose net id (+0x120) is the message's gets "finished the results" (+0x26d = 1); the
// page leaves once every other player in use and not left has it. Returns the tracker's position, -1 when nothing was
// marked (another room, an unknown net id). `trackers` = the 10 trackers of 0x2c0 bytes.
constexpr size_t kTrackerStride = 0x2c0, kTrackerNetId = 0x120, kTrackerResultsDone = 0x26d;
inline int mark_results_done(uint8_t *trackers, size_t count, const ResultsDone &r, uint64_t our_room) {
    if (!trackers || !r.room || r.room != our_room || !r.net_id) return -1;
    for (size_t i = 0; i < count; ++i) {
        uint8_t *t = trackers + i * kTrackerStride;
        uint32_t id = 0;
        std::memcpy(&id, t + kTrackerNetId, 4);   // the game's own memory: little-endian
        if (id != r.net_id) continue;
        t[kTrackerResultsDone] = 1;
        return int(i);
    }
    return -1;
}
// F29, 0x106: 16 bytes whose content means nothing (sent as zeros, O7).
inline std::vector<uint8_t> player_info_request() { return std::vector<uint8_t>(kRequestSize, 0); }

// ---- the custom game options (crossplay-ps3.md section 11) --------------------------------------------------------
// The 0x14-byte block SetNetGame keeps (PC: NetGameManager +0x21b4, little-endian memory; PS3: the same fields
// big-endian). It is converted field by field, never by swapping whole words: the two byte fields sit in the FIRST
// byte of their big-endian word (friendly fire on = 01 00 00 00).
struct Options {
    int32_t score = 0;          // +0x00 s32 score limit (-1 none)
    uint32_t time_bits = 0;     // +0x04 f32 time limit in seconds, as its raw bits (-1.0 none)
    uint8_t friendly_fire = 0;  // +0x08 u8, then 3 pad bytes
    int32_t rounds = 0;         // +0x0c s32 rounds (0 = not round based)
    uint8_t difficulty = 0;     // +0x10 u8 co-op difficulty 1..4, then 3 pad bytes
};
constexpr size_t kOptionsSize = 0x14;
inline Options options_from_pc(const uint8_t *block) {
    Options o;
    o.score = int32_t(le32(block));
    o.time_bits = le32(block + 4);
    o.friendly_fire = block[8];
    o.rounds = int32_t(le32(block + 0xc));
    o.difficulty = block[0x10];
    return o;
}
// The PC block (pads 0; nothing reads them).
inline std::array<uint8_t, kOptionsSize> options_to_pc(const Options &o) {
    std::array<uint8_t, kOptionsSize> b{};
    put_le32(b.data(), uint32_t(o.score));
    put_le32(b.data() + 4, o.time_bits);
    b[8] = o.friendly_fire;
    put_le32(b.data() + 0xc, uint32_t(o.rounds));
    b[0x10] = o.difficulty;
    return b;
}
inline std::array<uint32_t, 5> options_to_words(const Options &o) {
    return {uint32_t(o.score), o.time_bits, uint32_t(o.friendly_fire) << 24, uint32_t(o.rounds), uint32_t(o.difficulty) << 24};
}
inline Options options_from_words(const uint32_t *w) {
    Options o;
    o.score = int32_t(w[0]);
    o.time_bits = w[1];
    o.friendly_fire = uint8_t(w[2] >> 24);
    o.rounds = int32_t(w[3]);
    o.difficulty = uint8_t(w[4] >> 24);
    return o;
}

// R9 / F26, 0x104: 10 big-endian words.
struct LobbyState {
    int32_t mode = 0;        // [0] netInfo mode (2 = custom game)
    int32_t net_game = -1;   // [1] *net-games* index, the s16 widened (a reader takes the low 16 bits)
    uint32_t profile = 0;    // [2] profile word (informational)
    uint32_t page = 0;       // [3] the page shown (informational)
    int32_t state = 0;       // [4] NET_SM (informational)
    Options options;         // [5..9]
};
inline std::vector<uint8_t> lobby_state(const LobbyState &s) {
    std::vector<uint8_t> b;
    put32(b, uint32_t(s.mode));
    put32(b, uint32_t(s.net_game));
    put32(b, s.profile);
    put32(b, s.page);
    put32(b, uint32_t(s.state));
    for (uint32_t w : options_to_words(s.options)) put32(b, w);
    return b;
}
inline bool parse_lobby_state(const uint8_t *d, size_t n, LobbyState &out) {
    if (n < kLobbySize) return false;
    out.mode = int32_t(get32(d));
    out.net_game = int16_t(uint16_t(get32(d + 4)));   // low 16 bits, as SetNetGame takes them
    out.profile = get32(d + 8);
    out.page = get32(d + 12);
    out.state = int32_t(get32(d + 16));
    uint32_t w[5];
    for (int i = 0; i < 5; ++i) w[i] = get32(d + 20 + 4 * i);
    out.options = options_from_words(w);
    return true;
}

// The net game index in [1] goes through the one net game map (ps3_match.h, crossplay-ps3.md 11.1).

// The leader's values are checked before any reaches game code (0x104, 0x110; crossplay-ps3.md 10.1); anything else is
// logged and dropped. Modes: the netInfo modes a PC itself sets (0 none, 1 matchmaking, 2 custom game, 3 cinema).
// Options: what the game's own lists and records can hold: score -1 (none) .. 65535 (the team scores are 16 bits),
// time -1.0 (none) or 0 .. 86400 s and finite, friendly fire 0 / 1, rounds -1 .. 255 (0 = not round based), co-op
// difficulty 0 .. 4 (0 outside co-op).
constexpr int32_t kLastMode = 3;
inline bool mode_ok(int64_t mode) { return mode >= 0 && mode <= kLastMode; }
inline bool time_ok(uint32_t bits) {
    float t;
    std::memcpy(&t, &bits, 4);
    return t == -1.0f || (t >= 0.0f && t <= 86400.0f);   // NaN and infinities fail both
}
inline bool options_ok(const Options &o) {
    return o.score >= -1 && o.score <= 65535 && time_ok(o.time_bits) && o.friendly_fire <= 1 && o.rounds >= -1 &&
           o.rounds <= 255 && o.difficulty <= 4;
}

// ---- R6: identity -----------------------------------------------------------------------------------------------
// A tracker's net id is what events carry (12 bits); its key (tracker +0x23c = connection record +0) is local and
// never sent (F6). With a PS3 in the match room every PC uses the room's member ids as net ids, itself included: the
// room service gives every member the same ids (open point O1), so no message is needed. The keys stay the session's
// own numbers; a PS3 member's key is moved above every net id (12 bits) and above the PC keys, so the mailbox sender
// of a PS3's message (its record key) can never be mistaken for a PC's.
constexpr uint32_t kPs3KeyBase = 0x1000;
inline uint32_t member_key(uint32_t session_id, bool ps3) { return ps3 ? kPs3KeyBase + session_id : session_id; }
inline bool is_ps3_key(uint32_t key) { return key > kPs3KeyBase && key < 2 * kPs3KeyBase; }
// Until the session knows a PS3 member, its record carries a placeholder key no tracker uses: kPs3Unkeyed + its link
// handle. The game's send then queues nothing on that record (no tracker has its key); a message the PS3 sends is
// filed under the placeholder and must still be taken by us (its payload is big-endian, no game reader may take it).
constexpr uint32_t kPs3Unkeyed = 0x8000;
inline bool is_unkeyed(uint32_t key) { return key > kPs3Unkeyed && key < kPs3Unkeyed + kPs3KeyBase; }

struct RoomMember {
    uint16_t id = 0;
    std::string npid;
    bool ps3 = false;
};
// The net ids are the room's while any member other than us is a PS3.
inline bool room_ids_needed(const std::vector<RoomMember> &room, const std::string &me) {
    for (const RoomMember &m : room)
        if (m.ps3 && m.npid != me) return true;
    return false;
}
// The game net id of the player with this NpId: its room member id while the room's ids are needed (0: not in the
// room, so not in the game), else the session's own number.
inline uint32_t game_id(const std::vector<RoomMember> &room, bool room_ids, const std::string &npid, uint32_t session_id) {
    if (!room_ids) return session_id;
    if (npid.empty()) return 0;
    for (const RoomMember &m : room)
        if (m.npid == npid) return m.id & 0xfffu;
    return 0;
}

// The tracker of a member. One tracker as the rule sees it: in use, its net id (+0x120), its key (+0x23c), whether it
// is the local player's (the net manager's own pointer).
struct TrackerView {
    bool used = false;
    uint32_t id = 0;
    int32_t key = 0;
    bool local = false;
};
// Without the room's ids: the first tracker in use with the member's net id, as always. With them the ids move (the room
// may number the members in another order than the session), so the tracker is found by what never moves: the local
// tracker for this player, else the tracker whose key is the member's key (the session's number). Only then by the id
// last written for the member (`tracked`, 0 none), and only on a tracker that is not the local one (for another member)
// and whose key no other member has (`others`: the keys of the other members). Never by the id the member is about to
// get: another member may still hold it. -1: none.
inline int find_tracker(const TrackerView *t, size_t n, bool room_ids, bool local, int32_t key, uint32_t tracked,
                        uint32_t net_id, const std::vector<int32_t> &others) {
    if (!room_ids) {
        for (size_t i = 0; i < n; ++i)
            if (t[i].used && t[i].id == net_id) return int(i);
        return -1;
    }
    for (size_t i = 0; i < n; ++i)
        if (t[i].used && (local ? t[i].local : !t[i].local && t[i].key == key)) return int(i);
    if (!tracked) return -1;
    for (size_t i = 0; i < n; ++i) {
        if (!t[i].used || t[i].id != tracked || (t[i].local && !local)) continue;
        bool other = false;
        for (int32_t k : others) other = other || (k == t[i].key && k != key);
        if (!other) return int(i);
    }
    return -1;
}

// ---- F23: the leader's tally of 0x10d ---------------------------------------------------------------------------
// Each member starts at 0 (no answer); 0x10d non-zero -> linked, zero -> failed. Done when nobody is left at 0; failed
// when anybody failed.
class LinkTally {
public:
    void reset(const std::vector<std::string> &members) {
        status_.clear();
        for (const std::string &m : members) status_[m] = 0;
    }
    bool note(const std::string &member, bool linked) {
        auto it = status_.find(member);
        if (it == status_.end()) return false;
        it->second = linked ? 1 : 0xff;
        return true;
    }
    void forget(const std::string &member) { status_.erase(member); }
    bool known(const std::string &member) const { return status_.count(member) != 0; }
    bool failed() const {
        for (const auto &s : status_)
            if (s.second == 0xff) return true;
        return false;
    }
    bool done() const {
        for (const auto &s : status_)
            if (s.second != 1) return false;
        return true;
    }
    bool empty() const { return status_.empty(); }

private:
    std::map<std::string, uint8_t> status_;
};

// ---- R8: the host's handshake with its PS3 members, one pending peer at a time -----------------------------------
// The PS3 host (F12, F15) asks every member for its PlayerInfo (0x106) on entry, sends an empty StartConnection to one
// member at a time whose link is up and waits for its ConnectionDone, then the next; only when every member has both
// "connected" and "PlayerInfo received" does it go on (PlayerInfo, teams, LoadLevel). Deviations the spec allows or our
// safety needs: StartConnection and 0x106 are repeated every kRetry seconds while unanswered (a PS3 answers each), and
// a PS3 peer that is still not done kGiveUp seconds after it appeared, or that never appeared in the room within
// kAbsent seconds, is given up (the caller drops it, as a kick would) so the PCs' match can start.
struct HandshakePeer {
    uint32_t id = 0;            // the caller's stable name of the peer (its session number)
    bool present = false;       // in the match room with a tracker
    bool linked = false;        // its game link (record) is up
    bool connected = false;     // ConnectionDone handled (tracker +0x275)
    bool player_info = false;   // PlayerInfo received (tracker +0x148)
    bool excluded = false;      // tracker excluded (left)
};
struct HandshakeStep {
    std::vector<uint32_t> request_info;   // send 0x106 to these
    uint32_t start_connection = 0;        // send StartConnection to this peer (0 none)
    std::vector<uint32_t> give_up;        // drop these
    bool done = false;                    // every peer that counts is connected and has sent its PlayerInfo
};
class HostHandshake {
public:
    static constexpr double kRetry = 10.0, kGiveUp = 30.0, kAbsent = 25.0;

    void begin(double now) {
        *this = HostHandshake();
        started_ = now;
        running_ = true;
    }
    void end() { running_ = false; }
    bool running() const { return running_; }
    uint32_t pending() const { return pending_; }

    HandshakeStep step(const std::vector<HandshakePeer> &peers, double now) {
        HandshakeStep out;
        if (!running_) return out;
        auto find = [&](uint32_t id) -> const HandshakePeer * {
            for (const HandshakePeer &p : peers)
                if (p.id == id) return &p;
            return nullptr;
        };
        for (auto it = asked_.begin(); it != asked_.end();) {   // a peer that went away is asked again when it is back
            const HandshakePeer *p = find(it->first);
            if (!p || !p->present) {
                appeared_.erase(it->first);
                it = asked_.erase(it);
            } else {
                ++it;
            }
        }
        for (const HandshakePeer &p : peers) {
            if (gave_up_.count(p.id) || p.excluded) continue;
            if (!p.present) {
                if (now - started_ >= kAbsent && !p.connected) give(out, p.id);
                continue;
            }
            if (!appeared_.count(p.id)) appeared_[p.id] = now;
            auto a = asked_.find(p.id);
            if (a == asked_.end() || (!p.player_info && now - a->second >= kRetry)) {
                out.request_info.push_back(p.id);
                asked_[p.id] = now;
            }
            if ((!p.connected || !p.player_info) && now - appeared_[p.id] >= kGiveUp) give(out, p.id);
        }
        if (pending_) {
            const HandshakePeer *p = find(pending_);
            if (!p || !p->present || p->excluded || p->connected || gave_up_.count(pending_)) {
                pending_ = 0;
            } else if (now - sent_at_ >= kRetry) {
                out.start_connection = pending_;
                sent_at_ = now;
            }
        }
        if (!pending_) {
            for (const HandshakePeer &p : peers) {
                if (!p.present || !p.linked || p.connected || p.excluded || gave_up_.count(p.id)) continue;
                pending_ = p.id;
                sent_at_ = now;
                out.start_connection = p.id;
                break;
            }
        }
        out.done = true;
        for (const HandshakePeer &p : peers) {
            if (gave_up_.count(p.id) || p.excluded) continue;
            if (!p.present || !p.connected || !p.player_info) out.done = false;
        }
        return out;
    }

private:
    void give(HandshakeStep &out, uint32_t id) {
        if (gave_up_.insert(id).second) out.give_up.push_back(id);
        if (pending_ == id) pending_ = 0;
    }
    bool running_ = false;
    double started_ = 0, sent_at_ = 0;
    uint32_t pending_ = 0;
    std::map<uint32_t, double> asked_, appeared_;
    std::set<uint32_t> gave_up_;
};

// ---- R10: what our code does with a code a PS3 sent ---------------------------------------------------------------
enum class Incoming {
    Reserve,         // 0x100: we own the room: answer 0x101 (also in a custom room, O2)
    ReserveReply,    // 0x101: the answer of the owner of a matchmaking room we want to join
    Follow,          // 0x102: party member in mode 2: link, 0x10d, then the room join on 0x10e
    LeaveRoom,       // 0x103: room == ours -> leave (the client wait page's own reader)
    Lobby,           // 0x104: from the party owner only: mode, net game, options
    ResultsDone,     // 0x105: host: tracker(net id) finished
    PlayerInfo,      // 0x106: send our PlayerInfo
    PartyIn,         // 0x10e: member: go on (join the room) / go back
    LinkResult,      // 0x10d: leader: the member's status
    Mode,            // 0x110: set the mode (PAGE_LOBBY's own reader)
    LeaderStarts,    // 0x114: the leader-starts popup
    LeaderLeaves,    // 0x117: room == ours -> leave with the leader
    ToMatchmaking,   // 0x107: the leader goes into matchmaking: with it
    LeaderLeft,      // 0x108: the leader left matchmaking: back to the lobby
    FollowRoom,      // 0x113: the leader's matchmaking room: into it
    LeaderBack,      // 0x115: the leader cancelled its Start Match
    VoteOpen,        // 0x112: from the host of our matchmaking room
    VoteCast,        // 0x10a: a player voted
    VoteResult,      // 0x109: from the host
    NotOnPc,         // party-merge codes this layer does not carry (0x118..0x11a)
    Other,           // anything else (outside the session flow): taken and dropped
};
inline Incoming incoming(uint32_t code) {
    switch (code) {
    case kReserve: return Incoming::Reserve;
    case kReserveReply: return Incoming::ReserveReply;
    case kFollowCustom: return Incoming::Follow;
    case kLeaveRoom: return Incoming::LeaveRoom;
    case kLobbyState: return Incoming::Lobby;
    case kResultsDone: return Incoming::ResultsDone;
    case kPlayerInfoRequest: return Incoming::PlayerInfo;
    case kPartyIn: return Incoming::PartyIn;
    case kLinkResult: return Incoming::LinkResult;
    case kMode: return Incoming::Mode;
    case kLeaderStarts: return Incoming::LeaderStarts;
    case kLeaderLeaves: return Incoming::LeaderLeaves;
    case kToMatchmaking: return Incoming::ToMatchmaking;
    case kLeaveFlag: return Incoming::LeaderLeft;
    case kFollowMatchmaking: return Incoming::FollowRoom;
    case kLeaderBack: return Incoming::LeaderBack;
    case kVoteOpen: return Incoming::VoteOpen;
    case kVoteCast: return Incoming::VoteCast;
    case kVoteResult: return Incoming::VoteResult;
    case kGoBack: case kJoinTarget: case kPartyUp: return Incoming::NotOnPc;
    default: return Incoming::Other;
    }
}

// ---- R11: what a PC session message becomes toward a PS3 --------------------------------------------------------
enum class PcMessage { Info, Roster, Mode, Follow, Kick, Teams, Ids, Clock, Lobby, Tags, ClockSync, PartyUp, Reserve, LeaderLeave };
struct Outgoing {
    std::vector<uint32_t> codes;   // type-46 codes
    uint8_t event_type = 0xff;     // a game event instead (0xff none)
    bool clock_datagram = false;   // the link's kind-2 clock request (gamenet, crossplay-ps3.md 9)
    bool room_service = false;     // the room service's own action (a kick), no game-link message
};
inline Outgoing outgoing(PcMessage m) {
    Outgoing o;
    switch (m) {
    case PcMessage::Info: o.event_type = kPlayerInfoType; break;   // plus the answer to 0x106
    case PcMessage::Mode: o.codes = {kMode}; break;
    case PcMessage::Follow: o.codes = {kFollowCustom, kFollowMatchmaking, kToMatchmaking}; break;
    case PcMessage::Kick: o.room_service = true; break;
    case PcMessage::Clock: case PcMessage::ClockSync: o.clock_datagram = true; break;
    case PcMessage::Lobby: o.codes = {kLobbyState}; break;
    case PcMessage::PartyUp: o.codes = {kPartyUp, kJoinTarget, kGoBack}; break;
    case PcMessage::Reserve: o.codes = {kReserve, kReserveReply}; break;
    case PcMessage::LeaderLeave: o.codes = {kLeaderLeaves}; break;
    case PcMessage::Roster: case PcMessage::Teams: case PcMessage::Ids: case PcMessage::Tags: break;   // none
    }
    return o;
}

}  // namespace u2mp::ps3_session
