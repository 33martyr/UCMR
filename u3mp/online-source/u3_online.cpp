// u3_online.cpp - part of u3_online.dll (u3_online_api.cpp): the account client for Uncharted 3 and Uncharted 2
// online (private source). Before that program it was u3_online.dll, loaded into the launcher's process; the ABI history
// below is that DLL's.
//
// Since u3_online.dll: one client (U3oClient, u3_online.h) per account server. Every function below takes the
// client it works on; a client has its own session, account state and relay. The DNS check is not per server (it is
// about Uncharted 3's game host). Nothing is exported; online_section.cpp calls these functions directly.
//
// The same protocol as the game helper (u3mp/helper-source/u3_lan_profiles.cpp, "RPCN x033" and "x005"):
//  - DNS check: the community DNS server (IPv4, entered by the player) is asked over UDP for the game's online
//    host name; when it answers with an address, TCP 6300 there is tried (the helper's rp_check_tick).
//  - Account: the account server's name is resolved by the system resolver (the helper's plat_resolve on the PC),
//    TLS on TCP 31313 (tls_bearssl.c: the helper's TLS profile), packets {u8 type, u16 cmd, u32 size incl. header,
//    u64 id} little endian; ServerInfo {u32 protocol} first; Login (cmd 0) = account, derived password, token as
//    C strings; reply = u8 error, then online name, avatar, u64 user id, friends, requests sent / received,
//    blocked. AddFriend (8) / RemoveFriend (9) = name; notifications 5 FriendQuery, 6 FriendNew, 7 FriendLost,
//    8 FriendStatus. Keepalive: TCP keepalive plus GetNetworkTime (37) after 120 s without traffic; a lost
//    connection reconnects with backoff (5 s doubling to 300 s; 60 s at least after "already signed in").
//
// C ABI for ctypes (all strings UTF-8; nothing blocks the caller for long):
//   int  u3o_abi(void)                                  -> 5 (4 before release 0.10.71, 3 before 0.10.29, 2 before 0.10.28, 1 before 0.10.14)
//   int  u3o_create_account(user, pw, confirm, email, msg, cap), u3o_send_token(user, pw, msg, cap), u3o_take_login(out, cap)
//        abi 3: RPCN Create (2) / SendToken (4), every field check here;
//        the result is the account state of u3o_poll: "created", "token_sent" or "error" (ended)
//   int  u3o_derive_password(const char *pw, char out[65])   RPCS3's derive_password (helper x034)
//   int  u3o_connect(const char *user, const char *derived_password, const char *token)
//   void u3o_disconnect(void)
//   int  u3o_add_friend(const char *name), u3o_remove_friend(const char *name)
//   int  u3o_check_dns(const char *dns_ipv4)  (u3o_check_dns_for: another game's host and port)
//   int  u3o_poll(char *out, int cap)   the state as JSON; returns its length, or -(length + 1) if cap is too small
//   void u3o_shutdown(void)             ends everything (launcher close); waits up to ~2 s
//   void u3o_test_endpoints(...)        tests only: point the client at a local fake server
//   (abi 2, release 0.10.14)
//   int  u3o_signout_wait(int timeout_ms)   ends the session like u3o_disconnect, then waits (up to timeout_ms) until its
//                                       thread has sent Terminate and closed the socket; 1 = nothing left running
//   int  u3o_handoff_encode(const char *dns, const char *user, const char *derived, const char *token, char *out, int cap)
//                                       the game's sign-in hand-off value (helper v7.59 rp_handoff, see HANDOFF below);
//                                       returns its length (NUL-ended in out), 0 when a field is invalid or cap is short
// abi 4 (release 0.10.29): RELAY, the game's RPCN link through the launcher's session (no second sign-in, so no sign-out
// when the game starts):
//   int  u3o_relay_open(char *out, int cap)   while signed in: opens (or keeps) a listener on 127.0.0.1 and returns
//        "port:key" (key = 32 hex digits, new per listener) for the game (helper v7.89, U3MP_RELAY); 0 when not signed in
//   void u3o_relay_close(void)                closes the listener and the game's link (the game has ended)
//   u3o_poll's "relay": 0 off, 1 listening, 2 the game is linked
//   Link: the game connects, sends the 32 key characters, gets ServerInfo (the server's protocol). Its Login (0) is answered
//   with this session's own Login reply, followed by the friend notifications (5..8) received since; its Terminate (1) only
//   closes the link; every other request goes to RPCN under a new packet id and its reply goes back under the game's id;
//   every notification goes to the game too. The link closes when the session drops (the game signs in again through it).
// abi 5 (release 0.10.71): the launcher's online section itself (online_section.cpp: its page, clicks, timing, the
// saved login and the game's environment), so the launcher needs no Python for it; u3o_section_* there.
// Nothing here logs; the password, token and server addresses never leave the process except to the server
// (and, through u3o_handoff_encode, to the caller, who passes them to the game process only).
// abi 7 (live friends, sign-out): u3o_relay_open no longer needs a signed-in session (the game always links through the
//   launcher, never signs in by itself while the launcher runs); a session stopped on purpose sends the linked game
//   N_LAUNCHER_SIGNED_OUT before closing its link; u3o_relay_refuse (every tick) answers links made while no session runs
//   with that notice alone, so the game learns "signed out" at once and links again after the next sign-in. That
//   notice's body says why no session runs (the account's state in the launcher, u3o_relay_reason, NUL-terminated
//   text: e.g. "Wrong password", "Waiting for the running game's online session to end"), for the game's log.
// u3_online.dll: u3o_client(host, port) makes a client; u3o_relay_state(client) is u3o_poll's "relay";
// u3o_default_server gives the default account server (also each game's server unless the player picks another).
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mstcpip.h>
#include <windows.h>
#include <bcrypt.h>
#else
#include "online_port.h"
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <cstring>
#include <deque>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

extern "C" {
struct U3Tls;
U3Tls *u3tls_new(void);
void u3tls_free(U3Tls *t);
int u3tls_handshake(U3Tls *t, SOCKET f, const char *host);
int u3tls_read(U3Tls *t, SOCKET f, uint8_t *o, uint32_t n);
int u3tls_write(U3Tls *t, SOCKET f, const uint8_t *p, uint32_t n);
int u3tls_pending(U3Tls *t);
void u3tls_close(U3Tls *t, SOCKET f);
}

#include "u3_online.h"

#define U3O_API

namespace {

// ---- endpoints (the helper's names; the tests point them at 127.0.0.1). g_rpcn_host / g_rpcn_port: the default server ----
std::mutex g_cfg;
std::string g_rpcn_host = "np.rpcs3.net";
int g_rpcn_port = 31313;
std::string g_game_host = "u3.final.prod.s3.amazonaws.com";
int g_game_port = 6300;
int g_dns_port = 53;
constexpr uint32_t PROTOCOL = 34;

enum : uint8_t { T_REQUEST = 0, T_REPLY = 1, T_NOTIFY = 2, T_SERVER_INFO = 3 };
enum : uint16_t { C_LOGIN = 0, C_TERMINATE = 1, C_CREATE = 2, C_SEND_TOKEN = 4, C_RESET_STATE = 7, C_ADD_FRIEND = 8, C_REMOVE_FRIEND = 9, C_REQUEST_TICKET = 28, C_NETWORK_TIME = 37,
                  C_SET_PRESENCE = 51 };
enum : uint16_t { N_FRIEND_QUERY = 5, N_FRIEND_NEW = 6, N_FRIEND_LOST = 7, N_FRIEND_STATUS = 8 };
// The relay's own notification (no RPCN number is this high): the launcher's session was signed out on purpose (Disconnect,
// another login, the launcher's online part closing), not lost. Empty body. The game leaves online play (its "disconnected"
// path) and links again only after a new sign-in in the launcher. Sent before the game's link closes, and as the only
// packet on a link made while this client has no session (instead of ServerInfo).
constexpr uint16_t N_LAUNCHER_SIGNED_OUT = 0x7f01;
constexpr uint32_t HEADER = 15, MAX_PACKET = 0x100000;

std::string login_error(int code) {
    switch (code) {  // the helper's texts (rc_thread: 6 dup, 7 name, 8 password, 9 token, else login error)
    case 5: return "Login error";
    case 6: return "Already signed in elsewhere";
    case 7: return "Wrong account";
    case 8: return "Wrong password";
    case 9: return "Wrong token";
    default: return "Login error (code " + std::to_string(code) + ")";
    }
}
// RPCN ErrorType for Create (2) / SendToken (4): RPCS3's account dialog texts
std::string create_error(int code) {
    switch (code) {
    case 1: case 2: return "RPCN did not understand the request";
    case 3: return "RPCN refused these details (name: 3 to 16 letters, digits, - or _; a real email address)";
    case 4: return "Too soon: wait a minute and try again";
    case 5: case 7: case 8: return "Wrong username or password";
    case 10: return "RPCN could not create the account";
    case 11: return "That username is already taken";
    case 12: return "RPCN does not accept addresses from that email provider: use another email";
    case 13: return "That email address already has an RPCN account";
    case 18: return "RPCN server database error: try again later";
    case 19: return "RPCN could not send the email: check the address";
    default: return "RPCN error " + std::to_string(code);
    }
}
bool fatal_login(int code) { return code == 5 || code == 7 || code == 8 || code == 9; }

std::string friend_error(int code) {
    switch (code) {
    case 1: return "the server did not understand the request";
    case 2: return "the request was refused";
    case 3: return "that name cannot be added";
    case 4: return "too soon, try again in a moment";
    case 17: return "not allowed";
    case 18: return "server database error";
    case 20: return "no RPCN account has that name";
    case 21: return "blocked";
    case 22: return "already on your list";
    case 26: return "not found";
    default: return "error " + std::to_string(code);
    }
}

bool valid_name(const std::string &n) {
    if (n.size() < 3 || n.size() > 16) return false;
    for (unsigned char c : n)
        if (!(isalnum(c) || c == '_' || c == '-')) return false;
    return true;
}

void wipe(std::string &s) {
    if (!s.empty()) SecureZeroMemory(&s[0], s.size());
    s.clear();
}

// ---- abi 4: relay control, shared by the functions below and the session thread (which alone serves the link);
// one per client ----
struct RelayCtl {
    std::mutex m;
    SOCKET lsock = INVALID_SOCKET;   // the listener on 127.0.0.1
    std::string key;                 // 32 hex digits: Uncharted 3's link
    std::string key_u2;              // 32 hex digits: Uncharted 2's link (u2_online.dll), the one with the command filter
    bool close_req = false;          // u3o_relay_close: the session thread closes the listener and the link
    int state = 0;                   // 0 off, 1 listening, 2 linked
    // The launcher hands both games their relay at every start (the Collection menu can switch games), so which game a
    // link belongs to is told by the key it sends, not by the last hand-off (each link keeps its own filter).
    // links answered with N_LAUNCHER_SIGNED_OUT while no session runs (u3o_relay_refuse): read until the game closes them,
    // so closing never resets the connection before the game has read the notice; closed after 2 s at the latest
    std::vector<std::pair<SOCKET, ULONGLONG>> refused;
    std::string why;   // u3o_relay_reason: why no session runs (the account's state text), the body of that notice
};

void relay_close_refused_locked(RelayCtl &r) {  // r.m held
    for (auto &x : r.refused) closesocket(x.first);
    r.refused.clear();
}

void relay_close_listener_locked(RelayCtl &r) {  // r.m held
    relay_close_refused_locked(r);
    if (r.lsock != INVALID_SOCKET) closesocket(r.lsock);
    r.lsock = INVALID_SOCKET;
    if (!r.key.empty()) SecureZeroMemory(&r.key[0], r.key.size());
    r.key.clear();
    if (!r.key_u2.empty()) SecureZeroMemory(&r.key_u2[0], r.key_u2.size());
    r.key_u2.clear();
    r.close_req = false;
    r.state = 0;
}

// ---- the DNS check's state (one for all clients: it is about Uncharted 3's game host) ----
struct DnsState {
    std::mutex m;
    std::string state = "idle", text;
    uint64_t gen = 0;
} g_dns;

// ---- a client's account state, read by u3o_poll ----
struct State {
    std::mutex m;
    std::string acc_state = "off", acc_text = "Not connected";
    bool ended = false;
    std::string new_login;    // abi 3: the derived password of an account just created, taken once (u3o_take_login)
    uint64_t session_id = 0;  // the current session; older sessions' updates are dropped
    bool signed_in = false;
    std::string me;
    std::map<std::string, bool> friends;
    std::set<std::string> sent, received;
    std::deque<std::pair<bool, std::string>> ops;
};

std::string json_str(const std::string &s) {
    std::string o = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += (char)c; }
        else if (c < 0x20) { char b[8]; snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else o += (char)c;
    }
    return o + "\"";
}

