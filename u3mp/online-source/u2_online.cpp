// u2_online.cpp - Uncharted 2's in-game RPCN link (private source): the online library u2_online.dll (u2_online.so on
// Linux, u2_online.dylib on macOS).
//
// The PC runtime's Uncharted 2 multiplayer module (public: gow3_pc/src/u2mp/online.cpp, online_link.cpp) loads it and
// calls the functions below. The public side only uses u2_online_abi.h (a copy is next to this file and must stay
// identical), so the RPCN protocol stays in this library, the same split as u3_online.dll for the launcher.
//
// Link: the game never signs in itself. The launcher keeps the player's RPCN session (u3_online.dll: the session
// of the account server chosen for Uncharted 2) and opens a
// local relay (u3o_relay_open, abi 4) whose "port:key" it passes in UNCHARTED_U2MP_RELAY (and the account's NpId in
// UNCHARTED_U2MP_NPID). This program connects to 127.0.0.1:port with a plain socket, sends the 32 key characters, reads
// ServerInfo, sends Login (the launcher answers with its cached Login reply: error, online name, avatar URL, u64 user
// id, ...) and then talks RPCN through the link; every notification is forwarded. Terminate only closes the link.
// Packets {u8 type, u16 cmd, u32 size incl. the 15-byte header, u64 id}, little endian.
//
// Rooms: Uncharted 2 PS3 used sceNpMatching2; RPCN implements it (RPCN-MATCHING2.md, RPCN >= 1.7: proto3 bodies).
// Bodies of the room commands: com id (12 bytes) + u32 length + protobuf. RPCN closes the whole session on a
// "fatal" error (Malformed / InvalidInput / DbFail), which through the relay would sign the launcher out, so every
// request is checked here first: world ids only from GetWorldList, required wrapper fields always written,
// attribute ids in their ranges, sizes in bounds. GrantRoomOwner / KickoutRoomMember have no RPCN command.
//
// Peers: one UDP socket on 3658 (RPCS3's SCE_NP_PORT; RPCN hands out "LAN IPv4:3658" for players behind the same
// public address) shared by the RPCN address pings (UDP 3657 on the RPCN host), RPCS3's signaling packets
// ("SIGN" v3, CONNECT / CONNECT_ACK / CONFIRM / PING / PONG / INFO / FINISHED) and the game's datagrams, each with
// RPCS3's vport prefix, so PC and RPCS3 players can meet. Nothing here logs; the relay key never leaves this process.
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#else
#include "online_port.h"
#endif

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "u2_online_abi.h"
#include "reloaded_server.h"
#include "recent_players.h"   // the room members met, for the launcher's "Recently played" list

// the ABI calls (u2_online_abi.h), exported from the library the game runtime loads (gow3_pc/src/u2mp/online_link.cpp)
#ifdef _WIN32
#define U2O_API extern "C" __declspec(dllexport)
#else
#define U2O_API extern "C" __attribute__((visibility("default")))
#endif

namespace {

// ---- protocol constants ----
enum : uint8_t { T_REQUEST = 0, T_REPLY = 1, T_NOTIFY = 2, T_SERVER_INFO = 3 };
enum : uint16_t {
    C_LOGIN = 0, C_TERMINATE = 1, C_RESET_STATE = 7, C_ADD_FRIEND = 8, C_REMOVE_FRIEND = 9, C_GET_SERVER_LIST = 12, C_GET_WORLD_LIST = 13,
    C_CREATE_ROOM = 14, C_JOIN_ROOM = 15, C_LEAVE_ROOM = 16, C_SEARCH_ROOM = 17, C_SET_ROOM_EXT = 19,
    C_GET_ROOM_INT = 20, C_SET_ROOM_INT = 21, C_SET_MEMBER_INT = 23, C_SIGNALING_INFOS = 27,
    C_SEND_MESSAGE = 29, C_RECORD_SCORE = 31, C_SCORE_RANGE = 34, C_SCORE_FRIENDS = 35, C_SCORE_NPID = 36,
    C_SET_PRESENCE = 51, C_MEMBERS_EXT = 62,
};
enum : uint16_t {
    N_USER_JOINED = 0, N_USER_LEFT = 1, N_ROOM_DESTROYED = 2, N_ROOM_INT = 3, N_MEMBER_INT = 4,
    N_FRIEND_QUERY = 5, N_FRIEND_NEW = 6, N_FRIEND_LOST = 7, N_FRIEND_STATUS = 8, N_MESSAGE = 10,
    N_FRIEND_PRESENCE = 11, N_SIGNALING_HELPER = 12,
    N_LAUNCHER_SIGNED_OUT = 0x7f01,   // the launcher's relay itself (u3_online.cpp): the player signed out there
};
constexpr uint32_t HEADER = 15, MAX_PACKET = 0x800000;
constexpr uint16_t NP_PORT = 3658;   // RPCN UDP address server: port 3657 on the RPCN host

uint64_t now_us() {
    return uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
                        std::chrono::steady_clock::now().time_since_epoch()).count());
}

// ---- proto3 ----
struct PbOut {
    std::vector<uint8_t> b;
    void varint(uint64_t v) {
        while (v >= 0x80) { b.push_back(uint8_t(v) | 0x80); v >>= 7; }
        b.push_back(uint8_t(v));
    }
    void key(uint32_t f, uint32_t wt) { varint((uint64_t(f) << 3) | wt); }
    void u(uint32_t f, uint64_t v) { if (v) { key(f, 0); varint(v); } }
    void bytes(uint32_t f, const void *p, size_t n) {
        if (!n) return;
        key(f, 2);
        varint(n);
        const uint8_t *c = static_cast<const uint8_t *>(p);
        b.insert(b.end(), c, c + n);
    }
    void str(uint32_t f, const std::string &s) { bytes(f, s.data(), s.size()); }
    void msg(uint32_t f, const PbOut &m) {   // always written (presence matters)
        key(f, 2);
        varint(m.b.size());
        b.insert(b.end(), m.b.begin(), m.b.end());
    }
    void wrap(uint32_t f, uint32_t v) { PbOut m; m.u(1, v); msg(f, m); }
    void packed(uint32_t f, const std::vector<uint64_t> &v) {
        if (v.empty()) return;
        PbOut m;
        for (uint64_t x : v) m.varint(x);
        key(f, 2);
        varint(m.b.size());
        b.insert(b.end(), m.b.begin(), m.b.end());
    }
};

struct PbIn {
    const uint8_t *p, *e;
    bool err = false;
    PbIn(const uint8_t *a, size_t n) : p(a), e(a + n) {}
    uint64_t varint() {
        uint64_t r = 0;
        for (int s = 0; s < 64; s += 7) {
            if (p >= e) { err = true; return 0; }
            const uint8_t c = *p++;
            r |= uint64_t(c & 0x7f) << s;
            if (!(c & 0x80)) return r;
        }
        err = true;
        return 0;
    }
    // One field: wt 0 -> v; wt 2 -> [sp, sp + sn). Fixed 32/64 are skipped (v = 0).
    bool next(uint32_t &f, uint64_t &v, const uint8_t *&sp, size_t &sn) {
        while (p < e && !err) {
            const uint64_t k = varint();
            f = uint32_t(k >> 3);
            const uint32_t wt = uint32_t(k & 7);
            v = 0; sp = nullptr; sn = 0;
            if (wt == 0) { v = varint(); return !err; }
            if (wt == 2) {
                const uint64_t n = varint();
                if (err || n > uint64_t(e - p)) { err = true; return false; }
                sp = p; sn = size_t(n); p += n;
                return true;
            }
            if (wt == 1) { if (e - p < 8) { err = true; return false; } p += 8; continue; }
            if (wt == 5) { if (e - p < 4) { err = true; return false; } p += 4; continue; }
            err = true;
            return false;
        }
        return false;
    }
};

uint32_t wrapped(const uint8_t *p, size_t n) {   // value of a uint8/uint16 wrapper message
    PbIn in(p, n);
    uint32_t f; uint64_t v; const uint8_t *sp; size_t sn;
    uint32_t r = 0;
    while (in.next(f, v, sp, sn)) if (f == 1) r = uint32_t(v);
    return r;
}

void copy_str(char *dst, size_t cap, const uint8_t *p, size_t n) {
    const size_t k = std::min(n, cap - 1);
    if (k) std::memcpy(dst, p, k);
    dst[k] = 0;
}

// ---- decoders ----
// A little-endian reader over a raw (non-protobuf) body: C strings, bytes, u32.
struct Raw {
    const uint8_t *p;
    size_t n, at = 0;
    bool bad = false;
    std::string str() {
        size_t e = at;
        while (e < n && p[e]) ++e;
        if (e >= n) { bad = true; at = n; return {}; }
        std::string s(reinterpret_cast<const char *>(p) + at, e - at);
        at = e + 1;
        return s;
    }
    uint8_t u8() { if (at + 1 > n) { bad = true; return 0; } return p[at++]; }
    uint32_t u32() {
        uint32_t v = 0;
        if (at + 4 > n) { bad = true; at = n; return 0; }
        std::memcpy(&v, p + at, 4);
        at += 4;
        return v;
    }
    const uint8_t *take(size_t k) {
        if (k > n - at) { bad = true; at = n; return nullptr; }
        const uint8_t *q = p + at;
        at += k;
        return q;
    }
};

void dec_user(const uint8_t *p, size_t n, char *npid, char *name) {
    PbIn in(p, n);
    uint32_t f; uint64_t v; const uint8_t *sp; size_t sn;
    while (in.next(f, v, sp, sn)) {
        if (f == 1 && sp) copy_str(npid, 20, sp, sn);
        else if (f == 2 && sp && name) copy_str(name, 52, sp, sn);
    }
}

void dec_addr(const uint8_t *p, size_t n, uint8_t ip[4], uint16_t &port) {
    PbIn in(p, n);
    uint32_t f; uint64_t v; const uint8_t *sp; size_t sn;
    bool v4 = false;
    while (in.next(f, v, sp, sn)) {
        if (f == 1 && sp && sn == 4) { std::memcpy(ip, sp, 4); v4 = true; }
        else if (f == 2 && sp) port = uint16_t(wrapped(sp, sn));
    }
    if (!v4) { std::memset(ip, 0, 4); port = 0; }   // an IPv6 address: not usable (we register IPv4 only)
}

// BinAttr {1 id w, 2 data}
void dec_bin(const uint8_t *p, size_t n, uint16_t &id, const uint8_t *&data, size_t &len) {
    PbIn in(p, n);
    uint32_t f; uint64_t v; const uint8_t *sp; size_t sn;
    id = 0; data = nullptr; len = 0;
    while (in.next(f, v, sp, sn)) {
        if (f == 1 && sp) id = uint16_t(wrapped(sp, sn));
        else if (f == 2 && sp) { data = sp; len = sn; }
    }
}

void dec_member(const uint8_t *p, size_t n, U2oMember &m) {
    std::memset(&m, 0, sizeof m);
    PbIn in(p, n);
    uint32_t f; uint64_t v; const uint8_t *sp; size_t sn;
    while (in.next(f, v, sp, sn)) {
        switch (f) {
        case 1: if (sp) dec_user(sp, sn, m.npid, m.name); break;
        case 2: m.join_date = v; break;
        case 3: m.id = uint16_t(v); break;
        case 4: if (sp) m.team = uint8_t(wrapped(sp, sn)); break;
        case 7: m.flags = uint32_t(v); m.is_owner = (v & 0x80000000u) ? 1 : 0; break;
        case 8:
            if (sp) {   // RoomMemberBinAttrInternal {1 updateDate, 2 data BinAttr}
                PbIn a(sp, sn);
                uint32_t f2; uint64_t v2; const uint8_t *s2; size_t n2;
                while (a.next(f2, v2, s2, n2)) {
                    if (f2 != 2 || !s2) continue;
                    uint16_t id; const uint8_t *d; size_t l;
                    dec_bin(s2, n2, id, d, l);
                    if (id == 0x59) { m.bin_len = uint32_t(std::min<size_t>(l, sizeof m.bin)); if (d) std::memcpy(m.bin, d, m.bin_len); }
                }
            }
            break;
        default: break;
        }
    }
}

