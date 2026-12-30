// rpcn.h - the RPCN client of the PS3 network layer: one background thread holds the TLS session to the RPCN server
// (np.rpcs3.net:31313 by default), logs in with the account from rpcn.cfg, keeps the session alive, reconnects with a
// back-off, matches replies to requests by packet id and hands notifications to the NP modules.
//
// Wire format (RPCN protocol 34, little-endian; our notes: online-source/RPCN-MATCHING2.md, our PC client
// u3_online.cpp / u2_online.cpp): every packet starts with a 15-byte header {u8 type (0 request, 1 reply,
// 2 notification, 3 server info), u16 command, u32 size including the header, u64 id}. The server speaks first
// (ServerInfo: u32 protocol). Replies start with an u8 error. Structured bodies are proto3 messages.
#pragma once
#include "rt.h"

namespace rpcn {

enum State : int { OFF = 0, CONNECTING = 1, ONLINE = 2, FAILED = 3 };   // FAILED: login refused for good
enum : uint8_t { T_REQUEST = 0, T_REPLY = 1, T_NOTIFY = 2, T_SERVER_INFO = 3 };
enum : uint16_t {
    C_LOGIN = 0, C_TERMINATE = 1, C_ADD_FRIEND = 8, C_SIGNALING_INFOS = 27, C_REQUEST_TICKET = 28,
    C_SEND_MESSAGE = 29, C_NETWORK_TIME = 37, C_SET_PRESENCE = 51,
    // title user storage (np_tus.cpp)
    C_TUS_SET_DATA = 45, C_TUS_GET_DATA = 46,
    // Matching2 (np_matching2.cpp; bodies in RPCN-MATCHING2.md section 2)
    C_GET_SERVER_LIST = 12, C_GET_WORLD_LIST = 13, C_CREATE_ROOM = 14, C_JOIN_ROOM = 15, C_LEAVE_ROOM = 16,
    C_SEARCH_ROOM = 17, C_SET_ROOM_DATA_EXTERNAL = 19, C_GET_ROOM_DATA_INTERNAL = 20, C_SET_ROOM_DATA_INTERNAL = 21,
    C_SET_ROOM_MEMBER_DATA_INTERNAL = 23, C_PING_ROOM_OWNER = 25, C_SEND_ROOM_MESSAGE = 26,
    C_GET_ROOM_MEMBER_DATA_EXTERNAL_LIST = 62,
};
enum : uint16_t {
    N_USER_JOINED_ROOM = 0, N_USER_LEFT_ROOM = 1, N_ROOM_DESTROYED = 2, N_UPDATED_ROOM_DATA_INTERNAL = 3,
    N_UPDATED_ROOM_MEMBER_DATA_INTERNAL = 4, N_FRIEND_QUERY = 5, N_FRIEND_NEW = 6, N_FRIEND_LOST = 7,
    N_FRIEND_STATUS = 8, N_ROOM_MESSAGE = 9, N_MESSAGE = 10, N_FRIEND_PRESENCE = 11, N_SIGNALING_HELPER = 12,
};
enum : uint32_t { HEADER = 15, PROTOCOL = 34, UDP_PORT = 3657 };
// SceNpBasic message main types as RPCS3 / RPCN carry them
enum : uint16_t { MSG_DATA_ATTACHMENT = 0, MSG_GENERAL = 1, MSG_ADD_FRIEND = 2, MSG_INVITE = 3, MSG_CUSTOM_DATA = 4 };

// ------------------------------------------------------------------------------------------ client
bool start();                          // starts the client thread (np::cfg()); false if the thread could not start
// np::cfg() changed (the R2 RPCN menu): the client ends its session and signs in again with the new settings (or
// waits, without an account). Any thread.
void restart();
int state();                           // State
bool server_ok();                      // the server answered this session's connection
int login_error();                     // RPCN ErrorType of the last refused login (5..9), else 0
uint64_t user_id();                    // from the Login reply (0 before)
void online_name(char out[49]);        // from the Login reply ("" before)
void avatar_url(char out[128]);        // from the Login reply ("" before; longer URLs are cut)
bool server_ip(uint32_t *ip);          // the resolved RPCN host (host order): its UDP 3657 answers our pings
// The UDP address ping {u8 1, u64 LE user id, u8[4] LAN IPv4 in network order} (13 bytes); false before login.
bool ping_payload(uint8_t out[13]);
// Network time as CellRtcTick (microseconds since 0001-01-01): the server's clock (GetNetworkTime) moved on by
// our monotonic clock; false until the server answered once.
bool network_tick(uint64_t *tick);

// Requests, queued for the client thread. false: not online, the queue is full or an argument is invalid (checked
// here, because RPCN closes the session on a malformed request).
bool send_message(const char *to_npid, const char com_id[12], uint16_t main_type, uint16_t sub_type,
                  const uint8_t *data, uint32_t len);
bool set_presence(const char com_id[12], const char *title, const char *status, const char *comment,
                  const uint8_t *data, uint32_t len);
bool request_ticket(const char *service_id, const uint8_t *cookie, uint32_t cookie_len);
bool request_signaling_infos(const char *npid);
bool add_friend(const char *npid);
// A request whose body the caller built (Matching2): the body (rt::alloc) is taken over, also on failure. The raw
// reply body (error byte first) goes to np::m2_on_reply (np::tus_on_reply for C_TUS_*) on the client thread; body nullptr /
// n 0 when the session ended before the reply (also for requests still queued).
bool request(uint16_t cmd, uint8_t *body, uint32_t len, uint32_t cookie);

// ------------------------------------------------------------------------------------------ encoding (tests too)
// proto3 writer into a fixed buffer (err set on overflow).
struct PbOut {
    uint8_t *b;
    uint32_t n, cap;
    bool err;
    void init(uint8_t *buf, uint32_t c) { b = buf; n = 0; cap = c; err = false; }
    void byte(uint8_t v) { if (n < cap) b[n++] = v; else err = true; }
    void raw(const void *p, uint32_t k);
    void varint(uint64_t v);
    void key(uint32_t f, uint32_t wt) { varint((uint64_t)f << 3 | wt); }
    void u(uint32_t f, uint64_t v) { if (v) { key(f, 0); varint(v); } }                 // uint32 / uint64 / bool
    void bytes(uint32_t f, const void *p, uint32_t k) { if (k) { key(f, 2); varint(k); raw(p, k); } }
    void str(uint32_t f, const char *s) { bytes(f, s, (uint32_t)rt::str_len(s)); }
    void wrap(uint32_t f, uint32_t v);                                                     // uint8 / uint16 wrapper
};
// proto3 reader: next() gives one field; wire type 0 -> v, wire type 2 -> [p, p + n). Fixed 32/64 are skipped.
struct PbIn {
    const uint8_t *p, *e;
    bool err;
    void init(const uint8_t *a, uint32_t k) { p = a; e = a + k; err = false; }
    uint64_t varint();
    bool next(uint32_t *f, uint64_t *v, const uint8_t **sp, uint32_t *sn);
};
uint32_t pb_wrapped(const uint8_t *p, uint32_t n);   // the value of a uint8 / uint16 wrapper message

// Header {type, cmd, size, id} in front of body; returns the packet size or 0 if it does not fit.
uint32_t frame(uint8_t *out, uint32_t cap, uint8_t type, uint16_t cmd, uint64_t id, const uint8_t *body, uint32_t len);
void parse_header(const uint8_t h[HEADER], uint8_t *type, uint16_t *cmd, uint32_t *size, uint64_t *id);

// Login reply (error byte included): {u8 0, online name\0, avatar url\0, u64 user id, friends...}.
struct LoginInfo {
    char online_name[49];
    char avatar_url[128];
    uint64_t user_id;
    const uint8_t *friends;      // the rest of the body: u32 count + friend entries (np_basic parses it)
    uint32_t friends_len;
};
bool parse_login(const uint8_t *body, uint32_t n, LoginInfo *out);
// SignalingAddr {1 ip bytes(4|16), 2 port uint16 wrapper}; IPv4 only (an IPv6 address gives false).
bool parse_signaling_addr(const uint8_t *pb, uint32_t n, uint32_t *ip, uint16_t *port);
// Notification 12 body: u32 len + MatchingSignalingInfo {1 npid, 2 SignalingAddr}.
bool parse_signaling_helper(const uint8_t *body, uint32_t n, char npid[17], uint32_t *ip, uint16_t *port);
// RequestSignalingInfos reply (error byte included): u8 err + u32 len + SignalingAddr.
bool parse_signaling_infos(const uint8_t *body, uint32_t n, uint32_t *ip, uint16_t *port);
// RPCS3's password derivation: PBKDF2-HMAC-SHA3-256, 200000 rounds, upper-case hex; a 64-hex input is kept.
void derive_password(const char *pw, char out[65]);
void sha3_256(const uint8_t *p, uint32_t n, uint8_t out[32]);   // (tests)

}  // namespace rpcn