// ---- sockets ----
std::once_flag g_wsa_once;
bool g_wsa_ok = false;
void wsa_init() {
    std::call_once(g_wsa_once, [] { WSADATA d; g_wsa_ok = WSAStartup(MAKEWORD(2, 2), &d) == 0; });
}

// TCP connect with a timeout, polling `stop` every 250 ms. INVALID_SOCKET on failure.
SOCKET connect_to(uint32_t ip_be, int port, int timeout_ms, const std::atomic<bool> *stop) {
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return s;
    u_long nb = 1;
    ioctlsocket(s, FIONBIO, &nb);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons((u_short)port);
    a.sin_addr.s_addr = ip_be;
    if (connect(s, (sockaddr *)&a, sizeof a) != 0 && WSAGetLastError() != WSAEWOULDBLOCK) { closesocket(s); return INVALID_SOCKET; }
    auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    for (;;) {
        if (stop && *stop) { closesocket(s); return INVALID_SOCKET; }
        fd_set w, e;
        FD_ZERO(&w); FD_ZERO(&e); FD_SET(s, &w); FD_SET(s, &e);
        timeval tv{0, 250000};
        int r = select(0, nullptr, &w, &e, &tv);
        if (r > 0) {
            if (FD_ISSET(s, &e)) { closesocket(s); return INVALID_SOCKET; }
            int err = 0, len = sizeof err;
            getsockopt(s, SOL_SOCKET, SO_ERROR, (char *)&err, &len);
            if (err) { closesocket(s); return INVALID_SOCKET; }
            break;
        }
        if (r < 0 || std::chrono::steady_clock::now() > end) { closesocket(s); return INVALID_SOCKET; }
    }
    nb = 0;
    ioctlsocket(s, FIONBIO, &nb);
    return s;
}

void set_timeouts(SOCKET s, DWORD rcv_ms, DWORD snd_ms) {
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&rcv_ms, sizeof rcv_ms);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char *)&snd_ms, sizeof snd_ms);
}

// ---- DNS check: UDP A query to the configured DNS server ----
enum DnsResult { DNS_OK, DNS_NOANSWER, DNS_NOTFOUND, DNS_ERROR };

size_t skip_name(const uint8_t *d, size_t n, size_t o) {
    while (o < n) {
        uint8_t l = d[o];
        if ((l & 0xc0) == 0xc0) return o + 2;
        if (l == 0) return o + 1;
        o += l + 1u;
    }
    return n + 1;
}

DnsResult dns_query(uint32_t server_be, int port, const std::string &name, uint32_t *ip_be) {
    uint8_t q[300];
    uint16_t id;
    {
        LARGE_INTEGER t; QueryPerformanceCounter(&t);
        id = (uint16_t)(t.QuadPart ^ (t.QuadPart >> 16) ^ GetCurrentThreadId());
    }
    size_t n = 0;
    uint8_t hdr[12] = {(uint8_t)(id >> 8), (uint8_t)id, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0};
    memcpy(q, hdr, 12); n = 12;
    size_t start = 0;
    while (start <= name.size()) {
        size_t dot = name.find('.', start);
        if (dot == std::string::npos) dot = name.size();
        size_t l = dot - start;
        if (l == 0 || l > 63 || n + l + 6 > sizeof q) return DNS_ERROR;
        q[n++] = (uint8_t)l;
        memcpy(q + n, name.data() + start, l); n += l;
        start = dot + 1;
    }
    q[n++] = 0; q[n++] = 0; q[n++] = 1; q[n++] = 0; q[n++] = 1;
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) return DNS_ERROR;
    sockaddr_in a{};
    a.sin_family = AF_INET; a.sin_port = htons((u_short)port); a.sin_addr.s_addr = server_be;
    if (sendto(s, (const char *)q, (int)n, 0, (sockaddr *)&a, sizeof a) != (int)n) { closesocket(s); return DNS_ERROR; }
    auto end = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    DnsResult res = DNS_NOANSWER;
    for (;;) {
        auto left = std::chrono::duration_cast<std::chrono::milliseconds>(end - std::chrono::steady_clock::now()).count();
        if (left <= 0) break;
        fd_set r; FD_ZERO(&r); FD_SET(s, &r);
        timeval tv{}; tv.tv_sec = (long)(left / 1000); tv.tv_usec = (long)((left % 1000) * 1000);   // (assigned: tv_usec is an int on macOS)
        if (select(0, &r, nullptr, nullptr, &tv) <= 0) break;
        uint8_t d[1500];
        int got = recvfrom(s, (char *)d, sizeof d, 0, nullptr, nullptr);
        if (got < 0) break;  // ICMP port unreachable shows as WSAECONNRESET: no DNS there
        if (got < 12 || d[0] != (uint8_t)(id >> 8) || d[1] != (uint8_t)id || !(d[2] & 0x80)) continue;
        if (d[3] & 0x0f) { res = DNS_NOTFOUND; break; }
        size_t len = (size_t)got, o = 12;
        int qd = d[4] << 8 | d[5], an = d[6] << 8 | d[7];
        for (int i = 0; i < qd && o <= len; i++) o = skip_name(d, len, o) + 4;
        res = DNS_NOTFOUND;
        for (int i = 0; i < an && o + 10 <= len; i++) {
            o = skip_name(d, len, o);
            if (o + 10 > len) break;
            int type = d[o] << 8 | d[o + 1], size = d[o + 8] << 8 | d[o + 9];
            o += 10;
            if (type == 1 && size == 4 && o + 4 <= len) { memcpy(ip_be, d + o, 4); res = DNS_OK; break; }
            o += size;
        }
        break;
    }
    closesocket(s);
    return res;
}

// ---- RPCS3's derive_password: PBKDF2-HMAC-SHA3-256, 200000 rounds (the helper's x034 code) ----
const uint64_t KRC[24] = {
    0x0000000000000001ull, 0x0000000000008082ull, 0x800000000000808aull, 0x8000000080008000ull, 0x000000000000808bull,
    0x0000000080000001ull, 0x8000000080008081ull, 0x8000000000008009ull, 0x000000000000008aull, 0x0000000000000088ull,
    0x0000000080008009ull, 0x000000008000000aull, 0x000000008000808bull, 0x800000000000008bull, 0x8000000000008089ull,
    0x8000000000008003ull, 0x8000000000008002ull, 0x8000000000000080ull, 0x000000000000800aull, 0x800000008000000aull,
    0x8000000080008081ull, 0x8000000000008080ull, 0x0000000080000001ull, 0x8000000080008008ull};
const uint8_t KROT[24] = {1, 3, 6, 10, 15, 21, 28, 36, 45, 55, 2, 14, 27, 41, 56, 8, 25, 43, 62, 18, 39, 61, 20, 44};
const uint8_t KPIL[24] = {10, 7, 11, 17, 18, 3, 5, 16, 8, 21, 24, 4, 15, 23, 19, 13, 12, 2, 20, 14, 22, 9, 6, 1};
constexpr uint32_t RATE = 136;