void dec_room(const uint8_t *p, size_t n, U2oRoom &r) {
    const uint16_t my = r.my_id;
    std::memset(&r, 0, sizeof r);
    r.my_id = my;
    PbIn in(p, n);
    uint32_t f; uint64_t v; const uint8_t *sp; size_t sn;
    while (in.next(f, v, sp, sn)) {
        switch (f) {
        case 1: if (sp) r.server = uint16_t(wrapped(sp, sn)); break;
        case 2: r.world = uint32_t(v); break;
        case 4: r.room_id = v; break;
        case 6: r.max_slot = uint16_t(v); break;
        case 7:
            if (sp && r.member_count < U2O_MAX_MEMBERS) dec_member(sp, sn, r.members[r.member_count++]);
            break;
        case 8: if (sp) r.owner_id = uint16_t(wrapped(sp, sn)); break;
        case 10: r.flag_attr = uint32_t(v); break;
        case 11:
            if (sp) {   // BinAttrInternal {1 updateDate, 2 updateMemberId w, 3 data BinAttr}
                PbIn a(sp, sn);
                uint32_t f2; uint64_t v2; const uint8_t *s2; size_t n2;
                while (a.next(f2, v2, s2, n2)) {
                    if (f2 != 3 || !s2) continue;
                    uint16_t id; const uint8_t *d; size_t l;
                    dec_bin(s2, n2, id, d, l);
                    if (id == 0x57 || id == 0x58) {
                        const int k = id - 0x57;
                        r.bin_internal_len[k] = uint32_t(std::min<size_t>(l, 256));
                        if (d) std::memcpy(r.bin_internal[k], d, r.bin_internal_len[k]);
                    }
                }
            }
            break;
        default: break;
        }
    }
    for (uint32_t i = 0; i < r.member_count; ++i) r.members[i].is_owner = r.members[i].id == r.owner_id;
}

void dec_room_ext(const uint8_t *p, size_t n, U2oRoomExt &r) {
    std::memset(&r, 0, sizeof r);
    PbIn in(p, n);
    uint32_t f; uint64_t v; const uint8_t *sp; size_t sn;
    while (in.next(f, v, sp, sn)) {
        switch (f) {
        case 1: if (sp) r.server = uint16_t(wrapped(sp, sn)); break;
        case 2: r.world = uint32_t(v); break;
        case 6: r.room_id = v; break;
        case 7: if (sp) r.open_public_slots = uint16_t(wrapped(sp, sn)); break;
        case 8: if (sp) r.max_slot = uint16_t(wrapped(sp, sn)); break;
        case 10: if (sp) r.cur_members = uint16_t(wrapped(sp, sn)); break;
        case 12: if (sp) dec_user(sp, sn, r.owner_npid, r.owner_name); break;
        case 14: r.flag_attr = uint32_t(v); break;
        case 15:
            if (sp) {   // IntAttr {1 id w, 2 num}
                PbIn a(sp, sn);
                uint32_t f2; uint64_t v2; const uint8_t *s2; size_t n2;
                uint16_t id = 0; uint32_t num = 0;
                while (a.next(f2, v2, s2, n2)) {
                    if (f2 == 1 && s2) id = uint16_t(wrapped(s2, n2));
                    else if (f2 == 2) num = uint32_t(v2);
                }
                if (id >= 0x4c && id <= 0x53) r.int_attr[id - 0x4c] = num;
            }
            break;
        case 16: case 17:
            if (sp) {
                uint16_t id; const uint8_t *d; size_t l;
                dec_bin(sp, sn, id, d, l);
                if (id == 0x54) { r.search_bin_len = uint32_t(std::min<size_t>(l, 64)); if (d) std::memcpy(r.search_bin, d, r.search_bin_len); }
                else if (id == 0x55 || id == 0x56) {
                    const int k = id - 0x55;
                    r.bin_external_len[k] = uint32_t(std::min<size_t>(l, 256));
                    if (d) std::memcpy(r.bin_external[k], d, r.bin_external_len[k]);
                }
            }
            break;
        default: break;
        }
    }
}

// ---- request checks (fatal RPCN errors would end the launcher's session) ----
bool npid_ok(const char *s) {
    if (!s) return false;
    const size_t n = strnlen(s, 17);
    if (n == 0 || n > 16) return false;
    for (size_t i = 0; i < n; ++i)
        if (!(std::isalnum(uint8_t(s[i])) || s[i] == '_' || s[i] == '-')) return false;
    return true;
}

void attr_into(PbOut &out, uint32_t field, const U2oAttr &a, bool is_int) {
    PbOut m;
    m.wrap(1, a.id);
    if (is_int) m.u(2, a.num);
    else m.bytes(2, a.data, a.len);
    out.msg(field, m);
}

// ---- events owned by the queue ----
struct Event {
    U2oEvent e{};
    std::vector<U2oRoom> rooms;
    std::vector<U2oRoomExt> exts;
    std::vector<U2oMember> members;
    std::vector<U2oMessage> msgs;
    std::vector<U2oScore> scores;
    std::vector<uint8_t> blob;   // a message attachment longer than U2oMessage.data
    std::string text;
    void fix() {   // point the C view at the owned storage
        e.room = rooms.empty() ? nullptr : rooms.data();
        e.rooms = exts.empty() ? nullptr : exts.data();
        e.member = members.empty() ? nullptr : members.data();
        if (!msgs.empty() && !blob.empty()) {
            msgs[0].blob = blob.data();
            msgs[0].blob_len = uint32_t(blob.size());
        }
        e.message = msgs.empty() ? nullptr : msgs.data();
        e.scores = scores.empty() ? nullptr : scores.data();
        e.text = text.c_str();
    }
};

struct Pending {
    uint64_t call;
    uint16_t cmd;
    uint64_t room;
    std::string npid;
};

// ---- signaling (RPCS3 signaling_handler, version 3) ----
enum : uint32_t { S_PING = 0, S_PONG = 1, S_CONNECT = 2, S_CONNECT_ACK = 3, S_CONFIRM = 4, S_FINISHED = 5,
                  S_FINISHED_ACK = 6, S_INFO = 7 };

struct Peer {
    std::string npid;
    sockaddr_in addr{};
    int state = U2O_PEER_INACTIVE;
    bool we_connect = false;
    uint64_t last_rx = 0, next_connect = 0, next_ping = 0, next_info = 0, next_ack = 0;
    int info_left = 0;
    bool acking = false;
    bool peer_activated = false;   // the peer's CONFIRM came (it has our CONNECT_ACK); not our own link state
    uint64_t ack_ts = 0;   // the peer's CONNECT timestamp, echoed by every CONNECT_ACK (RPCS3 checks it)
    uint32_t rtt = 0;
    int reported = -1;
};

struct Datagram {
    uint16_t vport;
    std::string npid;
    std::vector<uint8_t> data;
};

class Link {
public:
    std::mutex m;                       // events, outgoing, state text
    std::mutex pm;                      // peers, datagrams, udp sends
    std::atomic<int> state{U2O_OFF};
    std::string text;
    std::deque<Event> events;
    Event current;
    std::atomic<bool> stop{false};
    std::thread th;
    std::string com_id;                 // 12 bytes
    std::string my_npid;
    std::wstring recent_path;           // UNCHARTED_U2MP_RECENT: u2-recent-players.txt of the launcher ("" = none)
    std::string my_name;                // the online name of the Login reply
    std::map<std::string, U2oFriend> friends;   // under m
    std::vector<std::string> requests_in, requests_out;   // friend requests to us / from us (under m)
    uint64_t user_id = 0;
    uint64_t next_call = 1;
    std::vector<uint32_t> worlds;       // from GetWorldList (requests use only these)
    uint16_t server = 0;
    std::map<uint64_t, U2oRoom> rooms;  // rooms we are in, by id
    std::map<std::string, Peer> peers;
    std::deque<Datagram> inbox;
    SOCKET udp = INVALID_SOCKET;

    struct Out { uint16_t cmd; std::vector<uint8_t> body; Pending pending; };
    std::deque<Out> outgoing;

    void start(uint16_t port, const std::string &key) {
        stop = false;
        state = U2O_CONNECTING;
        th = std::thread([this, port, key] { run(port, key); });
    }

    void finish() {
        stop = true;
        if (th.joinable()) th.join();
        state = U2O_OFF;
    }

    uint64_t queue(uint16_t cmd, std::vector<uint8_t> body, uint64_t room = 0, const std::string &npid = "") {
        if (state != U2O_READY) return 0;
        std::lock_guard<std::mutex> l(m);
        const uint64_t call = next_call++;
        outgoing.push_back(Out{cmd, std::move(body), Pending{call, cmd, room, npid}});
        return call;
    }

    std::vector<uint8_t> shape_a(const PbOut &pb) const {
        std::vector<uint8_t> b(com_id.begin(), com_id.end());
        const uint32_t n = uint32_t(pb.b.size());
        b.insert(b.end(), reinterpret_cast<const uint8_t *>(&n), reinterpret_cast<const uint8_t *>(&n) + 4);
        b.insert(b.end(), pb.b.begin(), pb.b.end());
        return b;
    }

    bool world_known(uint32_t w) {
        std::lock_guard<std::mutex> l(m);
        return std::find(worlds.begin(), worlds.end(), w) != worlds.end();
    }

    void push(Event &&ev) {
        std::lock_guard<std::mutex> l(m);
        events.push_back(std::move(ev));
    }

    // ---- friends (Login reply, notifications 5..8 and 11) ----
    int friend_list(U2oFriend *out, int cap) {
        std::lock_guard<std::mutex> l(m);
        int k = 0;
        for (int pass = 0; pass < 2; ++pass)   // online first
            for (auto &f : friends) {
                if ((pass == 0) != (f.second.online != 0)) continue;
                if (out && k < cap) out[k] = f.second;
                ++k;
            }
        return k;
    }

    void drop_request(const std::string &who) {   // under m
        requests_in.erase(std::remove(requests_in.begin(), requests_in.end(), who), requests_in.end());
        requests_out.erase(std::remove(requests_out.begin(), requests_out.end(), who), requests_out.end());
    }

    // names (NUL-separated) of the requests to us (in) or from us (out); returns the count
    int request_list(bool in, char *out, int cap) {
        std::lock_guard<std::mutex> l(m);
        const auto &v = in ? requests_in : requests_out;
        int at = 0;
        for (const std::string &n : v) {
            if (!out || at + int(n.size()) + 1 >= cap) break;
            std::memcpy(out + at, n.c_str(), n.size() + 1);
            at += int(n.size()) + 1;
        }
        if (out && cap > 0) out[std::min(at, cap - 1)] = 0;
        return int(v.size());
    }

    void friend_event(const std::string &npid, int32_t what) {
        Event ev;
        ev.e.kind = U2O_EV_FRIEND;
        ev.e.state = uint32_t(what);
        std::snprintf(ev.e.npid, sizeof ev.e.npid, "%s", npid.c_str());
        push(std::move(ev));
    }