void keccak(uint64_t *s) {
    for (int r = 0; r < 24; r++) {
        uint64_t b[5];
        for (int i = 0; i < 5; i++) b[i] = s[i] ^ s[i + 5] ^ s[i + 10] ^ s[i + 15] ^ s[i + 20];
        for (int i = 0; i < 5; i++) {
            uint64_t t = b[(i + 4) % 5] ^ ((b[(i + 1) % 5] << 1) | (b[(i + 1) % 5] >> 63));
            for (int j = 0; j < 25; j += 5) s[j + i] ^= t;
        }
        uint64_t t = s[1];
        for (int i = 0; i < 24; i++) { int j = KPIL[i]; uint64_t c = s[j]; int n = KROT[i]; s[j] = (t << n) | (t >> (64 - n)); t = c; }
        for (int j = 0; j < 25; j += 5) {
            for (int i = 0; i < 5; i++) b[i] = s[j + i];
            for (int i = 0; i < 5; i++) s[j + i] ^= (~b[(i + 1) % 5]) & b[(i + 2) % 5];
        }
        s[0] ^= KRC[r];
    }
}
void absorb(uint64_t *s, const uint8_t *p, size_t n, uint32_t *at) {
    uint8_t *b = (uint8_t *)s;
    for (size_t i = 0; i < n; i++) { b[*at] ^= p[i]; if (++*at == RATE) { keccak(s); *at = 0; } }
}
void finish(uint64_t *s, uint32_t at, uint8_t *o) {
    uint8_t *b = (uint8_t *)s;
    b[at] ^= 6; b[RATE - 1] ^= 0x80; keccak(s);
    memcpy(o, b, 32);
}
bool is_hex64(const char *p) {
    size_t n = 0;
    for (; p[n]; n++) if (!isxdigit((unsigned char)p[n])) return false;
    return n == 64;
}
void derive(const char *pw, char *out) {
    if (is_hex64(pw)) { for (int i = 0; i < 64; i++) out[i] = (char)toupper((unsigned char)pw[i]); out[64] = 0; return; }
    static const char salt[] = "No matter where you go, everybody's connected.";
    uint8_t key[RATE] = {};
    size_t pl = strlen(pw);
    if (pl > RATE) { uint64_t k[25] = {}; uint32_t at = 0; absorb(k, (const uint8_t *)pw, pl, &at); finish(k, at, key); }
    else memcpy(key, pw, pl);
    uint64_t si[25] = {}, so[25] = {};
    uint8_t *a = (uint8_t *)si, *c = (uint8_t *)so;
    for (uint32_t i = 0; i < RATE; i++) { a[i] = key[i] ^ 0x36; c[i] = key[i] ^ 0x5c; }
    keccak(si); keccak(so);
    uint8_t u[32], t[32];
    uint64_t st[25];
    uint32_t at = 0;
    memcpy(st, si, sizeof st);
    absorb(st, (const uint8_t *)salt, sizeof salt - 1, &at);
    { uint8_t one[4] = {0, 0, 0, 1}; absorb(st, one, 4, &at); }
    finish(st, at, u);
    memcpy(st, so, sizeof st); at = 0; absorb(st, u, 32, &at); finish(st, at, u);
    memcpy(t, u, 32);
    for (uint32_t r = 1; r < 200000u; r++) {
        memcpy(st, si, sizeof st); at = 0; absorb(st, u, 32, &at); finish(st, at, u);
        memcpy(st, so, sizeof st); at = 0; absorb(st, u, 32, &at); finish(st, at, u);
        for (int i = 0; i < 32; i++) t[i] ^= u[i];
    }
    static const char hex[] = "0123456789ABCDEF";
    for (int i = 0; i < 32; i++) { out[i * 2] = hex[t[i] >> 4]; out[i * 2 + 1] = hex[t[i] & 15]; }
    out[64] = 0;
    SecureZeroMemory(key, sizeof key); SecureZeroMemory(si, sizeof si); SecureZeroMemory(so, sizeof so);
    SecureZeroMemory(st, sizeof st); SecureZeroMemory(u, sizeof u); SecureZeroMemory(t, sizeof t);
}

// ---- packets ----
struct Packet {
    uint8_t type = 0;
    uint16_t cmd = 0;
    uint64_t id = 0;
    std::vector<uint8_t> body;
};

struct Failure {
    std::string text;
    bool retry = true, dup = false;
};

struct Reader {
    const std::vector<uint8_t> &d;
    size_t p;
    Reader(const std::vector<uint8_t> &data, size_t pos = 0) : d(data), p(pos) {}
    void need(size_t n) { if (p + n > d.size()) throw std::out_of_range("short"); }
    uint8_t u8() { need(1); return d[p++]; }
    uint32_t u32() { need(4); uint32_t v; memcpy(&v, &d[p], 4); p += 4; return v; }
    void skip(size_t n) { need(n); p += n; }
    std::string str() {
        size_t e = p;
        while (e < d.size() && d[e]) e++;
        if (e >= d.size()) throw std::out_of_range("string");
        std::string s((const char *)d.data() + p, e - p);
        p = e + 1;
        return s;
    }
};

std::vector<uint8_t> cstr(const std::string &s) {
    std::vector<uint8_t> v(s.begin(), s.end());
    v.push_back(0);
    return v;
}

class Session {
public:
    // st / relay: the client's; host / port: its account server
    Session(State &st, RelayCtl &relay, std::string host, int port, uint64_t id, std::string user, std::string pass, std::string token)
        : st_(st), relay_(relay), host_(std::move(host)), port_(port), id_(id), user_(std::move(user)), pass_(std::move(pass)),
          token_(std::move(token)) {}
    ~Session() { wipe(pass_); wipe(token_); if (tls_) u3tls_free(tls_); }

    void start() { thread_ = std::thread([this] { run(); }); }
    void request_stop() {
        stop_ = true;
        cv_.notify_all();
    }
    void join() { if (thread_.joinable()) thread_.join(); }
    // account operation instead of a sign-in: 1 Create (name, password, online name, avatar, email), 2 SendToken
    void set_op(int mode, std::string email) { mode_ = mode; email_ = std::move(email); }
    void command(uint16_t cmd, const std::string &name) {
        { std::lock_guard<std::mutex> l(q_m_); queue_.push_back({cmd, name}); }
        cv_.notify_all();
    }
    // the NP ticket of a service (RequestTicket): asked in the background; ticket() has the newest one RPCN gave
    void ask_ticket(const std::string &service) { command(C_REQUEST_TICKET, service); }
    bool ticket(std::string &out) {
        std::lock_guard<std::mutex> l(q_m_);
        out = ticket_;
        return !out.empty();
    }

private:
    State &st_;
    RelayCtl &relay_;
    std::string host_;
    int port_;
    uint64_t id_;
    std::string user_, pass_, token_;
    std::thread thread_;
    std::atomic<bool> stop_{false};
    bool closing_ = false;
    std::mutex sock_m_, q_m_, wait_m_;
    std::condition_variable cv_;
    std::deque<std::pair<uint16_t, std::string>> queue_;
    std::string ticket_;   // the newest NP ticket (under q_m_)
    SOCKET sock_ = INVALID_SOCKET;
    U3Tls *tls_ = nullptr;
    uint64_t next_id_ = 1;
    bool signed_in_ = false;
    int mode_ = 0;
    bool op_done_ = false;
    // abi 4 relay: the game's links (served by this thread only). Every RPCN use of a running game goes through this
    // session, and one game can have more than one link at a time: Uncharted 3's helper and the in-game menu's friends
    // link (u2_online.dll) both run in an Uncharted 3 multiplayer game. Each link has its own key check, filter, requests
    // and replies; notifications go to every signed-in link.
    struct GameLink {
        SOCKET sock = INVALID_SOCKET;
        bool auth = false, logged = false;
        bool pres = false;      // this link set a presence (SetPresence 51) through this session
        bool u2_only = false;   // Uncharted 2's key: only u2_online.dll's commands are forwarded
        std::vector<uint8_t> in;
        uint64_t serial = 0;
    };
    static constexpr size_t kMaxLinks = 4;   // a fifth link replaces the oldest (a game that ended without closing its own)
    std::vector<GameLink> links_;            // closed links (sock INVALID_SOCKET) are removed by reap_links
    uint64_t link_serial_ = 0;
    std::map<uint64_t, std::pair<uint64_t, uint64_t>> gids_;   // RPCN packet id -> (the link's serial, the game's id)
    std::vector<uint8_t> login_body_;     // this session's Login reply (the game's Login gets it)
    uint32_t version_ = 0;
    std::deque<std::pair<uint16_t, std::vector<uint8_t>>> fr_notes_;   // friend notifications since the Login
    std::string email_;
    std::string me_, note_;
    std::map<std::string, bool> friends_;
    std::set<std::string> sent_, received_;

    // -- state out --
    template <class F> void publish(F f) {
        std::lock_guard<std::mutex> l(st_.m);
        if (st_.session_id == id_) f();
    }
    void account(const char *state, const std::string &text, bool ended = false) {
        publish([&] { st_.acc_state = state; st_.acc_text = text; st_.ended = ended; });
    }
    void op(bool ok, const std::string &text) { publish([&] { st_.ops.push_back({ok, text}); }); }
    void friends_out(bool on) {
        publish([&] {
            st_.signed_in = on;
            st_.me = on ? me_ : "";
            st_.friends = on ? friends_ : std::map<std::string, bool>();
            st_.sent = on ? sent_ : std::set<std::string>();
            st_.received = on ? received_ : std::set<std::string>();
        });
    }
    std::string signed_in_text() {
        size_t n = friends_.size(), on = 0;
        for (auto &f : friends_) on += f.second;
        std::string t = "Signed in as " + (me_.empty() ? user_ : me_) + " - " + std::to_string(n) + (n == 1 ? " friend" : " friends");
        if (n) t += " (" + std::to_string(on) + " online)";
        if (!received_.empty())
            t += ", " + std::to_string(received_.size()) + (received_.size() == 1 ? " request waiting" : " requests waiting");
        return t + note_;
    }

    // -- thread --
    void run() {
        int tries = 0;
        if (mode_ && !is_hex64(pass_.c_str())) {   // abi 3: the typed password, derived here as RPCS3 does before Create
            account("busy", "Preparing the password...");
            char out[65] = {};
            try { derive(pass_.c_str(), out); } catch (...) { account("error", "The password could not be prepared", true); wipe(pass_); return; }
            wipe(pass_);
            pass_ = out;
            SecureZeroMemory(out, sizeof out);
        }
        while (!stop_) {
            Failure f{"Disconnected"};
            signed_in_ = false;
            try {
                connect_once();
            } catch (const Failure &e) {
                f = e;
            } catch (const std::exception &) {
                f = Failure{"Disconnected (unexpected reply from the server)"};
            }
            drop();
            if (mode_) { if (!op_done_ && !stop_) account("error", f.text, true); wipe(pass_); return; }
            if (stop_) break;
            friends_.clear(); sent_.clear(); received_.clear();
            friends_out(false);
            if (!f.retry) { account("error", f.text, true); return; }
            tries = signed_in_ ? 1 : tries + 1;
            int delay = std::min(300, 5 << std::min(tries - 1, 6));
            if (f.dup) delay = std::max(delay, 60);
            account("error", f.text + " - retrying in " + std::to_string(delay) + " s");
            std::unique_lock<std::mutex> l(wait_m_);
            cv_.wait_for(l, std::chrono::seconds(delay), [this] { return stop_.load(); });
        }
    }