    // RPCN presence: com_id[12], title, status, comment (C strings), u32 len + data
    void read_presence(Raw &r, U2oFriend &f) {
        const uint8_t *cid = r.take(12);
        const std::string title = r.str(), status = r.str(), comment = r.str();
        const uint32_t len = r.u32();
        const uint8_t *data = r.take(len);
        if (r.bad) return;
        f.same_game = cid && com_id.size() == 12 && std::memcmp(cid, com_id.data(), 12) == 0;
        std::snprintf(f.title, sizeof f.title, "%s", title.c_str());
        std::snprintf(f.status, sizeof f.status, "%s", status.c_str());
        std::snprintf(f.comment, sizeof f.comment, "%s", comment.c_str());
        f.data_len = std::min<uint32_t>(len, uint32_t(sizeof f.data));
        if (data && f.data_len) std::memcpy(f.data, data, f.data_len);
    }

    // Login reply after the user id: u32 count, then per friend: npid, u8 online, presence
    void parse_login_friends(const std::vector<uint8_t> &b, size_t at) {
        Raw r{b.data(), b.size(), at};
        const uint32_t count = r.u32();
        std::map<std::string, U2oFriend> list;
        for (uint32_t i = 0; i < count && i < 4096 && !r.bad; ++i) {
            U2oFriend f{};
            const std::string name = r.str();
            f.online = r.u8() != 0;
            read_presence(r, f);
            if (r.bad || name.empty()) break;
            std::snprintf(f.npid, sizeof f.npid, "%s", name.c_str());
            list[name] = f;
        }
        // then the requests we sent and the ones we got (u32 count + names each)
        std::vector<std::string> out_list, in_list;
        for (auto *v : {&out_list, &in_list}) {
            const uint32_t k = r.u32();
            for (uint32_t i = 0; i < k && i < 4096 && !r.bad; ++i) {
                std::string n = r.str();
                if (!r.bad && !n.empty()) v->push_back(n);
            }
        }
        {
            std::lock_guard<std::mutex> l(m);
            friends = std::move(list);
            requests_out = std::move(out_list);
            requests_in = std::move(in_list);
        }
        friend_event("", U2O_FRIEND_LIST);
    }

    // ---- peers ----
    int peer_connect(const std::string &npid, const uint8_t ip[4], uint16_t port) {
        if (udp == INVALID_SOCKET || !npid_ok(npid.c_str())) return 0;
        std::lock_guard<std::mutex> l(pm);
        Peer &p = peers[npid];
        p.npid = npid;
        if (ip && (ip[0] | ip[1] | ip[2] | ip[3]) && port) {
            p.addr.sin_family = AF_INET;
            std::memcpy(&p.addr.sin_addr, ip, 4);
            p.addr.sin_port = htons(port);
        }
        if (p.state == U2O_PEER_ACTIVE) return 1;
        p.we_connect = true;
        p.state = U2O_PEER_PENDING;
        p.next_connect = 0;
        if (!p.last_rx) p.last_rx = now_us();
        return 1;
    }

    void peer_disconnect(const std::string &npid) {
        std::lock_guard<std::mutex> l(pm);
        auto it = peers.find(npid);
        if (it == peers.end()) return;
        if (it->second.addr.sin_port) send_sig(it->second, S_FINISHED, 0);
        peers.erase(it);
    }

    int peer_state(const std::string &npid, uint32_t *rtt) {
        std::lock_guard<std::mutex> l(pm);
        auto it = peers.find(npid);
        if (it == peers.end()) return U2O_PEER_INACTIVE;
        if (rtt) *rtt = it->second.rtt;
        return it->second.state;
    }

    int send_game(const std::string &npid, uint16_t dst, uint16_t src, const uint8_t *data, uint32_t len) {
        if (udp == INVALID_SOCKET || len > 1400) return 0;
        sockaddr_in to;
        {
            std::lock_guard<std::mutex> l(pm);
            auto it = peers.find(npid);
            if (it == peers.end() || !it->second.addr.sin_port) return 0;
            to = it->second.addr;
        }
        uint8_t b[1406];
        const uint16_t flags = 1;
        std::memcpy(b, &dst, 2); std::memcpy(b + 2, &src, 2); std::memcpy(b + 4, &flags, 2);
        if (len) std::memcpy(b + 6, data, len);
        return sendto(udp, reinterpret_cast<const char *>(b), int(len + 6), 0, reinterpret_cast<sockaddr *>(&to), sizeof to) > 0;
    }

    int recv_game(uint16_t vport, uint8_t *data, uint32_t cap, char npid[20]) {
        std::lock_guard<std::mutex> l(pm);
        for (auto it = inbox.begin(); it != inbox.end(); ++it) {
            if (it->vport != vport) continue;
            if (it->data.size() > cap) return -1;
            const int n = int(it->data.size());
            if (n) std::memcpy(data, it->data.data(), it->data.size());
            if (npid) std::snprintf(npid, 20, "%s", it->npid.c_str());
            inbox.erase(it);
            return n ? n : 0;
        }
        return 0;
    }

private:
    SOCKET sock = INVALID_SOCKET;
    std::map<uint64_t, Pending> pending;
    uint64_t wire_next = 1;
    sockaddr_in rpcn_udp{};
    bool rpcn_udp_ok = false;
    uint8_t local_ip[4] = {0, 0, 0, 0};
    uint64_t next_rpcn_ping = 0;
    bool pong_seen = false;
    uint8_t public_ip[4] = {0, 0, 0, 0};
    uint16_t public_port = 0;

    void fail(const std::string &why) {
        {
            std::lock_guard<std::mutex> l(m);
            text = why;
        }
        state = U2O_FAILED;
        Event ev;
        ev.e.kind = U2O_EV_LINK_LOST;
        ev.text = why;
        push(std::move(ev));
    }
    // the launcher said its session was signed out on purpose: U2O_EV_SIGNED_OUT, then the link is lost as usual
    void signed_out() {
        Event ev;
        ev.e.kind = U2O_EV_SIGNED_OUT;
        push(std::move(ev));
        fail("Signed out of RPCN in the launcher");
    }

    bool send_all(const uint8_t *p, size_t n) {
        while (n) {
            const int k = send(sock, reinterpret_cast<const char *>(p), int(std::min<size_t>(n, 0x10000)), 0);
            if (k <= 0) return false;
            p += k; n -= size_t(k);
        }
        return true;
    }

    bool recv_all(uint8_t *p, size_t n) {
        while (n) {
            const int k = recv(sock, reinterpret_cast<char *>(p), int(std::min<size_t>(n, 0x10000)), 0);
            if (k <= 0) return false;
            p += k; n -= size_t(k);
        }
        return true;
    }

    bool send_packet(uint16_t cmd, uint64_t id, const std::vector<uint8_t> &body) {
        std::vector<uint8_t> o(HEADER + body.size());
        const uint32_t size = uint32_t(o.size());
        o[0] = T_REQUEST;
        std::memcpy(&o[1], &cmd, 2); std::memcpy(&o[3], &size, 4); std::memcpy(&o[7], &id, 8);
        if (!body.empty()) std::memcpy(&o[HEADER], body.data(), body.size());
        return send_all(o.data(), o.size());
    }

    struct Packet { uint8_t type = 0; uint16_t cmd = 0; uint64_t id = 0; std::vector<uint8_t> body; };

    bool read_packet(Packet &p) {
        uint8_t h[HEADER];
        if (!recv_all(h, HEADER)) return false;
        uint32_t size;
        p.type = h[0];
        std::memcpy(&p.cmd, h + 1, 2); std::memcpy(&size, h + 3, 4); std::memcpy(&p.id, h + 7, 8);
        if (size < HEADER || size > MAX_PACKET) return false;
        p.body.assign(size - HEADER, 0);
        return size == HEADER || recv_all(p.body.data(), size - HEADER);
    }

    // wait for the TCP socket (and serve UDP meanwhile)
    int wait(int ms) {
        fd_set r;
        FD_ZERO(&r);
        FD_SET(sock, &r);
        if (udp != INVALID_SOCKET) FD_SET(udp, &r);
        timeval tv{}; tv.tv_sec = 0; tv.tv_usec = ms * 1000;   // (assigned: tv_usec is an int on macOS)
        if (select(0, &r, nullptr, nullptr, &tv) <= 0) return 0;
        int got = 0;
        if (udp != INVALID_SOCKET && FD_ISSET(udp, &r)) { udp_read(); got |= 2; }
        if (FD_ISSET(sock, &r)) got |= 1;
        return got;
    }

    bool wait_packet(Packet &p, int timeout_ms) {
        const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
        while (!stop) {
            if (wait(100) & 1) return read_packet(p);
            if (std::chrono::steady_clock::now() > end) return false;
        }
        return false;
    }

    void run(uint16_t port, std::string key) {
        WSADATA w;
        WSAStartup(MAKEWORD(2, 2), &w);
        sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        a.sin_port = htons(port);
        BOOL nodelay = TRUE;
        if (sock != INVALID_SOCKET) setsockopt(sock, IPPROTO_TCP, TCP_NODELAY, (const char *)&nodelay, sizeof nodelay);
        if (sock == INVALID_SOCKET || connect(sock, reinterpret_cast<sockaddr *>(&a), sizeof a) != 0) {
            fail("The launcher's RPCN session is not reachable (is the launcher still open?)");
            return cleanup(key);
        }
        Packet p;
        const bool keyed = send_all(reinterpret_cast<const uint8_t *>(key.data()), key.size());
        SecureZeroMemory(&key[0], key.size());
        const bool answered = keyed && wait_packet(p, 10000);
        if (answered && p.type == T_NOTIFY && p.cmd == N_LAUNCHER_SIGNED_OUT) {   // not signed in in the launcher
            signed_out();
            return cleanup(key);
        }
        if (!answered || p.type != T_SERVER_INFO) {
            fail("The launcher refused the RPCN link (sign in again in the launcher)");
            return cleanup(key);
        }
        const uint64_t login_id = wire_next++;
        if (!send_packet(C_LOGIN, login_id, {})) {
            fail("The RPCN link closed");
            return cleanup(key);
        }
        for (;;) {
            if (!wait_packet(p, 15000)) {
                fail("No answer through the launcher's RPCN session");
                return cleanup(key);
            }
            if (p.type == T_REPLY && p.cmd == C_LOGIN && p.id == login_id) break;
            if (p.type == T_NOTIFY && p.cmd == N_LAUNCHER_SIGNED_OUT) {
                signed_out();
                return cleanup(key);
            }
            if (p.type == T_NOTIFY) notification(p);
        }
        if (p.body.empty() || p.body[0] != 0) {
            fail("The launcher's RPCN session is not signed in");
            return cleanup(key);
        }
        std::string name;
        {   // u8 error, online name, avatar URL, u64 user id
            size_t at = 1;
            auto cs = [&](std::string *out) {
                size_t e = at;
                while (e < p.body.size() && p.body[e]) ++e;
                if (out) out->assign(reinterpret_cast<const char *>(p.body.data()) + at, e - at);
                at = e + 1;
            };
            cs(&name);
            cs(nullptr);
            if (at + 8 <= p.body.size()) {
                std::memcpy(&user_id, &p.body[at], 8);
                parse_login_friends(p.body, at + 8);
            }
        }
        {
            std::lock_guard<std::mutex> l(m);
            text = name;
            my_name = name;
        }
        state = U2O_READY;
        while (!stop) {
            pump_outgoing();
            udp_tick();
            const int got = wait(10);
            if (!(got & 1)) continue;
            if (!read_packet(p)) {
                if (!stop) fail("The launcher's RPCN session ended");
                break;
            }
            if (p.type == T_NOTIFY && p.cmd == N_LAUNCHER_SIGNED_OUT) {   // the launcher closes the link next
                signed_out();
                break;
            }
            if (p.type == T_NOTIFY) notification(p);
            else if (p.type == T_REPLY) reply(p);
        }
        if (sock != INVALID_SOCKET && state == U2O_READY) {
            PbOut none;   // friends see us leave the game: an empty presence under the empty com id
            std::vector<uint8_t> body = shape_a(none);
            static const char empty_com[] = "000000000_00";
            std::memcpy(body.data(), empty_com, std::min<size_t>(com_id.size(), sizeof empty_com - 1));
            send_packet(C_SET_PRESENCE, wire_next++, body);
            send_packet(C_RESET_STATE, wire_next++, {});   // leaves our rooms; the launcher's session stays
            send_packet(C_TERMINATE, wire_next++, {});     // closes only the link
        }
        cleanup(key);
    }