    void connect_once() {
        account("busy", "Signing in...");
        const std::string host = host_;
        const int port = port_;
        addrinfo hints{}, *res = nullptr;
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        if (getaddrinfo(host.c_str(), nullptr, &hints, &res) != 0 || !res) throw Failure{"No internet (RPCN server name not found)"};
        uint32_t ip = ((sockaddr_in *)res->ai_addr)->sin_addr.s_addr;
        freeaddrinfo(res);
        if (stop_) return;
        SOCKET s = connect_to(ip, port, 10000, &stop_);
        if (s == INVALID_SOCKET) { if (stop_) return; throw Failure{"Can't connect to RPCN"}; }
        {
            BOOL on = TRUE;
            setsockopt(s, SOL_SOCKET, SO_KEEPALIVE, (const char *)&on, sizeof on);
            tcp_keepalive k{1, 60000, 10000};
            DWORD got = 0;
            WSAIoctl(s, SIO_KEEPALIVE_VALS, &k, sizeof k, nullptr, 0, &got, nullptr, nullptr);
            set_timeouts(s, 15000, 10000);
            std::lock_guard<std::mutex> l(sock_m_);
            sock_ = s;
        }
        if (!tls_) tls_ = u3tls_new();
        if (!tls_) throw Failure{"Out of memory"};
        if (!u3tls_handshake(tls_, sock_, host.c_str())) { if (stop_) return; throw Failure{"Secure link failed"}; }
        Packet p;
        if (!read_packet(p, 10000) || p.type != T_SERVER_INFO) throw Failure{"Disconnected (no server greeting)"};
        uint32_t version = 0;
        if (p.body.size() >= 4) memcpy(&version, p.body.data(), 4);
        version_ = version;
        note_ = version == PROTOCOL ? "" : " (server protocol " + std::to_string(version) + ", launcher " + std::to_string(PROTOCOL) + ")";
        if (mode_) { account_op(); return; }   // (the password was derived in run())
        std::vector<uint8_t> login = cstr(user_);
        for (auto *v : {&pass_, &token_}) { auto c = cstr(*v); login.insert(login.end(), c.begin(), c.end()); SecureZeroMemory(c.data(), c.size()); }
        uint64_t pid = send_packet(C_LOGIN, login);
        SecureZeroMemory(login.data(), login.size());
        for (;;) {
            if (!read_packet(p, 15000)) throw Failure{"Disconnected (no reply from RPCN)"};
            if (p.type == T_REPLY && p.cmd == C_LOGIN && p.id == pid) break;
        }
        if (p.body.empty()) throw Failure{"Disconnected"};
        if (int code = p.body[0]) throw Failure{login_error(code), !fatal_login(code), code == 6};
        parse_login(p.body);
        login_body_ = p.body;
        fr_notes_.clear();
        signed_in_ = true;
        account("ok", signed_in_text());
        friends_out(true);
        idle();
    }

    void account_op() {
        std::vector<uint8_t> d;
        auto add = [&](const std::string &s) { auto c = cstr(s); d.insert(d.end(), c.begin(), c.end()); SecureZeroMemory(c.data(), c.size()); };
        uint16_t cmd;
        if (mode_ == 1) {
            account("busy", "Creating the account...");
            add(user_); add(pass_); add(user_); add("https://rpcs3.net/cdn/netplay/DefaultAvatar.png"); add(email_);
            cmd = C_CREATE;
        } else {
            account("busy", "Asking RPCN to send the token again...");
            add(user_); add(pass_);
            cmd = C_SEND_TOKEN;
        }
        uint64_t pid = send_packet(cmd, d);
        SecureZeroMemory(d.data(), d.size());
        Packet p;
        for (;;) {
            if (!read_packet(p, 20000)) throw Failure{"No reply from RPCN", false};
            if (p.type == T_REPLY && p.cmd == cmd && p.id == pid) break;
        }
        int code = p.body.empty() ? -1 : p.body[0];
        op_done_ = true;
        if (code == 0 && mode_ == 1) publish([&] { wipe(st_.new_login); st_.new_login = pass_; });
        if (code == 0)
            account(mode_ == 1 ? "created" : "token_sent",
                    mode_ == 1 ? "Account created. RPCN is emailing you a token: type it in RPCN Token, then press CONNECT."
                               : "RPCN is sending the token to your email again.", true);
        else
            account("error", create_error(code), true);
        if (sock_ != INVALID_SOCKET) { std::vector<uint8_t> none; try { send_packet(C_TERMINATE, none); } catch (...) {} }
    }

    void parse_login(const std::vector<uint8_t> &b) {
        Reader r(b, 1);
        me_ = r.str();
        r.str();
        r.skip(8);
        uint32_t n = r.u32();
        friends_.clear(); sent_.clear(); received_.clear();
        for (uint32_t i = 0; i < n && i < 4096; i++) {
            std::string name = r.str();
            bool on = r.u8() != 0;
            r.skip(12);
            for (int k = 0; k < 3; k++) r.str();
            r.skip(r.u32());
            friends_[name] = on;
        }
        try {
            for (auto *set : {&sent_, &received_}) {
                uint32_t m = r.u32();
                for (uint32_t i = 0; i < m && i < 4096; i++) set->insert(r.str());
            }
        } catch (const std::out_of_range &) {  // a server without the lists
        }
    }

    void idle() {
        std::map<uint64_t, std::pair<uint16_t, std::string>> pending;
        auto now = [] { return std::chrono::steady_clock::now(); };
        auto last_rx = now(), beat_sent = now();
        uint64_t beat = 0;
        bool beats = true;
        while (!stop_) {
            for (;;) {
                std::pair<uint16_t, std::string> c;
                {
                    std::lock_guard<std::mutex> l(q_m_);
                    if (queue_.empty()) break;
                    c = queue_.front();
                    queue_.pop_front();
                }
                std::vector<uint8_t> body = cstr(c.second);
                if (c.first == C_REQUEST_TICKET) body.insert(body.end(), 4, 0);   // service id, then no cookie (u32 size 0)
                pending[send_packet(c.first, body)] = c;
            }
            Packet p;
            bool got = relay_wait(250);
            if (got) read_one(p);
            if (!got) {
                auto t = now();
                if (beat && t - beat_sent > std::chrono::seconds(30)) throw Failure{"Disconnected (the server stopped answering)"};
                if (beats && !beat && t - last_rx > std::chrono::seconds(heartbeat_s())) { beat = send_packet(C_NETWORK_TIME, {}); beat_sent = t; }
                continue;
            }
            last_rx = now();
            if (p.type == T_REPLY && gids_.count(p.id)) {   // a game's request: back to its link under its id
                const auto to = gids_[p.id];
                gids_.erase(p.id);
                if (GameLink *k = link_of(to.first)) game_send(*k, T_REPLY, p.cmd, to.second, p.body);
                reap_links();
                continue;
            }
            if (p.type == T_NOTIFY) {
                // friend news and presence changes (11 FriendPresenceChanged, for Uncharted 2's friend list):
                // a game that links later gets them after the cached Login reply
                if ((p.cmd >= N_FRIEND_QUERY && p.cmd <= N_FRIEND_STATUS) || p.cmd == 11) {
                    fr_notes_.push_back({p.cmd, p.body});
                    if (fr_notes_.size() > 4000) fr_notes_.pop_front();
                }
                for (size_t i = 0; i < links_.size(); i++)
                    if (links_[i].sock != INVALID_SOCKET && links_[i].logged) game_send(links_[i], T_NOTIFY, p.cmd, p.id, p.body);
                reap_links();
            }
            if (p.type == T_REPLY && beat && p.id == beat) {
                beat = 0;
                if (p.body.empty() || p.body[0]) beats = false;  // no time request on this server: TCP keepalive only
            } else if (p.type == T_REPLY && pending.count(p.id)) {
                auto c = pending[p.id];
                pending.erase(p.id);
                if (c.first == C_REQUEST_TICKET) {   // error byte, u32 LE size, the ticket
                    uint32_t n = 0;
                    if (p.body.size() >= 5 && !p.body[0]) memcpy(&n, &p.body[1], 4);
                    if (n && n <= p.body.size() - 5) {
                        std::lock_guard<std::mutex> l(q_m_);
                        if (!ticket_.empty()) SecureZeroMemory(&ticket_[0], ticket_.size());
                        ticket_.assign((const char *)&p.body[5], n);
                    }
                    SecureZeroMemory(p.body.data(), p.body.size());
                    continue;
                }
                friend_reply(c.first, c.second, p.body.empty() ? 1 : p.body[0]);
            } else if (p.type == T_NOTIFY && notification(p.cmd, p.body)) {
                friends_out(true);
                account("ok", signed_in_text());
            }
        }
    }

    static int heartbeat_s() {
        std::lock_guard<std::mutex> l(g_cfg);
        return g_heartbeat_s;
    }

public:
    static int g_heartbeat_s;

private:
    void friend_reply(uint16_t cmd, const std::string &name, int code) {
        if (cmd == C_ADD_FRIEND) {
            if (code == 0) {
                if (received_.count(name)) {
                    received_.erase(name);
                    friends_.emplace(name, false);
                    op(true, name + " is now your friend.");
                } else {
                    sent_.insert(name);
                    op(true, "Friend request sent to " + name + ".");
                }
            } else op(false, "Could not add " + name + ": " + friend_error(code) + ".");
        } else {
            if (code == 0 || code == 26) {   // 26: RPCN's NotFound (already gone)
                sent_.erase(name); received_.erase(name); friends_.erase(name);
                op(true, name + " removed.");
            } else op(false, "Could not remove " + name + ": " + friend_error(code) + ".");
        }
        friends_out(true);
        account("ok", signed_in_text());
    }

    bool notification(uint16_t cmd, const std::vector<uint8_t> &b) {
        try {
            Reader r(b);
            if (cmd == N_FRIEND_QUERY) {
                std::string n = r.str();
                if (!friends_.count(n)) received_.insert(n);
            } else if (cmd == N_FRIEND_NEW) {
                bool on = r.u8() != 0;
                std::string n = r.str();
                sent_.erase(n); received_.erase(n); friends_[n] = on;
            } else if (cmd == N_FRIEND_LOST) {
                std::string n = r.str();
                friends_.erase(n); sent_.erase(n); received_.erase(n);
            } else if (cmd == N_FRIEND_STATUS) {
                bool on = r.u8() != 0;
                r.skip(8);
                std::string n = r.str();
                auto it = friends_.find(n);
                if (it != friends_.end()) it->second = on;
            } else return false;
        } catch (const std::out_of_range &) {
            return false;
        }
        return true;
    }

    // -- packet io --
    // -- abi 4 relay --
    void set_relay_state() {
        std::lock_guard<std::mutex> l(relay_.m);
        bool linked = false;
        for (const GameLink &k : links_) linked |= k.sock != INVALID_SOCKET && k.auth;
        relay_.state = relay_.lsock == INVALID_SOCKET ? 0 : linked ? 2 : 1;
    }
    GameLink *link_of(uint64_t serial) {
        for (GameLink &k : links_)
            if (k.serial == serial && k.sock != INVALID_SOCKET) return &k;
        return nullptr;
    }
    bool other_link(const GameLink &k, bool GameLink::*flag) const {   // another open link with that flag set
        for (const GameLink &o : links_)
            if (&o != &k && o.sock != INVALID_SOCKET && o.*flag) return true;
        return false;
    }
    void reap_links() {
        links_.erase(std::remove_if(links_.begin(), links_.end(), [](const GameLink &k) { return k.sock == INVALID_SOCKET; }),
                     links_.end());
    }
    // The game's presence stays on this session after the game is gone (closed, crashed or killed): friends kept seeing
    // "in Uncharted 3" and sent join requests nobody answered (20 s each, 2026-11-12 logs). When the link closes, an empty
    // presence under the empty com id replaces it, as u2_online.dll sends when Uncharted 2 leaves. Not while another
    // link that set a presence stays open: the session's presence is that link's then.
    void clear_game_presence(GameLink &k) {
        if (!k.pres) return;
        k.pres = false;
        if (other_link(k, &GameLink::pres)) return;
        if (sock_ == INVALID_SOCKET || closing_) return;
        static const char empty_com[] = "000000000_00";
        std::vector<uint8_t> body(16, 0);   // com id (12), u32 size 0: no title, status or data
        memcpy(body.data(), empty_com, 12);
        try { send_packet(C_SET_PRESENCE, body); } catch (const Failure &) {}
    }
    // One link closes (marked closed; reap_links removes it). reset: a game that signed in through the link may have
    // joined RPCN rooms (Uncharted 2's Matching2 rooms): ResetState (7) leaves them, as RPCS3 does when a game ends,
    // because this session itself stays signed in. ResetState is the whole session's, so it is sent when the last
    // signed-in link closes.
    void close_link(GameLink &k, bool reset = true) {
        if (k.sock == INVALID_SOCKET) return;
        clear_game_presence(k);
        if (reset && k.logged && !other_link(k, &GameLink::logged) && sock_ != INVALID_SOCKET && !closing_) {
            try { send_packet(C_RESET_STATE, {}); } catch (const Failure &) {}
        }
        shutdown(k.sock, SD_BOTH);
        closesocket(k.sock);
        k.sock = INVALID_SOCKET;
        k.auth = k.logged = false;
        if (!k.in.empty()) SecureZeroMemory(k.in.data(), k.in.size());
        k.in.clear();
        for (auto it = gids_.begin(); it != gids_.end();) it = it->second.first == k.serial ? gids_.erase(it) : std::next(it);
        set_relay_state();
    }
    void close_all_links(bool reset) {
        for (size_t i = 0; i < links_.size(); i++) close_link(links_[i], reset);
        reap_links();
        gids_.clear();
        set_relay_state();
    }
    SOCKET relay_listener() {   // the listener, after a pending u3o_relay_close
        SOCKET ls;
        bool closed = false;
        {
            std::lock_guard<std::mutex> l(relay_.m);
            if (relay_.close_req) {
                relay_.close_req = false;
                closed = true;
            }
            ls = relay_.lsock;
        }
        // the game has ended: its links close, their presence is cleared (outside the lock: it writes to the server and
        // set_relay_state takes the lock)
        if (closed) close_all_links(false);
        return ls;
    }
    // waits up to ms for RPCN data (true), serving the listener and the games' links meanwhile
    bool relay_wait(int ms) {
        SOCKET ls = relay_listener();
        if (u3tls_pending(tls_)) return true;
        fd_set r; FD_ZERO(&r); FD_SET(sock_, &r);
        if (ls != INVALID_SOCKET) FD_SET(ls, &r);
        for (const GameLink &k : links_)
            if (k.sock != INVALID_SOCKET) FD_SET(k.sock, &r);
        timeval tv{}; tv.tv_sec = 0; tv.tv_usec = ms * 1000;   // (assigned: tv_usec is an int on macOS)
        if (select(0, &r, nullptr, nullptr, &tv) <= 0) return false;
        bool rpcn = FD_ISSET(sock_, &r) != 0;
        bool lis = ls != INVALID_SOCKET && FD_ISSET(ls, &r);
        std::vector<uint64_t> ready;   // by serial: a read may close links (and an accept add one)
        for (const GameLink &k : links_)
            if (k.sock != INVALID_SOCKET && FD_ISSET(k.sock, &r)) ready.push_back(k.serial);
        for (uint64_t serial : ready)
            if (GameLink *k = link_of(serial)) relay_read(*k);
        reap_links();
        if (lis) relay_accept(ls);
        return rpcn;
    }
    void relay_accept(SOCKET ls) {
        sockaddr_in a{};
        int al = sizeof a;
        SOCKET s;
        {
            std::lock_guard<std::mutex> l(relay_.m);   // the listener may have been closed meanwhile
            if (relay_.lsock != ls) return;
            u_long nb = 1;
            ioctlsocket(ls, FIONBIO, &nb);
            s = accept(ls, (sockaddr *)&a, &al);
        }
        if (s == INVALID_SOCKET) return;
        if (a.sin_addr.s_addr != htonl(INADDR_LOOPBACK)) { closesocket(s); return; }
        if (links_.size() >= kMaxLinks) {   // the oldest link gives way
            close_link(links_.front());
            reap_links();
        }
        BOOL on = TRUE;
        setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char *)&on, sizeof on);
        set_timeouts(s, 5000, 5000);
        GameLink k;
        k.sock = s;
        k.serial = ++link_serial_;
        links_.push_back(std::move(k));
        set_relay_state();
    }
    void relay_read(GameLink &k) {
        uint8_t buf[16384];
        int n = recv(k.sock, (char *)buf, sizeof buf, 0);
        if (n <= 0) { close_link(k); return; }
        std::vector<uint8_t> &in = k.in;
        in.insert(in.end(), buf, buf + n);
        if (!k.auth) {
            if (in.size() < 32) return;
            std::string key, key_u2;
            { std::lock_guard<std::mutex> l(relay_.m); key = relay_.key; key_u2 = relay_.key_u2; }
            auto differs = [&](const std::string &k) {   // constant time over the 32 characters
                unsigned d = k.size() == 32 ? 0u : 1u;
                for (size_t i = 0; i < 32; i++) d |= (unsigned)(uint8_t)in[i] ^ (unsigned)(uint8_t)(i < k.size() ? k[i] : 0);
                return d != 0;
            };
            const bool u3_link = !differs(key), u2_link = !differs(key_u2);
            if (!key.empty()) SecureZeroMemory(&key[0], key.size());
            if (!key_u2.empty()) SecureZeroMemory(&key_u2[0], key_u2.size());
            if (!u3_link && !u2_link) { close_link(k); return; }
            k.u2_only = u2_link && !u3_link;   // Uncharted 2's key: its command filter; Uncharted 3's: none
            in.erase(in.begin(), in.begin() + 32);
            k.auth = true;
            set_relay_state();
            std::vector<uint8_t> v(4);
            memcpy(v.data(), &version_, 4);
            game_send(k, T_SERVER_INFO, 0, 0, v);
        }
        while (k.sock != INVALID_SOCKET && in.size() >= HEADER) {
            uint32_t size;
            memcpy(&size, &in[3], 4);
            if (size < HEADER || size > MAX_PACKET) { close_link(k); return; }
            if (in.size() < size) return;
            uint8_t type = in[0];
            uint16_t cmd;
            uint64_t id;
            memcpy(&cmd, &in[1], 2);
            memcpy(&id, &in[7], 8);
            std::vector<uint8_t> body(in.begin() + HEADER, in.begin() + size);
            SecureZeroMemory(in.data(), size);
            in.erase(in.begin(), in.begin() + size);
            relay_request(k, type, cmd, id, body);
            SecureZeroMemory(body.data(), body.size());
        }
    }
    // the RPCN command ids u2_online.dll uses (Login 0 and Terminate are answered above)
    static bool relay_allowed(uint16_t cmd) {
        return (cmd >= 7 && cmd <= 9) || (cmd >= 12 && cmd <= 23) || cmd == 27 || cmd == 29 || cmd == 31 ||
               (cmd >= 34 && cmd <= 36) || cmd == 51 || cmd == 62;
    }
    void relay_request(GameLink &k, uint8_t type, uint16_t cmd, uint64_t id, const std::vector<uint8_t> &body) {
        if (type != T_REQUEST) return;
        if (cmd == C_LOGIN) {   // signed in already: this session's reply, then what changed since
            game_send(k, T_REPLY, C_LOGIN, id, login_body_);
            for (auto &n : fr_notes_) game_send(k, T_NOTIFY, n.first, 0, n.second);
            if (k.sock != INVALID_SOCKET) k.logged = true;
            return;
        }
        if (cmd == C_TERMINATE) { close_link(k); return; }   // the link leaves; the launcher stays signed in
        if (!k.logged) return;
        // RPCN closes the whole session on any server-side error, and this session is the launcher's too: on Uncharted 2's
        // link only the commands its u2_online.dll sends go to the server; anything else gets a reply with error 1 here.
        // Uncharted 3's link is not filtered (its helper also asks for the server ticket and more; filtering it refused
        // the ticket, code 1, and Play Online stopped with "No connection found", 0.10.76..0.10.78).
        if (k.u2_only && !relay_allowed(cmd)) { game_send(k, T_REPLY, cmd, id, std::vector<uint8_t>{1}); return; }
        if (cmd == C_SET_PRESENCE) k.pres = true;
        uint64_t nid = next_id_++;
        gids_[nid] = {k.serial, id};
        std::vector<uint8_t> o(HEADER + body.size());
        uint32_t size = (uint32_t)o.size();
        o[0] = T_REQUEST; memcpy(&o[1], &cmd, 2); memcpy(&o[3], &size, 4); memcpy(&o[7], &nid, 8);
        if (!body.empty()) memcpy(&o[HEADER], body.data(), body.size());
        bool ok = u3tls_write(tls_, sock_, o.data(), size);
        SecureZeroMemory(o.data(), o.size());
        if (!ok) throw Failure{"Disconnected"};
    }
    void game_send(GameLink &k, uint8_t type, uint16_t cmd, uint64_t id, const std::vector<uint8_t> &body) {
        if (k.sock == INVALID_SOCKET) return;
        std::vector<uint8_t> o(HEADER + body.size());
        uint32_t size = (uint32_t)o.size();
        o[0] = type; memcpy(&o[1], &cmd, 2); memcpy(&o[3], &size, 4); memcpy(&o[7], &id, 8);
        if (!body.empty()) memcpy(&o[HEADER], body.data(), body.size());
        size_t at = 0;
        while (at < o.size()) {
            int sent = send(k.sock, (const char *)o.data() + at, (int)(o.size() - at), 0);
            if (sent <= 0) { SecureZeroMemory(o.data(), o.size()); close_link(k); return; }
            at += (size_t)sent;
        }
        SecureZeroMemory(o.data(), o.size());
    }

    uint64_t send_packet(uint16_t cmd, const std::vector<uint8_t> &payload) {
        uint64_t pid = next_id_++;
        std::vector<uint8_t> o(HEADER + payload.size());
        uint32_t size = (uint32_t)o.size();
        o[0] = T_REQUEST; memcpy(&o[1], &cmd, 2); memcpy(&o[3], &size, 4); memcpy(&o[7], &pid, 8);
        if (!payload.empty()) memcpy(&o[HEADER], payload.data(), payload.size());
        bool ok = u3tls_write(tls_, sock_, o.data(), size);
        SecureZeroMemory(o.data(), o.size());
        if (!ok) throw Failure{"Disconnected"};
        return pid;
    }

    bool readable(int ms) {
        if (u3tls_pending(tls_)) return true;
        fd_set r; FD_ZERO(&r); FD_SET(sock_, &r);
        timeval tv{}; tv.tv_sec = 0; tv.tv_usec = ms * 1000;   // (assigned: tv_usec is an int on macOS)
        return select(0, &r, nullptr, nullptr, &tv) > 0;
    }

    void read_one(Packet &p) {
        uint8_t h[HEADER];
        if (!u3tls_read(tls_, sock_, h, HEADER)) throw Failure{stop_ ? "Disconnected" : "Disconnected (the server closed the connection)"};
        uint32_t size;
        p.type = h[0]; memcpy(&p.cmd, h + 1, 2); memcpy(&size, h + 3, 4); memcpy(&p.id, h + 7, 8);
        if (size < HEADER || size > MAX_PACKET) throw Failure{"Disconnected (bad packet from the server)"};
        p.body.assign(size - HEADER, 0);
        if (size > HEADER && !u3tls_read(tls_, sock_, p.body.data(), size - HEADER)) throw Failure{"Disconnected"};
    }

    bool poll_packet(Packet &p, int ms) {
        if (!readable(ms)) return false;
        read_one(p);
        return true;
    }

    bool read_packet(Packet &p, int timeout_ms) {
        auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
        while (!stop_) {
            if (poll_packet(p, 250)) return true;
            if (std::chrono::steady_clock::now() > end) return false;
        }
        throw Failure{"Disconnected"};
    }

    void drop() {
        // stopped on purpose (sign-out, another login, the end): the linked games are told before their links close, so
        // they leave online play instead of signing in again through a session that is not coming back
        if (stop_)
            for (size_t i = 0; i < links_.size(); i++)
                if (links_[i].sock != INVALID_SOCKET && links_[i].auth) game_send(links_[i], T_NOTIFY, N_LAUNCHER_SIGNED_OUT, 0, {});
        close_all_links(true);
        SOCKET s;
        {
            std::lock_guard<std::mutex> l(sock_m_);
            s = sock_;
            closing_ = true;
        }
        if (s != INVALID_SOCKET) {
            if (stop_ && signed_in_ && tls_) {
                set_timeouts(s, 500, 1000);
                try { send_packet(C_TERMINATE, {}); } catch (const Failure &) {}
            }
            if (tls_) u3tls_close(tls_, s);
            shutdown(s, SD_BOTH);
            closesocket(s);
        }
        std::lock_guard<std::mutex> l(sock_m_);
        sock_ = INVALID_SOCKET;
        closing_ = false;
    }
};
int Session::g_heartbeat_s = 120;