    uint64_t hold_since = 0;   // a create / join waiting for the first pong
    void pump_outgoing() {
        for (;;) {
            Out o;
            uint16_t c = 0;
            {
                std::lock_guard<std::mutex> l(m);
                if (outgoing.empty()) return;
                c = outgoing.front().cmd;
            }
            // The UDP socket opens with the first room. The menu's Friends list uses this link in Uncharted 1 and 3 too
            // and never has a room: there UDP 3658 stays free for Uncharted 3's own link, and the RPCN server gets this
            // account's address from that link only.
            if ((c == C_CREATE_ROOM || c == C_JOIN_ROOM) && udp == INVALID_SOCKET) udp_open();
            {
                std::lock_guard<std::mutex> l(m);
                if ((c == C_CREATE_ROOM || c == C_JOIN_ROOM) && !pong_seen && rpcn_udp_ok) {
                    // RPCN copies our signaling address into the room at create / join time (later pings
                    // do not update it): wait for the first pong, up to 2 s.
                    const uint64_t t = now_us();
                    if (!hold_since) hold_since = t;
                    if (t - hold_since < 2000000) return;
                }
                o = std::move(outgoing.front());
                outgoing.pop_front();
            }
            hold_since = 0;
            const uint64_t wire = wire_next++;
            pending[wire] = o.pending;
            if (o.cmd == C_CREATE_ROOM || o.cmd == C_JOIN_ROOM) rpcn_ping();   // the server needs our address first
            if (!send_packet(o.cmd, wire, o.body)) {
                fail("The RPCN link closed");
                stop = true;
                return;
            }
        }
    }

    // ---- replies ----
    void reply(const Packet &p) {
        auto it = pending.find(p.id);
        if (it == pending.end()) return;
        const Pending pd = it->second;
        pending.erase(it);
        const uint8_t err = p.body.empty() ? 0xff : p.body[0];
        if (pd.cmd == C_ADD_FRIEND && err && !pd.npid.empty()) {   // NotFound / Blocked / AlreadyFriend: no request
            std::lock_guard<std::mutex> l(m);
            requests_out.erase(std::remove(requests_out.begin(), requests_out.end(), pd.npid), requests_out.end());
        }
        const uint8_t *b = p.body.data() + (p.body.empty() ? 0 : 1);
        const size_t n = p.body.empty() ? 0 : p.body.size() - 1;
        Event ev;
        ev.e.request = pd.call;
        ev.e.error = err;
        ev.e.room_id = pd.room;
        auto pb = [&](const uint8_t *&q, size_t &qn) {   // u32 len + protobuf
            if (n < 4) return false;
            uint32_t l; std::memcpy(&l, b, 4);
            if (l > n - 4) return false;
            q = b + 4; qn = l;
            return true;
        };
        switch (pd.cmd) {
        case C_GET_SERVER_LIST: {
            uint16_t count = 0;
            if (!err && n >= 2) std::memcpy(&count, b, 2);
            if (!err && count && n >= 4) {
                std::memcpy(&server, b + 2, 2);   // the lowest id: every PC picks the same server
                for (uint16_t i = 1; i < count && 2 + 2 * size_t(i) + 2 <= n; ++i) {
                    uint16_t sv; std::memcpy(&sv, b + 2 + 2 * size_t(i), 2);
                    if (sv < server) server = sv;
                }
                std::vector<uint8_t> body(com_id.begin(), com_id.end());
                body.push_back(uint8_t(server)); body.push_back(uint8_t(server >> 8));
                const uint64_t wire = wire_next++;
                pending[wire] = Pending{pd.call, C_GET_WORLD_LIST, 0, ""};
                if (!send_packet(C_GET_WORLD_LIST, wire, body)) fail("The RPCN link closed");
                return;
            }
            ev.e.kind = U2O_EV_WORLD;
            if (!ev.e.error) ev.e.error = 26;   // no server for this game
            break;
        }
        case C_GET_WORLD_LIST: {
            ev.e.kind = U2O_EV_WORLD;
            uint32_t count = 0;
            if (!err && n >= 4) std::memcpy(&count, b, 4);
            std::lock_guard<std::mutex> l(m);
            worlds.clear();
            for (uint32_t i = 0; i < count && 4 + 4 * size_t(i) + 4 <= n; ++i) {
                uint32_t w; std::memcpy(&w, b + 4 + 4 * size_t(i), 4);
                worlds.push_back(w);
            }
            if (!err && worlds.empty()) ev.e.error = 26;
            ev.e.server = server;
            ev.e.world = worlds.empty() ? 0 : *std::min_element(worlds.begin(), worlds.end());   // same on every PC
            // The whole list in the server's order, for the runtime's log: a PS3 takes the first world of the first
            // server (crossplay question Q1), we the lowest.
            ev.text = "world list of server " + std::to_string(server) + ":";
            for (uint32_t w : worlds) ev.text += " " + std::to_string(w);
            break;
        }
        case C_CREATE_ROOM: case C_JOIN_ROOM: {
            ev.e.kind = pd.cmd == C_CREATE_ROOM ? U2O_EV_ROOM_CREATED : U2O_EV_ROOM_JOINED;
            const uint8_t *q; size_t qn;
            if (err || !pb(q, qn)) { if (!err) ev.e.error = 1; break; }
            U2oRoom room{};
            PbIn in(q, qn);
            uint32_t f; uint64_t v; const uint8_t *sp; size_t sn;
            struct Sig { uint16_t id; uint8_t ip[4]; uint16_t port; };
            std::vector<Sig> sigs;
            while (in.next(f, v, sp, sn)) {
                if (f == 1 && sp) dec_room(sp, sn, room);
                else if (f == 2 && sp && pd.cmd == C_JOIN_ROOM) {   // Matching2SignalingInfo {1 member_id w, 2 addr}
                    Sig s{}; PbIn a(sp, sn);
                    uint32_t f2; uint64_t v2; const uint8_t *s2; size_t n2;
                    while (a.next(f2, v2, s2, n2)) {
                        if (f2 == 1 && s2) s.id = uint16_t(wrapped(s2, n2));
                        else if (f2 == 2 && s2) dec_addr(s2, n2, s.ip, s.port);
                    }
                    sigs.push_back(s);
                }
            }
            room.my_id = find_me(room, pd.cmd == C_CREATE_ROOM);
            for (const Sig &s : sigs)
                for (uint32_t i = 0; i < room.member_count; ++i)
                    if (room.members[i].id == s.id) { std::memcpy(room.members[i].ip, s.ip, 4); room.members[i].port = s.port; }
            {
                std::lock_guard<std::mutex> l(m);
                rooms[room.room_id] = room;
            }
            if (pd.cmd == C_JOIN_ROOM) note_met(room.members, room.member_count, room.my_id);
            ev.e.room_id = room.room_id;
            ev.rooms.push_back(room);
            break;
        }
        case C_LEAVE_ROOM: {
            ev.e.kind = U2O_EV_ROOM_LEFT;
            uint64_t rid = pd.room;
            if (n >= 8) std::memcpy(&rid, b, 8);
            ev.e.room_id = rid;
            std::lock_guard<std::mutex> l(m);
            rooms.erase(rid);
            break;
        }
        case C_SEARCH_ROOM: {
            ev.e.kind = U2O_EV_SEARCH;
            const uint8_t *q; size_t qn;
            if (err || !pb(q, qn)) { if (!err) ev.e.error = 1; break; }
            PbIn in(q, qn);
            uint32_t f; uint64_t v; const uint8_t *sp; size_t sn;
            while (in.next(f, v, sp, sn)) {
                if (f == 2) ev.e.total = uint32_t(v);
                else if (f == 3 && sp && ev.exts.size() < U2O_MAX_ROOMS) { U2oRoomExt r; dec_room_ext(sp, sn, r); ev.exts.push_back(r); }
            }
            ev.e.count = uint32_t(ev.exts.size());
            break;
        }
        case C_GET_ROOM_INT: {   // our own refresh after the owner left: report it as an update
            const uint8_t *q; size_t qn;
            if (err || !pb(q, qn)) return;
            U2oRoom room{};
            {
                std::lock_guard<std::mutex> l(m);
                auto r = rooms.find(pd.room);
                if (r == rooms.end()) return;
                room.my_id = r->second.my_id;
            }
            dec_room(q, qn, room);
            {
                std::lock_guard<std::mutex> l(m);
                rooms[room.room_id] = room;
            }
            ev.e.kind = U2O_EV_ROOM_UPDATED;
            ev.e.request = 0;
            ev.e.room_id = room.room_id;
            ev.rooms.push_back(room);
            break;
        }
        case C_MEMBERS_EXT: {
            ev.e.kind = U2O_EV_MEMBERS_EXT;
            const uint8_t *q; size_t qn;
            if (err || !pb(q, qn)) { if (!err) ev.e.error = 1; break; }
            PbIn in(q, qn);
            uint32_t f; uint64_t v; const uint8_t *sp; size_t sn;
            while (in.next(f, v, sp, sn)) {
                if (f != 1 || !sp || ev.members.size() >= U2O_MAX_MEMBERS) continue;
                U2oMember mb{};
                PbIn a(sp, sn);
                uint32_t f2; uint64_t v2; const uint8_t *s2; size_t n2;
                while (a.next(f2, v2, s2, n2)) {
                    if (f2 == 1 && s2) dec_user(s2, n2, mb.npid, mb.name);
                    else if (f2 == 2) mb.join_date = v2;
                    else if (f2 == 3 && s2) mb.is_owner = wrapped(s2, n2) == 2;
                }
                ev.members.push_back(mb);
            }
            ev.e.count = uint32_t(ev.members.size());
            break;
        }
        case C_SIGNALING_INFOS: {
            ev.e.kind = U2O_EV_PEER_ADDRESS;
            std::snprintf(ev.e.npid, sizeof ev.e.npid, "%s", pd.npid.c_str());
            const uint8_t *q; size_t qn;
            if (!err && pb(q, qn)) dec_addr(q, qn, ev.e.ip, ev.e.port);
            break;
        }
        case C_RECORD_SCORE:   // u8 err + u32 rank
            ev.e.kind = U2O_EV_SCORES;
            if (!err && n >= 4) std::memcpy(&ev.e.state, b, 4);
            break;
        case C_SCORE_RANGE: case C_SCORE_FRIENDS: case C_SCORE_NPID: {   // u32 len + GetScoreResponse
            ev.e.kind = U2O_EV_SCORES;
            const uint8_t *q; size_t qn;
            if (err || !pb(q, qn)) { if (!err) ev.e.error = 1; break; }
            PbIn in(q, qn);
            uint32_t f; uint64_t v; const uint8_t *sp; size_t sn;
            size_t comment = 0, info = 0;
            while (in.next(f, v, sp, sn)) {
                if (f == 1 && sp && ev.scores.size() < 100) {   // ScoreRankData
                    U2oScore sc{};
                    PbIn a(sp, sn);
                    uint32_t f2; uint64_t v2; const uint8_t *s2; size_t n2;
                    while (a.next(f2, v2, s2, n2)) {
                        if (f2 == 1 && s2) copy_str(sc.npid, sizeof sc.npid, s2, n2);
                        else if (f2 == 2 && s2) copy_str(sc.name, sizeof sc.name, s2, n2);
                        else if (f2 == 3) sc.pc_id = int32_t(v2);
                        else if (f2 == 4) sc.rank = uint32_t(v2);
                        else if (f2 == 5) sc.score = int64_t(v2);
                        else if (f2 == 7) sc.record_date = v2;
                    }
                    ev.scores.push_back(sc);
                } else if (f == 2 && sp) {   // comments, in row order
                    if (comment < ev.scores.size()) copy_str(ev.scores[comment].comment, sizeof ev.scores[comment].comment, sp, sn);
                    ++comment;
                } else if (f == 3 && sp) {   // game infos {1 data}, in row order
                    if (info < ev.scores.size()) {
                        PbIn a(sp, sn);
                        uint32_t f2; uint64_t v2; const uint8_t *s2; size_t n2;
                        while (a.next(f2, v2, s2, n2))
                            if (f2 == 1 && s2) {
                                U2oScore &sc = ev.scores[info];
                                sc.info_len = uint32_t(std::min(n2, sizeof sc.info));
                                std::memcpy(sc.info, s2, sc.info_len);
                            }
                    }
                    ++info;
                } else if (f == 5) {
                    ev.e.total = uint32_t(v);
                }
            }
            ev.e.count = uint32_t(ev.scores.size());
            break;
        }
        default:
            ev.e.kind = U2O_EV_DONE;
            break;
        }
        push(std::move(ev));
    }

    uint16_t find_me(const U2oRoom &room, bool created) {
        for (uint32_t i = 0; i < room.member_count; ++i)
            if (!my_npid.empty() && my_npid == room.members[i].npid) return room.members[i].id;
        if (created) return room.owner_id;
        uint16_t best = 0; uint64_t date = 0;   // no NpId given: the newest member is the one who just joined
        for (uint32_t i = 0; i < room.member_count; ++i)
            if (room.members[i].join_date >= date) { date = room.members[i].join_date; best = room.members[i].id; }
        return best;
    }

    // the room members other than us (member id `me`) were met now: they go to the launcher's recent players file
    void note_met(const U2oMember *members, uint32_t n, uint16_t me) {
        std::vector<std::string> names;
        for (uint32_t i = 0; i < n; ++i) {
            std::string name(members[i].npid, strnlen(members[i].npid, sizeof members[i].npid));
            if (members[i].id != me && name != my_npid) names.push_back(std::move(name));
        }
        recent_players::add(recent_path, names);
    }

    // ---- notifications ----
    void notification(const Packet &p) {
        const uint8_t *b = p.body.data();
        const size_t n = p.body.size();
        Event ev;
        auto pb_at = [&](size_t off, const uint8_t *&q, size_t &qn) {
            if (n < off + 4) return false;
            uint32_t l; std::memcpy(&l, b + off, 4);
            if (l > n - off - 4) return false;
            q = b + off + 4; qn = l;
            return true;
        };
        const uint8_t *q; size_t qn;
        switch (p.cmd) {
        case N_USER_JOINED: {   // u32 len + {1 room_id, 2 RoomMemberUpdateInfo{1 member}, 3 SignalingAddr}
            if (!pb_at(0, q, qn)) return;
            U2oMember mb{};
            PbIn in(q, qn);
            uint32_t f; uint64_t v; const uint8_t *sp; size_t sn;
            while (in.next(f, v, sp, sn)) {
                if (f == 1) ev.e.room_id = v;
                else if (f == 2 && sp) {
                    PbIn a(sp, sn);
                    uint32_t f2; uint64_t v2; const uint8_t *s2; size_t n2;
                    while (a.next(f2, v2, s2, n2)) if (f2 == 1 && s2) dec_member(s2, n2, mb);
                } else if (f == 3 && sp) dec_addr(sp, sn, mb.ip, mb.port);
            }
            ev.e.kind = U2O_EV_MEMBER_JOINED;
            {
                std::lock_guard<std::mutex> l(m);
                auto r = rooms.find(ev.e.room_id);
                if (r != rooms.end() && r->second.member_count < U2O_MAX_MEMBERS) r->second.members[r->second.member_count++] = mb;
            }
            note_met(&mb, 1, 0xffff);   // a member who just joined is never us (our own join is the JoinRoom reply)
            ev.members.push_back(mb);
            break;
        }
        case N_USER_LEFT: {   // u64 room + u32 len + RoomMemberUpdateInfo {1 member, 2 cause w}
            if (n < 8 || !pb_at(8, q, qn)) return;
            std::memcpy(&ev.e.room_id, b, 8);
            U2oMember mb{};
            PbIn in(q, qn);
            uint32_t f; uint64_t v; const uint8_t *sp; size_t sn;
            while (in.next(f, v, sp, sn)) {
                if (f == 1 && sp) dec_member(sp, sn, mb);
                else if (f == 2 && sp) ev.e.cause = wrapped(sp, sn);
            }
            ev.e.kind = U2O_EV_MEMBER_LEFT;
            bool owner_left = false;
            {
                std::lock_guard<std::mutex> l(m);
                auto r = rooms.find(ev.e.room_id);
                if (r != rooms.end()) {
                    U2oRoom &room = r->second;
                    for (uint32_t i = 0; i < room.member_count; ++i)
                        if (room.members[i].id == mb.id) {
                            room.members[i] = room.members[--room.member_count];
                            break;
                        }
                    owner_left = mb.id == room.owner_id;
                    ev.e.state = room.owner_id;
                }
            }
            ev.members.push_back(mb);
            const uint64_t rid = ev.e.room_id;
            bool still_with_us = false;   // e.g. the party room while the member moves to a match room
            {
                std::lock_guard<std::mutex> l(m);
                for (const auto &kv : rooms)
                    for (uint32_t i = 0; i < kv.second.member_count && !still_with_us; ++i)
                        still_with_us = std::strncmp(kv.second.members[i].npid, mb.npid, sizeof mb.npid) == 0;
            }
            push(std::move(ev));
            if (!still_with_us) peer_disconnect(mb.npid);
            if (owner_left) {   // RPCN moves the ownership silently: ask for the room data again
                PbOut pbo;
                pbo.u(1, rid);
                const uint64_t wire = wire_next++;
                pending[wire] = Pending{0, C_GET_ROOM_INT, rid, ""};
                send_packet(C_GET_ROOM_INT, wire, shape_a(pbo));
            }
            return;
        }
        case N_ROOM_DESTROYED:
            if (n < 8) return;
            std::memcpy(&ev.e.room_id, b, 8);
            ev.e.kind = U2O_EV_ROOM_LEFT;
            {
                std::lock_guard<std::mutex> l(m);
                rooms.erase(ev.e.room_id);
            }
            break;
        case N_ROOM_INT: {   // u64 room + u32 len + {1 newRoomDataInternal}
            if (n < 8 || !pb_at(8, q, qn)) return;
            std::memcpy(&ev.e.room_id, b, 8);
            U2oRoom room{};
            {
                std::lock_guard<std::mutex> l(m);
                auto r = rooms.find(ev.e.room_id);
                if (r != rooms.end()) room.my_id = r->second.my_id;
            }
            PbIn in(q, qn);
            uint32_t f; uint64_t v; const uint8_t *sp; size_t sn;
            while (in.next(f, v, sp, sn)) if (f == 1 && sp) dec_room(sp, sn, room);
            {
                std::lock_guard<std::mutex> l(m);
                auto r = rooms.find(room.room_id);
                if (r == rooms.end()) return;   // a room we have left meanwhile
                r->second = room;
            }
            ev.e.kind = U2O_EV_ROOM_UPDATED;
            ev.rooms.push_back(room);
            break;
        }
        case N_MEMBER_INT: {   // u64 room + u32 len + {1 newRoomMemberDataInternal}
            if (n < 8 || !pb_at(8, q, qn)) return;
            std::memcpy(&ev.e.room_id, b, 8);
            U2oMember mb{};
            PbIn in(q, qn);
            uint32_t f; uint64_t v; const uint8_t *sp; size_t sn;
            while (in.next(f, v, sp, sn)) if (f == 1 && sp) dec_member(sp, sn, mb);
            {
                std::lock_guard<std::mutex> l(m);
                auto r = rooms.find(ev.e.room_id);
                if (r != rooms.end())
                    for (uint32_t i = 0; i < r->second.member_count; ++i)
                        if (r->second.members[i].id == mb.id) {
                            mb.ip[0] = r->second.members[i].ip[0]; mb.ip[1] = r->second.members[i].ip[1];
                            mb.ip[2] = r->second.members[i].ip[2]; mb.ip[3] = r->second.members[i].ip[3];
                            mb.port = r->second.members[i].port;
                            r->second.members[i] = mb;
                        }
            }
            ev.e.kind = U2O_EV_MEMBER_UPDATED;
            ev.members.push_back(mb);
            break;
        }
        case N_SIGNALING_HELPER: {   // u32 len + {1 npid, 2 addr}: open our NAT toward that player
            if (!pb_at(0, q, qn)) return;
            char npid[20] = {};
            uint8_t ip[4] = {0, 0, 0, 0};
            uint16_t port = 0;
            PbIn in(q, qn);
            uint32_t f; uint64_t v; const uint8_t *sp; size_t sn;
            while (in.next(f, v, sp, sn)) {
                if (f == 1 && sp) copy_str(npid, sizeof npid, sp, sn);
                else if (f == 2 && sp) dec_addr(sp, sn, ip, port);
            }
            if (!npid_ok(npid) || !port) return;
            std::lock_guard<std::mutex> l(pm);
            Peer &pr = peers[npid];
            pr.npid = npid;
            pr.addr.sin_family = AF_INET;
            std::memcpy(&pr.addr.sin_addr, ip, 4);
            pr.addr.sin_port = htons(port);
            pr.info_left = 10;
            pr.next_info = 0;
            if (!pr.last_rx) pr.last_rx = now_us();
            return;
        }
        case N_FRIEND_QUERY: {   // npid: a friend request to us
            Raw r{b, n};
            const std::string who = r.str();
            if (r.bad || who.empty()) return;
            {
                std::lock_guard<std::mutex> l(m);
                if (std::find(requests_in.begin(), requests_in.end(), who) == requests_in.end()) requests_in.push_back(who);
            }
            friend_event(who, U2O_FRIEND_REQUEST);
            return;
        }
        case N_FRIEND_NEW: {   // u8 online, npid
            Raw r{b, n};
            const bool on = r.u8() != 0;
            const std::string who = r.str();
            if (r.bad || who.empty()) return;
            {
                std::lock_guard<std::mutex> l(m);
                U2oFriend &f = friends[who];
                std::snprintf(f.npid, sizeof f.npid, "%s", who.c_str());
                f.online = on;
                drop_request(who);
            }
            friend_event(who, U2O_FRIEND_ADDED);
            return;
        }
        case N_FRIEND_LOST: {   // npid
            Raw r{b, n};
            const std::string who = r.str();
            if (r.bad) return;
            {
                std::lock_guard<std::mutex> l(m);
                friends.erase(who);
                drop_request(who);
            }
            friend_event(who, U2O_FRIEND_REMOVED);
            return;
        }
        case N_FRIEND_STATUS: {   // u8 online, u64 timestamp, npid
            Raw r{b, n};
            const bool on = r.u8() != 0;
            r.take(8);
            const std::string who = r.str();
            if (r.bad) return;
            {
                std::lock_guard<std::mutex> l(m);
                auto it = friends.find(who);
                if (it == friends.end()) return;
                it->second.online = on;
                if (!on) {   // signed out: no presence any more
                    it->second.same_game = 0;
                    it->second.title[0] = it->second.status[0] = it->second.comment[0] = 0;
                    it->second.data_len = 0;
                }
            }
            friend_event(who, on ? U2O_FRIEND_ONLINE : U2O_FRIEND_OFFLINE);
            return;
        }
        case N_FRIEND_PRESENCE: {   // npid, presence
            Raw r{b, n};
            const std::string who = r.str();
            U2oFriend f{};
            read_presence(r, f);
            if (r.bad) return;
            {
                std::lock_guard<std::mutex> l(m);
                auto it = friends.find(who);
                if (it == friends.end()) return;
                f.online = 1;
                std::snprintf(f.npid, sizeof f.npid, "%s", who.c_str());
                it->second = f;
            }
            friend_event(who, U2O_FRIEND_PRESENCE);
            return;
        }
        case N_MESSAGE: {   // sender npid, u32 len + MessageDetails
            Raw r{b, n};
            const std::string who = r.str();
            const uint32_t len = r.u32();
            const uint8_t *mp = r.take(len);
            if (r.bad || !mp) return;
            U2oMessage msg{};
            std::snprintf(msg.npid, sizeof msg.npid, "%s", who.c_str());
            PbIn in(mp, len);
            uint32_t f; uint64_t v; const uint8_t *sp; size_t sn;
            bool ours = true;
            while (in.next(f, v, sp, sn)) {
                if (f == 1 && sp) ours = sn >= 9 && com_id.size() >= 9 && std::memcmp(sp, com_id.data(), 9) == 0;
                else if (f == 2) msg.msg_id = v;
                else if (f == 3 && sp) msg.main_type = uint16_t(wrapped(sp, sn));
                else if (f == 4 && sp) msg.sub_type = uint16_t(wrapped(sp, sn));
                else if (f == 5) msg.features = uint32_t(v);
                else if (f == 6 && sp) copy_str(msg.subject, sizeof msg.subject, sp, sn);
                else if (f == 7 && sp) copy_str(msg.body, sizeof msg.body, sp, sn);
                else if (f == 8 && sp) {
                    msg.data_len = uint32_t(std::min<size_t>(sn, U2O_MAX_BLOB + sizeof msg.data));
                    std::memcpy(msg.data, sp, std::min(sn, sizeof msg.data));
                    if (sn > sizeof msg.data) ev.blob.assign(sp, sp + msg.data_len);
                }
            }
            if (!ours) return;   // another game's message
            ev.e.kind = U2O_EV_MESSAGE;
            std::snprintf(ev.e.npid, sizeof ev.e.npid, "%s", who.c_str());
            ev.msgs.push_back(msg);
            break;
        }
        default:
            return;   // the rest: not for the game
        }
        push(std::move(ev));
    }