// ---- HANDOFF: the game's sign-in settings for one launch (helper v7.59 rp_handoff decodes it) ----
// value  = "1" HEX(key[16]) HEX(c[n])            HEX = upper-case hex, two digits per byte
// plain  = dns "\n" user "\n" derived "\n" token "\n" FNV1A32(those bytes) as 4 bytes little endian
// c[i]   = plain[i] ^ k[i]; s = FNV1A32(key), then per byte s = s * 1664525 + 1013904223, k[i] = (s >> 24) ^ key[i & 15]
// key    = 16 random bytes per launch (BCryptGenRandom). Obfuscation only: the key travels in the same value; it keeps
//          the settings from being readable as plain text in the environment. dns may be empty; token may be empty.
// The helper signs in to its own built-in server only (rc_host, TCP 31313): the value names no server.
uint32_t fnv1a(const uint8_t *p, size_t n, uint32_t h = 2166136261u) {
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 16777619u;
    return h;
}
bool handoff_field(const char *v, size_t max, bool (*ok)(unsigned char)) {
    size_t n = 0;
    for (; v[n]; n++) if (n >= max || !ok((unsigned char)v[n])) return false;
    return true;
}
bool dns_char(unsigned char c) { return (c >= '0' && c <= '9') || c == '.'; }
bool hex_char(unsigned char c) { return isxdigit(c) != 0; }
bool token_char(unsigned char c) { return c >= 0x20 && c < 0x7f; }

}  // namespace

// a retired session's thread; `ended` is ready once that thread has finished (set at its exit)
struct Reaper {
    std::thread thread;
    std::future<void> ended;
};

// ---- a client: one account server's session, account state and relay ----
struct U3oClient {
    std::string host;
    int port = 0;
    State st;
    RelayCtl relay;
    std::mutex ctl;                       // session, reapers, next_session
    std::unique_ptr<Session> session;
    std::vector<Reaper> reapers;
    uint64_t next_session = 1;
};

namespace {

void retire(U3oClient *c) {   // c->ctl held
    if (!c->session) return;
    c->session->request_stop();
    Session *raw = c->session.release();
    std::promise<void> done;
    std::future<void> ended = done.get_future();
    std::thread t([raw, done = std::move(done)]() mutable { raw->join(); delete raw; done.set_value_at_thread_exit(); });
    c->reapers.push_back(Reaper{std::move(t), std::move(ended)});
}

void reap_finished(U3oClient *c) {   // c->ctl held
    // threads that already ended are joined lazily on the next call
    for (auto it = c->reapers.begin(); it != c->reapers.end();) {
        if (it->ended.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready) { it->thread.join(); it = c->reapers.erase(it); }
        else ++it;
    }
}

void reset_account(State &st, const char *text) {   // st.m held
    st.acc_state = "off"; st.acc_text = text; st.ended = false;
    st.signed_in = false; st.friends.clear(); st.sent.clear(); st.received.clear(); st.me.clear();
}

// a new session in the client's slot (a running one ends)
uint64_t new_session(U3oClient *c, const char *text) {   // c->ctl held
    reap_finished(c);
    retire(c);
    uint64_t id = c->next_session++;
    std::lock_guard<std::mutex> s(c->st.m);
    c->st.session_id = id;
    reset_account(c->st, text);
    c->st.acc_state = "busy";
    return id;
}

}  // namespace

U3O_API int u3o_abi(void) { return 7; }

U3O_API void u3o_default_server(std::string &host, int &port) {
    std::lock_guard<std::mutex> l(g_cfg);
    host = g_rpcn_host;
    port = g_rpcn_port;
}

U3O_API U3oClient *u3o_client(const std::string &host, int port) {
    try {
        U3oClient *c = new U3oClient;
        c->host = host;
        c->port = port;
        return c;
    } catch (...) {
        return nullptr;
    }
}

U3O_API std::string u3o_client_host(U3oClient *c) { return c ? c->host : std::string(); }