    // ---- UDP ----
    void udp_open() {
        const SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (s == INVALID_SOCKET) return;
        BOOL excl = TRUE;
        setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&excl, sizeof excl);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_ANY);
        a.sin_port = htons(NP_PORT);
        if (bind(s, reinterpret_cast<sockaddr *>(&a), sizeof a) != 0) {
            a.sin_port = 0;   // 3658 taken (RPCS3 on this PC?): any port; players behind the same router then need IPv4 public paths
            if (bind(s, reinterpret_cast<sockaddr *>(&a), sizeof a) != 0) { closesocket(s); return; }
        }
        u_long nb = 1;
        ioctlsocket(s, FIONBIO, &nb);
        DWORD no_reset = FALSE, ret = 0;   // ICMP port unreachable must not break recvfrom
        WSAIoctl(s, _WSAIOW(IOC_VENDOR, 12), &no_reset, sizeof no_reset, nullptr, 0, &ret, nullptr, nullptr);
        {
            std::lock_guard<std::mutex> l(pm);   // the game's thread sends on it
            udp = s;
        }
        // the RPCN host's UDP address server (same host as RPCN; UNCHARTED_U2MP_RPCN_HOST overrides for tests)
        const char *host = std::getenv("UNCHARTED_U2MP_RPCN_HOST");
        addrinfo hints{}, *res = nullptr;
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_DGRAM;
        if (getaddrinfo(host && *host ? host : OFFICIAL_RPCN_HOST, "3657", &hints, &res) == 0 && res) {
            std::memcpy(&rpcn_udp, res->ai_addr, sizeof rpcn_udp);
            rpcn_udp_ok = true;
            freeaddrinfo(res);
            SOCKET probe = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);   // the LAN address that routes to it
            if (probe != INVALID_SOCKET) {
                sockaddr_in l{};
                int ll = sizeof l;
                if (connect(probe, reinterpret_cast<sockaddr *>(&rpcn_udp), sizeof rpcn_udp) == 0 &&
                    getsockname(probe, reinterpret_cast<sockaddr *>(&l), &ll) == 0)
                    std::memcpy(local_ip, &l.sin_addr, 4);
                closesocket(probe);
            }
        }
    }

    void rpcn_ping() {
        if (udp == INVALID_SOCKET || !rpcn_udp_ok) return;
        uint8_t b[13];
        b[0] = 1;
        std::memcpy(b + 1, &user_id, 8);
        std::memcpy(b + 9, local_ip, 4);
        sendto(udp, reinterpret_cast<const char *>(b), sizeof b, 0, reinterpret_cast<sockaddr *>(&rpcn_udp), sizeof rpcn_udp);
        next_rpcn_ping = now_us() + (pong_seen ? 5000000 : 500000);
    }

    void send_sig(Peer &p, uint32_t cmd, uint64_t ts_receiver, uint64_t ts_sender = 0) {
        uint8_t b[3 + 72] = {0, 0, 1};
        uint8_t *s = b + 3;
        std::memcpy(s, "SIGN", 4);
        const uint32_t ver = 3;
        std::memcpy(s + 4, &ver, 4);
        const uint64_t ts = ts_sender ? ts_sender : now_us();
        std::memcpy(s + 8, &ts, 8);
        std::memcpy(s + 16, &ts_receiver, 8);
        std::memcpy(s + 24, &cmd, 4);
        std::memcpy(s + 28, &p.addr.sin_addr, 4);
        const uint16_t port = ntohs(p.addr.sin_port);
        std::memcpy(s + 32, &port, 2);
        const size_t nl = std::min<size_t>(my_npid.size(), 16);
        std::memcpy(s + 34, my_npid.data(), nl);
        sendto(udp, reinterpret_cast<const char *>(b), sizeof b, 0, reinterpret_cast<sockaddr *>(&p.addr), sizeof p.addr);
    }

    void report(Peer &p) {
        if (p.reported == p.state) return;
        p.reported = p.state;
        Event ev;
        ev.e.kind = U2O_EV_PEER_STATE;
        ev.e.state = uint32_t(p.state);
        ev.e.rtt_us = p.rtt;
        std::snprintf(ev.e.npid, sizeof ev.e.npid, "%s", p.npid.c_str());
        std::memcpy(ev.e.ip, &p.addr.sin_addr, 4);
        ev.e.port = ntohs(p.addr.sin_port);
        push(std::move(ev));
    }

    void udp_read() {
        uint8_t b[2048];
        for (;;) {
            sockaddr_in from{};
            int fl = sizeof from;
            const int n = recvfrom(udp, reinterpret_cast<char *>(b), sizeof b, 0, reinterpret_cast<sockaddr *>(&from), &fl);
            if (n <= 0) return;
            if (n < 3) continue;
            uint16_t vport;
            std::memcpy(&vport, b, 2);
            if (vport == 0) {
                if (b[2] == 0 && n == 9) {   // RPCN pong: our public address
                    pong_seen = true;
                    const uint16_t port = uint16_t(b[7] << 8 | b[8]);
                    if (std::memcmp(public_ip, b + 3, 4) != 0 || public_port != port) {
                        std::memcpy(public_ip, b + 3, 4);
                        public_port = port;
                        Event ev;
                        ev.e.kind = U2O_EV_PUBLIC_ADDRESS;
                        std::memcpy(ev.e.ip, public_ip, 4);
                        ev.e.port = port;
                        push(std::move(ev));
                    }
                } else if (b[2] == 1 && n == 3 + 72) {
                    signaling(b + 3, from);
                }
                continue;
            }
            if (n < 6) continue;
            uint16_t flags;
            std::memcpy(&flags, b + 4, 2);
            if (flags != 1) continue;   // only datagram P2P (no RPCS3 stream sockets)
            std::lock_guard<std::mutex> l(pm);
            const char *who = nullptr;
            // Game datagrams do not keep a link alive (RPCS3's rule, SPEC-link 3.2): only signaling resets the 60-s
            // timer, so both sides see a link die at the same time.
            for (auto &kv : peers)
                if (kv.second.addr.sin_addr.s_addr == from.sin_addr.s_addr && kv.second.addr.sin_port == from.sin_port) {
                    who = kv.first.c_str();
                    break;
                }
            if (!who) continue;
            if (inbox.size() > 4096) inbox.pop_front();
            inbox.push_back(Datagram{vport, who, std::vector<uint8_t>(b + 6, b + n)});
        }
    }

    void signaling(const uint8_t *s, const sockaddr_in &from) {
        if (std::memcmp(s, "SIGN", 4) != 0) return;
        uint32_t ver, cmd;
        uint64_t ts_s, ts_r;
        std::memcpy(&ver, s + 4, 4);
        std::memcpy(&ts_s, s + 8, 8);
        std::memcpy(&ts_r, s + 16, 8);
        std::memcpy(&cmd, s + 24, 4);
        if (ver != 3) return;
        char npid[17];
        std::memcpy(npid, s + 34, 16);
        npid[16] = 0;
        if (s[50] != 0 || !npid_ok(npid)) return;
        std::lock_guard<std::mutex> l(pm);
        auto it = peers.find(npid);
        if (it == peers.end()) {
            if (cmd != S_CONNECT && cmd != S_INFO && cmd != S_FINISHED) return;
            it = peers.emplace(npid, Peer{}).first;
            it->second.npid = npid;
        }
        Peer &p = it->second;
        p.addr = from;
        const uint64_t t = now_us();
        p.last_rx = t;
        switch (cmd) {
        case S_CONNECT:
            p.ack_ts = ts_s;
            send_sig(p, S_CONNECT_ACK, t, ts_s);
            if (p.state == U2O_PEER_INACTIVE || p.state == U2O_PEER_DEAD) p.state = U2O_PEER_PENDING;
            p.acking = true;
            p.next_ack = t + 200000;
            break;
        case S_CONNECT_ACK:
            // RPCS3's rule (SPEC-link 3.1): a link is active once OUR CONNECT is answered, not before.
            if (ts_s && t > ts_s) p.rtt = uint32_t(t - ts_s);
            send_sig(p, S_CONFIRM, ts_r);
            if (!p.we_connect) break;   // an answer to no CONNECT of ours
            if (p.state != U2O_PEER_ACTIVE) p.next_ping = t + 10000000;
            p.state = U2O_PEER_ACTIVE;
            break;
        case S_CONFIRM:
            // the peer took our CONNECT_ACK ("peer activated"): our CONNECT_ACK stops; our own link still waits for
            // the answer to our CONNECT
            if (ts_r && t > ts_r) p.rtt = uint32_t(t - ts_r);
            p.acking = false;
            p.peer_activated = true;
            break;
        case S_PING:
            send_sig(p, S_PONG, t, ts_s);
            break;
        case S_PONG:
            if (ts_s && t > ts_s) p.rtt = uint32_t(t - ts_s);
            p.next_ping = t + 10000000;
            break;
        case S_FINISHED:
            send_sig(p, S_FINISHED_ACK, t);
            p.state = U2O_PEER_INACTIVE;
            break;
        case S_FINISHED_ACK:
            p.state = U2O_PEER_INACTIVE;
            break;
        default:
            break;   // INFO: the address update above is all
        }
        report(p);
    }

    void udp_tick() {
        if (udp == INVALID_SOCKET) return;
        const uint64_t t = now_us();
        if (rpcn_udp_ok && t >= next_rpcn_ping) rpcn_ping();
        std::lock_guard<std::mutex> l(pm);
        for (auto &kv : peers) {
            Peer &p = kv.second;
            if (!p.addr.sin_port) continue;
            if (p.state == U2O_PEER_PENDING && p.we_connect && t >= p.next_connect) {
                send_sig(p, S_CONNECT, 0);
                p.next_connect = t + 200000;
            } else if (p.state == U2O_PEER_DEAD && p.we_connect && t >= p.next_connect) {
                send_sig(p, S_CONNECT, 0);   // a link that timed out is tried again (it may come back)
                p.next_connect = t + 5000000;
            }
            if (p.acking && t >= p.next_ack) {
                send_sig(p, S_CONNECT_ACK, t, p.ack_ts);
                p.next_ack = t + 200000;
            }
            if (p.info_left > 0 && t >= p.next_info) {
                send_sig(p, S_INFO, 0);
                --p.info_left;
                p.next_info = t + 200000;
            }
            if (p.state == U2O_PEER_ACTIVE && t >= p.next_ping) {
                send_sig(p, S_PING, 0);
                p.next_ping = t + 500000;   // until the PONG moves it to 10 s
            }
            if ((p.state == U2O_PEER_ACTIVE || p.state == U2O_PEER_PENDING) && p.last_rx && t - p.last_rx > 60000000) {
                p.state = U2O_PEER_DEAD;
                p.acking = false;
            }
            report(p);
        }
    }

    void cleanup(std::string &key) {
        if (!key.empty()) SecureZeroMemory(&key[0], key.size());
        if (sock != INVALID_SOCKET) {
            // FIN after our last requests (ResetState / Terminate), then read what is still coming for a moment:
            // closing with unread data would reset the connection and could drop those requests.
            shutdown(sock, SD_SEND);
            const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
            char sink[4096];
            while (std::chrono::steady_clock::now() < end) {
                fd_set r;
                FD_ZERO(&r);
                FD_SET(sock, &r);
                timeval tv{0, 50000};
                if (select(0, &r, nullptr, nullptr, &tv) > 0 && recv(sock, sink, sizeof sink, 0) <= 0) break;
            }
            closesocket(sock);
            sock = INVALID_SOCKET;
        }
        if (udp != INVALID_SOCKET) { closesocket(udp); udp = INVALID_SOCKET; }
        WSACleanup();
    }
};

Link g_link;
std::mutex g_api;

}  // namespace

U2O_API int u2o_abi(void) { return U2O_ABI; }

U2O_API int u2o_open(const char *relay, const char *com_id) {
    try {
        if (!relay || !com_id || std::strlen(com_id) != 12) return 0;
        for (int i = 0; i < 9; ++i)
            if (!(std::isupper(uint8_t(com_id[i])) || std::isdigit(uint8_t(com_id[i])))) return 0;
        if (com_id[9] != '_' || !std::isdigit(uint8_t(com_id[10])) || !std::isdigit(uint8_t(com_id[11]))) return 0;
        const char *colon = std::strchr(relay, ':');
        if (!colon || std::strlen(colon + 1) != 32) return 0;
        const long port = std::strtol(relay, nullptr, 10);
        if (port <= 0 || port > 65535) return 0;
        std::lock_guard<std::mutex> l(g_api);
        if (g_link.state == U2O_CONNECTING || g_link.state == U2O_READY) return 1;
        g_link.finish();
        g_link.com_id.assign(com_id, 12);
        const char *npid = std::getenv("UNCHARTED_U2MP_NPID");
        g_link.my_npid = npid && npid_ok(npid) ? npid : "";
        wchar_t recent[MAX_PATH];   // the launcher's recent players file (online_section.cpp's hand-off)
        const DWORD rn = GetEnvironmentVariableW(L"UNCHARTED_U2MP_RECENT", recent, MAX_PATH);
        g_link.recent_path = rn > 0 && rn < MAX_PATH ? std::wstring(recent, rn) : std::wstring();
        g_link.start(uint16_t(port), std::string(colon + 1, 32));
        return 1;
    } catch (...) {
        return 0;
    }
}

U2O_API int u2o_state(char *text, int cap) {
    std::lock_guard<std::mutex> l(g_link.m);
    if (text && cap > 0) std::snprintf(text, size_t(cap), "%s", g_link.text.c_str());
    return g_link.state;
}

U2O_API int u2o_poll(U2oEvent *e) {
    if (!e) return 0;
    std::lock_guard<std::mutex> l(g_link.m);
    if (g_link.events.empty()) return 0;
    g_link.current = std::move(g_link.events.front());
    g_link.events.pop_front();
    g_link.current.fix();
    *e = g_link.current.e;
    return 1;
}

U2O_API void u2o_close(void) {
    try {
        std::lock_guard<std::mutex> l(g_api);
        g_link.finish();
    } catch (...) {
    }
}

U2O_API uint64_t u2o_find_world(void) {
    try {
        std::vector<uint8_t> body(g_link.com_id.begin(), g_link.com_id.end());
        return g_link.queue(C_GET_SERVER_LIST, std::move(body));
    } catch (...) {
        return 0;
    }
}

U2O_API uint64_t u2o_create_room(uint32_t world, const U2oCreate *c) {
    try {
        if (!c || !g_link.world_known(world) || c->max_slot < 1 || c->max_slot > U2O_MAX_MEMBERS) return 0;
        if (c->member_bin_len > 128 || (c->member_bin_len && !c->member_bin) || c->signaling > 2) return 0;
        PbOut pb;
        pb.u(1, world);
        pb.u(3, c->max_slot);
        pb.u(4, c->flag_attr & ~0x20000000u);
        for (uint32_t i = 0; i < c->attr_count; ++i) {
            const U2oAttr &a = c->attrs[i];
            if (a.id >= 0x4c && a.id <= 0x53) continue;   // ints below, in field order
            if (a.len && !a.data) return 0;
        }
        for (uint32_t i = 0; i < c->attr_count; ++i)
            if ((c->attrs[i].id == 0x57 || c->attrs[i].id == 0x58)) { if (c->attrs[i].len > 256) return 0; attr_into(pb, 5, c->attrs[i], false); }
        for (uint32_t i = 0; i < c->attr_count; ++i)
            if (c->attrs[i].id >= 0x4c && c->attrs[i].id <= 0x53) attr_into(pb, 6, c->attrs[i], true);
        for (uint32_t i = 0; i < c->attr_count; ++i)
            if (c->attrs[i].id == 0x54) { if (c->attrs[i].len > 64) return 0; attr_into(pb, 7, c->attrs[i], false); }
        for (uint32_t i = 0; i < c->attr_count; ++i)
            if (c->attrs[i].id == 0x55 || c->attrs[i].id == 0x56) { if (c->attrs[i].len > 256) return 0; attr_into(pb, 8, c->attrs[i], false); }
        for (uint32_t i = 0; i < c->attr_count; ++i) {
            const uint16_t id = c->attrs[i].id;
            if (id < 0x4c || id > 0x58) return 0;   // unknown id: refused here, not by the server
        }
        if (c->member_bin_len) {
            U2oAttr mb{0x59, uint16_t(c->member_bin_len), 0, c->member_bin};
            attr_into(pb, 15, mb, false);
        }
        pb.wrap(16, c->team);
        if (c->signaling) {
            PbOut opt;
            opt.wrap(1, c->signaling);
            opt.wrap(2, 0);
            opt.wrap(3, 0);
            pb.msg(17, opt);
        }
        return g_link.queue(C_CREATE_ROOM, g_link.shape_a(pb));
    } catch (...) {
        return 0;
    }
}

U2O_API uint64_t u2o_join_room(uint64_t room_id, const uint8_t *member_bin, uint32_t member_bin_len, uint8_t team) {
    try {
        if (!room_id || member_bin_len > 128 || (member_bin_len && !member_bin)) return 0;
        PbOut pb;
        pb.u(1, room_id);
        if (member_bin_len) {
            U2oAttr mb{0x59, uint16_t(member_bin_len), 0, member_bin};
            attr_into(pb, 4, mb, false);
        }
        PbOut opt;   // PresenceOptionData {1 data (16 bytes), 2 len}, as RPCS3 sends it
        const uint8_t zero[16] = {};
        opt.bytes(1, zero, 16);
        opt.u(2, 0);
        pb.msg(5, opt);
        pb.wrap(6, team);
        return g_link.queue(C_JOIN_ROOM, g_link.shape_a(pb), room_id);
    } catch (...) {
        return 0;
    }
}

U2O_API uint64_t u2o_leave_room(uint64_t room_id) {
    try {
        if (!room_id) return 0;
        PbOut pb;
        pb.u(1, room_id);
        return g_link.queue(C_LEAVE_ROOM, g_link.shape_a(pb), room_id);
    } catch (...) {
        return 0;
    }
}

U2O_API uint64_t u2o_search_rooms(uint32_t world, const U2oSearch *s) {
    try {
        if (!s || !g_link.world_known(world) || s->int_count > 8 || s->bin_op > 2 || s->bin_len > 64) return 0;
        if (s->bin_op && s->bin_len && !s->bin_data) return 0;
        PbOut pb;
        pb.u(1, 3);   // owner NpId + online name
        pb.u(2, world);
        pb.u(4, s->start ? s->start : 1);
        pb.u(5, (s->max >= 1 && s->max <= 20) ? s->max : 20);
        pb.u(6, s->flag_filter);
        pb.u(7, s->flag_attr);
        for (uint32_t i = 0; i < s->int_count; ++i) {
            const U2oIntFilter &f = s->ints[i];
            if (f.op < 1 || f.op > 6 || f.id < 0x4c || f.id > 0x53) return 0;
            PbOut flt, attr;
            flt.wrap(1, f.op);
            attr.wrap(1, f.id);
            attr.u(2, f.num);
            flt.msg(2, attr);
            pb.msg(8, flt);
        }
        if (s->bin_op) {
            PbOut flt, attr;
            flt.wrap(1, s->bin_op);
            attr.wrap(1, 0x54);
            attr.bytes(2, s->bin_data, s->bin_len);
            flt.msg(2, attr);
            pb.msg(9, flt);
        }
        static const uint16_t wanted[] = {0x4c, 0x4d, 0x4e, 0x4f, 0x50, 0x51, 0x52, 0x53, 0x54, 0x55, 0x56};
        for (uint16_t id : wanted) pb.wrap(10, id);
        return g_link.queue(C_SEARCH_ROOM, g_link.shape_a(pb));
    } catch (...) {
        return 0;
    }
}

U2O_API uint64_t u2o_set_room_external(uint64_t room_id, const U2oAttr *attrs, uint32_t count) {
    try {
        if (!room_id || (count && !attrs)) return 0;
        PbOut pb;
        pb.u(1, room_id);
        for (uint32_t i = 0; i < count; ++i) {
            const U2oAttr &a = attrs[i];
            if (a.id >= 0x4c && a.id <= 0x53) attr_into(pb, 2, a, true);
            else if (a.id == 0x54 && a.len <= 64 && (a.data || !a.len)) attr_into(pb, 3, a, false);
            else if ((a.id == 0x55 || a.id == 0x56) && a.len <= 256 && (a.data || !a.len)) attr_into(pb, 4, a, false);
            else return 0;
        }
        return g_link.queue(C_SET_ROOM_EXT, g_link.shape_a(pb), room_id);
    } catch (...) {
        return 0;
    }
}