U3O_API int u3o_relay_open(U3oClient *c, char *out, int cap, bool u2_only) {
    try {
        if (!c || !out || cap < 40) return 0;
        out[0] = 0;   // each game gets its own key; the key a link sends picks its filter (see RelayCtl)
        // Also while signing in, signed out or never signed in: the game always plays through this client, never with a
        // sign-in of its own. A link waits in the listener's queue until the session is signed in (its thread serves
        // it then), or is answered with N_LAUNCHER_SIGNED_OUT while there is no session (u3o_relay_refuse).
        wsa_init();   // no sign-in may have started Windows networking yet
        if (!g_wsa_ok) return 0;
        RelayCtl &r = c->relay;
        std::lock_guard<std::mutex> l(r.m);
        r.close_req = false;
        if (r.lsock == INVALID_SOCKET) {
            SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            if (s == INVALID_SOCKET) return 0;
            BOOL excl = TRUE;
            setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&excl, sizeof excl);
            sockaddr_in a{};
            a.sin_family = AF_INET;
            a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            a.sin_port = 0;
            int al = sizeof a;
            if (bind(s, (sockaddr *)&a, sizeof a) != 0 || listen(s, 2) != 0 || getsockname(s, (sockaddr *)&a, &al) != 0) {
                closesocket(s);
                return 0;
            }
            uint8_t k[32];   // two keys: Uncharted 3's link, Uncharted 2's link
            if (BCryptGenRandom(nullptr, k, sizeof k, BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) { closesocket(s); return 0; }
            static const char hx[] = "0123456789ABCDEF";
            std::string key, key_u2;
            for (int i = 0; i < 16; ++i) { key += hx[k[i] >> 4]; key += hx[k[i] & 15]; }
            for (int i = 16; i < 32; ++i) { key_u2 += hx[k[i] >> 4]; key_u2 += hx[k[i] & 15]; }
            SecureZeroMemory(k, sizeof k);
            r.lsock = s;
            r.key = key;
            r.key_u2 = key_u2;
            SecureZeroMemory(&key[0], key.size());
            SecureZeroMemory(&key_u2[0], key_u2.size());
            r.state = 1;
        }
        sockaddr_in a{};
        int al = sizeof a;
        if (getsockname(r.lsock, (sockaddr *)&a, &al) != 0) return 0;
        snprintf(out, (size_t)cap, "%u:%s", (unsigned)ntohs(a.sin_port), (u2_only ? r.key_u2 : r.key).c_str());
        return (int)strlen(out);
    } catch (...) {
        return 0;
    }
}
U3O_API int u3o_check_dns(const char *dns) { return u3o_check_dns_for(dns, nullptr, 0); }

U3O_API void u3o_relay_close(U3oClient *c) {
    try {
        if (!c) return;
        bool live;
        { std::lock_guard<std::mutex> l(c->ctl); live = (bool)c->session; }
        std::lock_guard<std::mutex> l(c->relay.m);
        relay_close_listener_locked(c->relay);   // at once, also while the session is reconnecting
        if (live) c->relay.close_req = true;     // and the session thread closes the game's link
    } catch (...) {
    }
}

U3O_API int u3o_relay_state(U3oClient *c) {
    if (!c) return 0;
    std::lock_guard<std::mutex> l(c->relay.m);
    return c->relay.state;
}

U3O_API void u3o_relay_refuse(U3oClient *c) {
    try {
        if (!c) return;
        std::lock_guard<std::mutex> l(c->ctl);
        bool none = !c->session;
        if (!none) {   // a session that gave up (wrong login details) serves no link either
            std::lock_guard<std::mutex> s(c->st.m);
            none = c->st.ended;
        }
        std::lock_guard<std::mutex> r(c->relay.m);
        const ULONGLONG now = GetTickCount64();
        for (size_t i = 0; i < c->relay.refused.size();) {   // the game has read the notice and closed, or 2 s are up
            char buf[256];
            int k = recv(c->relay.refused[i].first, buf, sizeof buf, 0);
            while (k > 0) k = recv(c->relay.refused[i].first, buf, sizeof buf, 0);
            const bool gone = k == 0 || WSAGetLastError() != WSAEWOULDBLOCK || now - c->relay.refused[i].second > 2000;
            if (gone) {
                closesocket(c->relay.refused[i].first);
                c->relay.refused.erase(c->relay.refused.begin() + (ptrdiff_t)i);
            } else {
                ++i;
            }
        }
        if (!none || c->relay.lsock == INVALID_SOCKET) return;
        u_long nb = 1;
        ioctlsocket(c->relay.lsock, FIONBIO, &nb);
        // the notice's body: why no session runs (u3o_relay_reason), NUL-terminated; the game writes it in its log
        std::vector<uint8_t> o(HEADER, 0);
        o[0] = T_NOTIFY;
        const std::string why = c->relay.why.empty() ? std::string("Not signed in") : c->relay.why.substr(0, 200);
        o.insert(o.end(), why.begin(), why.end());
        o.push_back(0);
        const uint16_t cmd = N_LAUNCHER_SIGNED_OUT;
        const uint32_t size = (uint32_t)o.size();
        memcpy(&o[1], &cmd, 2);
        memcpy(&o[3], &size, 4);
        for (int n = 0; n < 4; ++n) {
            sockaddr_in a{};
            int al = sizeof a;
            SOCKET s = accept(c->relay.lsock, (sockaddr *)&a, &al);
            if (s == INVALID_SOCKET) break;
            ioctlsocket(s, FIONBIO, &nb);
            if (a.sin_addr.s_addr != htonl(INADDR_LOOPBACK) || send(s, (const char *)o.data(), (int)size, 0) != (int)size ||
                c->relay.refused.size() >= 8) {
                closesocket(s);
                continue;
            }
            shutdown(s, SD_SEND);
            c->relay.refused.push_back({s, now});
        }
    } catch (...) {
    }
}

U3O_API void u3o_relay_reason(U3oClient *c, const std::string &why) {
    try {
        if (!c) return;
        std::lock_guard<std::mutex> l(c->relay.m);
        if (c->relay.why != why) c->relay.why = why;
    } catch (...) {
    }
}