U2O_API uint64_t u2o_set_room_internal(uint64_t room_id, uint32_t flag_filter, uint32_t flag_attr, const U2oAttr *attrs,
                                       uint32_t count) {
    try {
        if (!room_id || (count && !attrs)) return 0;
        PbOut pb;
        pb.u(1, room_id);
        pb.u(2, flag_filter);
        pb.u(3, flag_attr);
        for (uint32_t i = 0; i < count; ++i) {
            const U2oAttr &a = attrs[i];
            if ((a.id != 0x57 && a.id != 0x58) || a.len > 256 || (a.len && !a.data)) return 0;
            attr_into(pb, 4, a, false);
        }
        return g_link.queue(C_SET_ROOM_INT, g_link.shape_a(pb), room_id);
    } catch (...) {
        return 0;
    }
}

U2O_API uint64_t u2o_set_member_internal(uint64_t room_id, uint16_t member_id, uint8_t team, const uint8_t *bin,
                                         uint32_t len) {
    try {
        if (!room_id || !len || len > 128 || !bin) return 0;   // RPCN wants exactly one bin attr
        PbOut pb;
        pb.u(1, room_id);
        pb.wrap(2, member_id);
        pb.wrap(3, team);
        U2oAttr mb{0x59, uint16_t(len), 0, bin};
        attr_into(pb, 4, mb, false);
        return g_link.queue(C_SET_MEMBER_INT, g_link.shape_a(pb), room_id);
    } catch (...) {
        return 0;
    }
}

U2O_API uint64_t u2o_members_external(uint64_t room_id) {
    try {
        if (!room_id) return 0;
        std::vector<uint8_t> body(g_link.com_id.begin(), g_link.com_id.end());
        for (int i = 0; i < 8; ++i) body.push_back(uint8_t(room_id >> (8 * i)));
        return g_link.queue(C_MEMBERS_EXT, std::move(body), room_id);
    } catch (...) {
        return 0;
    }
}

U2O_API uint64_t u2o_peer_address(const char *npid) {
    try {
        if (!npid_ok(npid)) return 0;
        std::vector<uint8_t> body(npid, npid + std::strlen(npid));
        body.push_back(0);
        return g_link.queue(C_SIGNALING_INFOS, std::move(body), 0, npid);
    } catch (...) {
        return 0;
    }
}

U2O_API int u2o_peer_connect(const char *npid, const uint8_t ip[4], uint16_t port) {
    try { return npid ? g_link.peer_connect(npid, ip, port) : 0; } catch (...) { return 0; }
}

U2O_API void u2o_peer_disconnect(const char *npid) {
    try { if (npid) g_link.peer_disconnect(npid); } catch (...) {}
}

U2O_API int u2o_peer_state(const char *npid, uint32_t *rtt_us) {
    try { return npid ? g_link.peer_state(npid, rtt_us) : U2O_PEER_INACTIVE; } catch (...) { return U2O_PEER_INACTIVE; }
}

U2O_API int u2o_send(const char *npid, uint16_t dst_vport, uint16_t src_vport, const uint8_t *data, uint32_t len) {
    try { return npid && (data || !len) ? g_link.send_game(npid, dst_vport, src_vport, data, len) : 0; } catch (...) { return 0; }
}

U2O_API int u2o_recv(uint16_t vport, uint8_t *data, uint32_t cap, char npid[20]) {
    try { return data ? g_link.recv_game(vport, data, cap, npid) : 0; } catch (...) { return 0; }
}

// ---- ABI 2: identity, friends, presence, messages ----
U2O_API int u2o_identity(char npid[20], char name[52]) {
    try {
        std::lock_guard<std::mutex> l(g_link.m);
        if (npid) std::snprintf(npid, 20, "%s", g_link.my_npid.c_str());
        if (name) std::snprintf(name, 52, "%s", g_link.my_name.c_str());
        return g_link.state == U2O_READY && !g_link.my_name.empty();
    } catch (...) {
        return 0;
    }
}

U2O_API int u2o_friends(U2oFriend *out, int cap) {
    try { return g_link.friend_list(out, out ? cap : 0); } catch (...) { return 0; }
}

namespace {
bool text_ok(const char *s, size_t max) { return !s || std::strlen(s) < max; }
}

U2O_API uint64_t u2o_set_presence(const char *title, const char *status, const char *comment, const uint8_t *data,
                                  uint32_t len) {
    try {
        // RPCN keeps title < 128, status < 192, comment < 64, data <= 128 bytes (it would cut them).
        if (!text_ok(title, 128) || !text_ok(status, 192) || !text_ok(comment, 64) || len > 128 || (len && !data)) return 0;
        PbOut pb;
        if (title) pb.str(1, title);
        if (status) pb.str(2, status);
        if (comment) pb.str(3, comment);
        if (len) pb.bytes(4, data, len);
        return g_link.queue(C_SET_PRESENCE, g_link.shape_a(pb));
    } catch (...) {
        return 0;
    }
}

U2O_API uint64_t u2o_send_message(const char *const *npids, uint32_t count, const U2oMessage *msg) {
    try {
        // Body: u32 length + SendMessageRequest {1 MessageDetails (bytes), 2 repeated npid}; no com id.
        // A malformed body would close the launcher's session, so everything is checked here.
        if (!npids || !msg || !count || count > 16 || msg->data_len > sizeof msg->data) return 0;
        if (msg->blob_len > U2O_MAX_BLOB || (msg->blob_len && !msg->blob)) return 0;
        if (strnlen(msg->subject, sizeof msg->subject) >= sizeof msg->subject ||
            strnlen(msg->body, sizeof msg->body) >= sizeof msg->body)
            return 0;
        PbOut details;
        details.str(1, g_link.com_id);
        details.u(2, msg->msg_id);
        details.wrap(3, msg->main_type);
        details.wrap(4, msg->sub_type);
        details.u(5, msg->features);
        details.str(6, msg->subject);
        details.str(7, msg->body);
        if (msg->blob_len) {   // data[0..data_len) then the large part, one attachment
            std::vector<uint8_t> all(msg->data, msg->data + msg->data_len);
            all.insert(all.end(), msg->blob, msg->blob + msg->blob_len);
            details.bytes(8, all.data(), all.size());
        } else if (msg->data_len) {
            details.bytes(8, msg->data, msg->data_len);
        }
        PbOut req;
        req.bytes(1, details.b.data(), details.b.size());
        for (uint32_t i = 0; i < count; ++i) {
            if (!npids[i] || !npid_ok(npids[i])) return 0;
            req.str(2, npids[i]);
        }
        std::vector<uint8_t> body(4);
        const uint32_t n = uint32_t(req.b.size());
        std::memcpy(body.data(), &n, 4);
        body.insert(body.end(), req.b.begin(), req.b.end());
        return g_link.queue(C_SEND_MESSAGE, std::move(body));
    } catch (...) {
        return 0;
    }
}

// The owner succession of a room we own (SetRoomDataInternal field 7, ownerPrivilegeRank): when the owner leaves,
// RPCN hands the room to the first of these member ids still present. Result: U2O_EV_DONE.
U2O_API uint64_t u2o_set_owner_rank(uint64_t room_id, const uint16_t *member_ids, uint32_t count) {
    try {
        if (!room_id || !member_ids || !count || count > U2O_MAX_MEMBERS) return 0;
        PbOut pb;
        pb.u(1, room_id);
        for (uint32_t i = 0; i < count; ++i) {
            if (!member_ids[i]) return 0;
            pb.wrap(7, member_ids[i]);
        }
        return g_link.queue(C_SET_ROOM_INT, g_link.shape_a(pb), room_id);
    } catch (...) {
        return 0;
    }
}

// ---- friend requests (RPCN AddFriend 8 / RemoveFriend 9: the npid as a C string) ----
// in = 1: requests other players sent us; 0: ours still waiting. Names NUL-separated in out (cap bytes).
U2O_API int u2o_friend_requests(int in, char *out, int cap) {
    try { return g_link.request_list(in != 0, out, cap); } catch (...) { return 0; }
}

// AddFriend: accepts a request to us, or sends one. RemoveFriend: declines / cancels a request, or ends a
// friendship. Results: U2O_EV_DONE (error 27 blocked, 28 already friends, 26 no such player); the friend list
// follows with U2O_EV_FRIEND.
U2O_API uint64_t u2o_add_friend(const char *npid) {
    try {
        if (!npid_ok(npid)) return 0;
        std::vector<uint8_t> body(npid, npid + std::strlen(npid));
        body.push_back(0);
        {
            std::lock_guard<std::mutex> l(g_link.m);
            auto &in = g_link.requests_in;
            auto &out = g_link.requests_out;
            if (std::find(in.begin(), in.end(), npid) == in.end() && std::find(out.begin(), out.end(), npid) == out.end())
                out.push_back(npid);
        }
        return g_link.queue(C_ADD_FRIEND, std::move(body), 0, npid);
    } catch (...) {
        return 0;
    }
}

U2O_API uint64_t u2o_remove_friend(const char *npid) {
    try {
        if (!npid_ok(npid)) return 0;
        std::vector<uint8_t> body(npid, npid + std::strlen(npid));
        body.push_back(0);
        {
            std::lock_guard<std::mutex> l(g_link.m);
            g_link.drop_request(npid);
        }
        return g_link.queue(C_REMOVE_FRIEND, std::move(body));
    } catch (...) {
        return 0;
    }
}

// ---- score boards (RecordScore 31, GetScoreRange 34, GetScoreFriends 35, GetScoreNpid 36: shape A) ----
U2O_API uint64_t u2o_record_score(uint32_t board, int64_t score, const char *comment, const uint8_t *info, uint32_t info_len) {
    try {
        if (info_len > 64 || (info_len && !info) || (comment && std::strlen(comment) > 63)) return 0;
        PbOut pb;
        pb.u(1, board);
        pb.u(3, uint64_t(score));
        if (comment) pb.str(4, comment);
        if (info_len) pb.bytes(5, info, info_len);
        return g_link.queue(C_RECORD_SCORE, g_link.shape_a(pb));
    } catch (...) {
        return 0;
    }
}

U2O_API uint64_t u2o_get_scores(uint32_t board, int mode, uint32_t start, uint32_t count) {
    try {
        if (count == 0 || count > 100) return 0;
        PbOut pb;
        pb.u(1, board);
        if (mode == 0) {
            pb.u(2, start ? start : 1);
            pb.u(3, count);
            pb.u(4, 1);   // with comments
            pb.u(5, 1);   // with game info
            return g_link.queue(C_SCORE_RANGE, g_link.shape_a(pb));
        }
        if (mode == 1) {
            pb.u(2, 1);   // include ourselves
            pb.u(3, count);
            pb.u(4, 1);
            pb.u(5, 1);
            return g_link.queue(C_SCORE_FRIENDS, g_link.shape_a(pb));
        }
        if (mode == 2) {
            std::string me;
            {
                std::lock_guard<std::mutex> l(g_link.m);
                me = g_link.my_npid;
            }
            if (!npid_ok(me.c_str())) return 0;
            PbOut id;
            id.str(1, me);
            pb.msg(2, id);
            pb.u(3, 1);
            pb.u(4, 1);
            return g_link.queue(C_SCORE_NPID, g_link.shape_a(pb));
        }
        return 0;
    } catch (...) {
        return 0;
    }
}