U3O_API int u3o_handoff_encode(const char *dns, const char *user, const char *derived, const char *token, char *out, int cap) {
    try {
        if (!out || cap <= 0) return 0;
        out[0] = 0;
        if (!dns) dns = "";
        if (!token) token = "";
        if (!user || !derived || !valid_name(user) || !is_hex64(derived)) return 0;
        if (!handoff_field(dns, 15, dns_char) || !handoff_field(derived, 64, hex_char) || !handoff_field(token, 64, token_char)) return 0;
        std::string plain = std::string(dns) + "\n" + user + "\n" + derived + "\n" + token + "\n";
        uint32_t check = fnv1a((const uint8_t *)plain.data(), plain.size());
        for (int i = 0; i < 4; i++) plain += (char)(check >> (8 * i));
        size_t need = 1 + 2 * (16 + plain.size()) + 1;
        if ((size_t)cap < need) { wipe(plain); return 0; }
        uint8_t key[16];
        if (BCryptGenRandom(nullptr, key, sizeof key, BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) { wipe(plain); return 0; }
        static const char hex[] = "0123456789ABCDEF";
        size_t o = 0;
        out[o++] = '1';
        for (uint8_t b : key) { out[o++] = hex[b >> 4]; out[o++] = hex[b & 15]; }
        uint32_t s = fnv1a(key, sizeof key);
        for (size_t i = 0; i < plain.size(); i++) {
            s = s * 1664525u + 1013904223u;
            uint8_t c = (uint8_t)plain[i] ^ (uint8_t)(s >> 24) ^ key[i & 15];
            out[o++] = hex[c >> 4]; out[o++] = hex[c & 15];
        }
        out[o] = 0;
        wipe(plain);
        SecureZeroMemory(key, sizeof key);
        return (int)o;
    } catch (...) {
        return 0;
    }
}

U3O_API int u3o_signout_wait(U3oClient *c, int timeout_ms) {
    try {
        if (!c) return 1;
        std::vector<Reaper> reapers;
        {
            std::lock_guard<std::mutex> l(c->ctl);
            retire(c);
            reapers.swap(c->reapers);
            std::lock_guard<std::mutex> s(c->st.m);
            c->st.session_id = 0;
            reset_account(c->st, "Disconnected");
        }
        auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(std::max(0, timeout_ms));
        bool all = true;
        std::vector<Reaper> left;
        for (auto &t : reapers) {
            auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(end - std::chrono::steady_clock::now()).count();
            if (t.ended.wait_for(std::chrono::milliseconds(std::max<long long>(0, ms))) == std::future_status::ready) t.thread.join();
            else { all = false; left.push_back(std::move(t)); }
        }
        if (!left.empty()) {  // still ending: joined later by reap_finished / u3o_shutdown
            std::lock_guard<std::mutex> l(c->ctl);
            for (auto &t : left) c->reapers.push_back(std::move(t));
        }
        return all ? 1 : 0;
    } catch (...) {
        return 0;
    }
}

U3O_API int u3o_derive_password(const char *pw, char *out) {
    if (!pw || !out || !*pw) return 0;
    try { derive(pw, out); } catch (...) { return 0; }
    return 1;
}

U3O_API int u3o_connect(U3oClient *c, const char *user, const char *derived, const char *token) {
    try {
        if (!c || !user || !derived || !valid_name(user) || !*derived) return 0;
        wsa_init();
        if (!g_wsa_ok) return 0;
        std::lock_guard<std::mutex> l(c->ctl);
        uint64_t id = new_session(c, "Signing in...");
        c->session.reset(new Session(c->st, c->relay, c->host, c->port, id, user, derived, token ? token : ""));
        c->session->start();
        return 1;
    } catch (...) {
        return 0;
    }
}

// abi 3: create an RPCN account (mode 1) or ask for the token email again (mode 2). Every check is here: the name
// (3 to 16 letters, digits, - or _), the password (typed twice, 6 to 64 characters) and the email (one @, a dot after it).
// password is the typed one, or (mode 2 only) the saved derived value. On a refused field the function returns 0 and puts
// the reason in msg; otherwise it returns 1 and the result comes through u3o_poll as the account state "created" /
// "token_sent" / "error" (ended set). After "created", u3o_take_login gives the derived password once, for the launcher to
// store like a typed one. The client's session slot is used (a running sign-in ends).
static int put_msg(char *msg, int cap, const char *text) {
    if (msg && cap > 0) { snprintf(msg, (size_t)cap, "%s", text); }
    return 0;
}
static bool valid_email(const char *e) {
    size_t n = e ? strlen(e) : 0;
    if (n < 5 || n > 254) return false;
    const char *at = strchr(e, '@');
    if (!at || at == e || strchr(at + 1, '@') || !strchr(at + 1, '.') || e[n - 1] == '.') return false;
    for (size_t i = 0; i < n; i++) if ((unsigned char)e[i] <= ' ' || (unsigned char)e[i] >= 0x7f) return false;
    return true;
}
static int account_op(U3oClient *c, int mode, const char *user, const char *pw, const char *confirm, const char *email, char *msg,
                      int cap) {
    try {
        if (!c) return put_msg(msg, cap, "Could not start.");
        if (!user || !valid_name(user)) return put_msg(msg, cap, "Username: 3 to 16 letters, digits, - or _.");
        if (!pw || !*pw) return put_msg(msg, cap, "Type a password.");
        if (mode == 1 || !is_hex64(pw)) {
            size_t n = strlen(pw);
            if (mode == 1 && (n < 6 || n > 64)) return put_msg(msg, cap, "The password must be 6 to 64 characters.");
            if (mode == 1 && (!confirm || strcmp(pw, confirm) != 0)) return put_msg(msg, cap, "The two passwords are not the same.");
        }
        if (mode == 1 && !valid_email(email)) return put_msg(msg, cap, "Type a real email address: RPCN sends the token there.");
        wsa_init();
        if (!g_wsa_ok) return put_msg(msg, cap, "Windows networking is not available.");
        std::lock_guard<std::mutex> l(c->ctl);
        uint64_t id = new_session(c, "Connecting to RPCN...");
        { std::lock_guard<std::mutex> s(c->st.m); wipe(c->st.new_login); }
        c->session.reset(new Session(c->st, c->relay, c->host, c->port, id, user, pw, ""));
        c->session->set_op(mode, email ? email : "");
        c->session->start();
        return 1;
    } catch (...) {
        return put_msg(msg, cap, "Could not start.");
    }
}
U3O_API int u3o_create_account(U3oClient *c, const char *user, const char *pw, const char *confirm, const char *email, char *msg,
                               int cap) {
    return account_op(c, 1, user, pw, confirm, email, msg, cap);
}
U3O_API int u3o_send_token(U3oClient *c, const char *user, const char *pw_or_derived, char *msg, int cap) {
    return account_op(c, 2, user, pw_or_derived, nullptr, nullptr, msg, cap);
}
U3O_API int u3o_take_login(U3oClient *c, char *out, int cap) {   // the derived password of the account just created, once; 0 if none
    try {
        if (!c) return 0;
        std::lock_guard<std::mutex> s(c->st.m);
        if (c->st.new_login.empty() || !out || cap < 65) return 0;
        memcpy(out, c->st.new_login.c_str(), 65);
        wipe(c->st.new_login);
        return 64;
    } catch (...) {
        return 0;
    }
}

U3O_API void u3o_disconnect(U3oClient *c) {
    try {
        if (!c) return;
        std::lock_guard<std::mutex> l(c->ctl);
        reap_finished(c);
        retire(c);
        std::lock_guard<std::mutex> s(c->st.m);
        c->st.session_id = 0;
        reset_account(c->st, "Disconnected");
    } catch (...) {
    }
}

static int friend_command(U3oClient *c, uint16_t cmd, const char *name) {
    try {
        if (!c || !name || !valid_name(name)) return 0;
        std::lock_guard<std::mutex> l(c->ctl);
        if (!c->session) return 0;
        c->session->command(cmd, name);
        return 1;
    } catch (...) {
        return 0;
    }
}
U3O_API int u3o_add_friend(U3oClient *c, const char *name) { return friend_command(c, C_ADD_FRIEND, name); }
U3O_API int u3o_remove_friend(U3oClient *c, const char *name) { return friend_command(c, C_REMOVE_FRIEND, name); }
// The NP ticket of a service ("UP9000-BCUS98123_00" Uncharted 2): u3o_ask_ticket asks RPCN for a new one (1: asked);
// u3o_ticket copies the newest one RPCN gave into out (its size; 0: none yet or it does not fit)
U3O_API int u3o_ask_ticket(U3oClient *c, const char *service) {
    try {
        if (!c || !service || !*service) return 0;
        std::lock_guard<std::mutex> l(c->ctl);
        if (!c->session) return 0;
        c->session->ask_ticket(service);
        return 1;
    } catch (...) {
        return 0;
    }
}
U3O_API int u3o_ticket(U3oClient *c, unsigned char *out, int cap) {
    try {
        if (!c || !out || cap <= 0) return 0;
        std::lock_guard<std::mutex> l(c->ctl);
        std::string t;
        if (!c->session || !c->session->ticket(t) || t.size() > (size_t)cap) return 0;
        memcpy(out, t.data(), t.size());
        const int n = (int)t.size();
        SecureZeroMemory(&t[0], t.size());
        return n;
    } catch (...) {
        return 0;
    }
}

// What the launcher shows when no Community DNS is set: online play and the game-data download need one, and any DNS
// server that answers for the game server will do.
const char *const U3O_DNS_UNREACHABLE = "No Community DNS set";

// game_host / game_port: the name the DNS server must answer and the port tried on the address it gives (empty / 0:
// Uncharted 3's game server)
U3O_API int u3o_check_dns_for(const char *dns, const char *game_host, int game_port) {
    try {
        wsa_init();
        in_addr a{};
        if (!dns || !g_wsa_ok || inet_pton(AF_INET, dns, &a) != 1) return 0;
        uint64_t gen;
        {
            std::lock_guard<std::mutex> s(g_dns.m);
            gen = ++g_dns.gen;
            g_dns.state = "busy"; g_dns.text = "Checking...";
        }
        uint32_t server = a.s_addr;
        const std::string own_host = game_host ? game_host : "";
        std::thread([server, gen, own_host, game_port] {
            std::string host;
            int dport, gport;
            { std::lock_guard<std::mutex> l(g_cfg); host = g_game_host; dport = g_dns_port; gport = g_game_port; }
            if (!own_host.empty()) host = own_host;
            if (game_port > 0) gport = game_port;
            uint32_t ip = 0;
            DnsResult r = dns_query(server, dport, host, &ip);
            std::string state = "error", text;
            if (r == DNS_NOANSWER) text = "No answer from this DNS server";
            else if (r == DNS_NOTFOUND) text = "This DNS server does not know the game server";
            else if (r == DNS_ERROR) text = "Could not ask this DNS server (network error)";
            else {
                state = "ok";
                SOCKET s = connect_to(ip, gport, 4000, nullptr);
                if (s != INVALID_SOCKET) { closesocket(s); text = "Answered: game server found and reachable"; }
                else text = "Answered: game server found, but it does not answer right now";
            }
            std::lock_guard<std::mutex> s(g_dns.m);
            if (g_dns.gen == gen) { g_dns.state = state; g_dns.text = text; }
        }).detach();
        return 1;
    } catch (...) {
        return 0;
    }
}

// the client's state as JSON (with the DNS check's, which is the same for every client)
U3O_API int u3o_poll(U3oClient *c, char *out, int cap) {
    try {
        if (!c) return 0;
        std::string j;
        int relay_state;
        { std::lock_guard<std::mutex> l(c->relay.m); relay_state = c->relay.state; }
        {
            std::lock_guard<std::mutex> d(g_dns.m);
            j = "{\"dns\":{\"state\":" + json_str(g_dns.state) + ",\"text\":" + json_str(g_dns.text) + "},";
        }
        {
            State &g = c->st;
            std::lock_guard<std::mutex> s(g.m);
            j += "\"account\":{\"state\":" + json_str(g.acc_state) + ",\"text\":" + json_str(g.acc_text) +
                 ",\"ended\":" + (g.ended ? "true" : "false") + ",\"name\":" + json_str(g.me) + "},\"friends\":";
            if (!g.signed_in) j += "null";
            else {
                j += "[";
                bool first = true;
                auto add = [&](const std::string &n, const char *st) {
                    if (!first) j += ",";
                    first = false;
                    j += "{\"name\":" + json_str(n) + ",\"state\":\"" + st + "\"}";
                };
                for (auto &n : g.received) add(n, "received");
                for (auto &f : g.friends) add(f.first, f.second ? "online" : "offline");
                for (auto &n : g.sent) if (!g.friends.count(n)) add(n, "sent");
                j += "]";
            }
            j += ",\"ops\":[";
            size_t take = g.ops.size();
            for (size_t i = 0; i < take; i++) {
                if (i) j += ",";
                j += std::string("{\"ok\":") + (g.ops[i].first ? "true" : "false") + ",\"text\":" + json_str(g.ops[i].second) + "}";
            }
            j += "]";
            j += ",\"relay\":" + std::to_string(relay_state) + "}";
            if (out && (int)j.size() < cap) g.ops.erase(g.ops.begin(), g.ops.begin() + take);  // else kept for a bigger buffer
        }
        if (!out || (int)j.size() >= cap) return -(int)j.size() - 1;
        memcpy(out, j.data(), j.size());
        out[j.size()] = 0;
        return (int)j.size();
    } catch (...) {
        return 0;
    }
}

// ends the client's session and relay (the launcher closes); waits for its threads. The client stays usable.
U3O_API void u3o_shutdown(U3oClient *c) {
    try {
        if (!c) return;
        std::vector<Reaper> reapers;
        {
            std::lock_guard<std::mutex> l(c->ctl);
            retire(c);
            reapers.swap(c->reapers);
            std::lock_guard<std::mutex> s(c->st.m);
            c->st.session_id = 0;
            c->st.acc_state = "off"; c->st.acc_text = "Disconnected";
            c->st.signed_in = false;
        }
        for (auto &t : reapers) if (t.thread.joinable()) t.thread.join();
        std::lock_guard<std::mutex> l(c->relay.m);
        relay_close_listener_locked(c->relay);
    } catch (...) {
    }
}

// tests only: rpcn_host / rpcn_port change the default server (for clients made afterwards)
U3O_API void u3o_test_endpoints(const char *rpcn_host, int rpcn_port, const char *game_host, int game_port, int dns_port,
                                int heartbeat_s) {
    std::lock_guard<std::mutex> l(g_cfg);
    if (rpcn_host) g_rpcn_host = rpcn_host;
    if (rpcn_port > 0) g_rpcn_port = rpcn_port;
    if (game_host) g_game_host = game_host;
    if (game_port > 0) g_game_port = game_port;
    if (dns_port > 0) g_dns_port = dns_port;
    if (heartbeat_s > 0) Session::g_heartbeat_s = heartbeat_s;
}
