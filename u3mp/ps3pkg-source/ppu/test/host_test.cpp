// host_test.cpp - unit and loopback tests of the PS3 network layer on a PC (test/build_host.sh).
//   host_test            all offline tests (framing, parsers, NP structures through the hooks, signaling + P2P over
//                        127.0.0.1 against a fake peer)
//   host_test --live     also: TLS to Reloaded's server and the server's greeting (no login)
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "../np_common.h"
#include "../np_matching2.h"
#include "../p2p.h"
#include "../rpcn.h"
#include "../sig.h"
#include "../tls/tls.h"
#include "host_rt.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

static int g_fail, g_pass;
#define CHECK(c)                                                                  \
    do {                                                                          \
        if (c) g_pass++;                                                          \
        else { g_fail++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); }   \
    } while (0)

static int64_t hook(uint32_t nid, std::vector<uint64_t> regs) {
    regs.resize(8, 0);
    int64_t r = 0;
    if (!rt::hook_detail::host_call(nid, regs.data(), &r)) { printf("FAIL: no hook for NID %08x\n", nid); g_fail++; }
    return r;
}
static uint8_t *G(uint32_t a) { return rt_host::gptr(a); }

// ---- the PC client's derivation (online-source/u3_online.cpp, our code), for comparison
namespace pc {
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
void finish(uint64_t *s, uint32_t at, uint8_t *o) { uint8_t *b = (uint8_t *)s; b[at] ^= 6; b[RATE - 1] ^= 0x80; keccak(s); memcpy(o, b, 32); }
void derive(const char *pw, char *out) {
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
}
}  // namespace pc

// ---- fake game functions
static std::mutex g_m;
struct Call { uint64_t a[6]; };
static std::vector<Call> g_mgr, g_basic, g_sig, g_ext;
static uint32_t g_errno_loc;
static uint64_t rec(std::vector<Call> &v, const uint64_t *a, int n) {
    std::lock_guard<std::mutex> l(g_m);
    Call c{};
    for (int i = 0; i < n && i < 6; i++) c.a[i] = a[i];
    v.push_back(c);
    return 0;
}
static uint64_t f_mgr(const uint64_t *a, int n) { return rec(g_mgr, a, n); }
static uint64_t f_basic(const uint64_t *a, int n) { return rec(g_basic, a, n); }
static uint64_t f_sig(const uint64_t *a, int n) { return rec(g_sig, a, n); }
static uint64_t f_ext(const uint64_t *a, int n) { return rec(g_ext, a, n); }
static uint64_t f_errno_loc(const uint64_t *, int) { return g_errno_loc; }
static bool has_event(std::vector<Call> &v, int32_t ev, int idx) {
    std::lock_guard<std::mutex> l(g_m);
    for (auto &c : v) if ((int32_t)c.a[idx] == ev) return true;
    return false;
}

static void set_cfg(const char *user) {
    np::Cfg c;
    std::string t = std::string("user=") + user + "\npassword=pw\nhost=127.0.0.1\nport=1\n";
    np::cfg_parse(&c, t.c_str(), (uint32_t)t.size());
    np::cfg_set(c);
}

// ============================================================================================ tests
static void test_pass_through() {
    np::Cfg none{};
    np::cfg_set(none);
    uint32_t st = rt_host::galloc(4);
    uint32_t before = rt_host::orig_calls(0xa7bff757);
    int64_t r = hook(0xa7bff757, {st});
    CHECK(r == 0x0ddba11 && rt_host::orig_calls(0xa7bff757) == before + 1);
    CHECK(hook(0x9c056962, {2, 6, 0}) == 0x0ddba11);   // P2P socket while inactive: the console's own
}

static void test_cfg() {
    np::Cfg c;
    const char t[] = "# comment\r\nuser = Player_1\r\npassword=secret pw\ntoken=ABCD\nhost=example.org\nport=4000\nregion=gb\n";
    np::cfg_parse(&c, t, sizeof t - 1);
    CHECK(c.active && !strcmp(c.user, "Player_1") && !strcmp(c.password, "secret pw") && !strcmp(c.token, "ABCD"));
    CHECK(!strcmp(c.host, "example.org") && c.port == 4000 && !strcmp(c.region, "gb"));
    np::cfg_parse(&c, "user=a\n", 7);
    CHECK(!c.active);   // too short for an NP ID
    np::cfg_parse(&c, "password=x\n", 11);
    CHECK(!c.active && !strcmp(c.host, RELOADED_SERVER_IP) && c.port == 31313 && c.ip == 0);
    const char t2[] = "user=abc\nip=203.0.113.9\n";   // a documentation address (TEST-NET-3)
    np::cfg_parse(&c, t2, sizeof t2 - 1);
    CHECK(c.active && c.ip == 0xcb007109);
    const char t3[] = "user=Player_1\ndns=10.0.0.53\n";   // the R2 RPCN menu's community DNS server
    np::cfg_parse(&c, t3, sizeof t3 - 1);
    CHECK(c.account && !strcmp(c.dns, "10.0.0.53"));
    const char t4[] = "dns=not-an-address\n";
    np::cfg_parse(&c, t4, sizeof t4 - 1);
    CHECK(!c.account && !c.dns[0]);
    uint32_t ip = 0;
    CHECK(np::parse_ipv4("127.0.0.1", &ip) && ip == 0x7f000001 && !np::parse_ipv4("np.rpcs3.net", &ip) &&
          !np::parse_ipv4("1.2.3", &ip) && !np::parse_ipv4("1.2.3.256", &ip) && !np::parse_ipv4("1.2.3.4.5", &ip));
    uint8_t r1[16] = {}, r2[16] = {};
    CHECK(rt::random_bytes(r1, 16) && rt::random_bytes(r2, 16) && memcmp(r1, r2, 16));
}

static void test_framing_pb() {
    uint8_t b[64], body[3] = {1, 2, 3};
    uint32_t n = rpcn::frame(b, sizeof b, rpcn::T_REQUEST, 27, 0x1122334455667788ull, body, 3);
    const uint8_t want[] = {0, 27, 0, 18, 0, 0, 0, 0x88, 0x77, 0x66, 0x55, 0x44, 0x33, 0x22, 0x11, 1, 2, 3};
    CHECK(n == 18 && !memcmp(b, want, 18));
    uint8_t t; uint16_t c; uint32_t s; uint64_t id;
    rpcn::parse_header(b, &t, &c, &s, &id);
    CHECK(t == 0 && c == 27 && s == 18 && id == 0x1122334455667788ull);
    // the worked example of RPCN-MATCHING2.md 4.4
    uint8_t o[64];
    rpcn::PbOut p;
    p.init(o, sizeof o);
    p.u(1, 65537);
    p.u(3, 10);
    p.wrap(16, 0);
    uint8_t sub[16];
    rpcn::PbOut q;
    q.init(sub, sizeof sub);
    q.wrap(1, 1);
    q.wrap(2, 0);
    q.wrap(3, 0);
    p.bytes(17, sub, q.n);
    const uint8_t ex[] = {0x08, 0x81, 0x80, 0x04, 0x18, 0x0A, 0x82, 0x01, 0x00, 0x8A, 0x01, 0x08,
                          0x0A, 0x02, 0x08, 0x01, 0x12, 0x00, 0x1A, 0x00};
    CHECK(p.n == sizeof ex && !memcmp(o, ex, sizeof ex));
    p.init(o, sizeof o);
    p.wrap(2, 3658);
    CHECK(rpcn::pb_wrapped(o + 2, p.n - 2) == 3658);
    p.init(o, 4);
    p.str(1, "too long");
    CHECK(p.err);
}

static void test_login_and_friends() {
    std::vector<uint8_t> b = {0};
    auto str = [&](const char *s) { b.insert(b.end(), s, s + strlen(s) + 1); };
    auto u32 = [&](uint32_t v) { uint8_t x[4]; rt::put_le32(x, v); b.insert(b.end(), x, x + 4); };
    str("Online Me");
    str("http://avatar");
    { uint8_t x[8]; rt::put_le64(x, 0x0102030405060708ull); b.insert(b.end(), x, x + 8); }
    u32(2);
    str("alice"); b.push_back(1); b.insert(b.end(), (const uint8_t *)"NPWR01216_00", (const uint8_t *)"NPWR01216_00" + 12);
    str("Uncharted 3"); str("In the lobby"); str("hi"); u32(4); b.insert(b.end(), {0xde, 0xad, 0xbe, 0xef});
    str("bob_2"); b.push_back(0); b.insert(b.end(), 12, 0); str(""); str(""); str(""); u32(0);
    u32(0); u32(0);
    rpcn::LoginInfo li;
    CHECK(rpcn::parse_login(b.data(), (uint32_t)b.size(), &li));
    CHECK(!strcmp(li.online_name, "Online Me") && li.user_id == 0x0102030405060708ull);
    CHECK(!strcmp(li.avatar_url, "http://avatar"));
    np::basic_on_login(li.friends, li.friends_len);

    uint32_t cnt = rt_host::galloc(4), npid = rt_host::galloc(36), user = rt_host::galloc(212),
             pres = rt_host::galloc(392);
    CHECK(hook(0xafef640d, {cnt}) == 0 && rt::get_be32(G(cnt)) == 2);
    CHECK(hook(0x04372385, {1, npid}) == 0 && !memcmp(G(npid), "bob_2", 6) && G(npid)[28] == 1);
    CHECK(hook(0x04372385, {2, npid}) == (int32_t)np::BASIC_ERROR_INVALID_ARGUMENT);
    // register NPWR01216 #0 so alice is in context
    uint32_t ctx = rt_host::galloc(12);
    memcpy(G(ctx), "NPWR01216", 9);
    uint32_t handler = rt_host::make_opd(f_basic);
    CHECK(hook(0xbcc09fe7, {ctx, handler, 0x1234}) == 0);
    CHECK(hook(0x32c78a6a, {0, user, pres, 0}) == 0);
    uint8_t *p = G(pres), *u = G(user);
    CHECK(!memcmp(u, "alice", 6) && !memcmp(u + 36, "alice", 6) && u[84] == 0);
    CHECK(!strcmp((char *)p, "Uncharted 3") && !strcmp((char *)p + 128, "In the lobby") && !strcmp((char *)p + 192, "hi"));
    CHECK(rt::get_be32(p + 384) == 4 && !memcmp(p + 256, "\xde\xad\xbe\xef", 4) && rt::get_be32(p + 388) == 2);
    CHECK(hook(0xfd39ae13, {npid, pres, 0}) == 0 && rt::get_be32(G(pres) + 388) == 0);   // bob: offline

    // presence change (11) and a game message (10): events, handler on the frame, then GetEvent
    std::vector<uint8_t> n11;
    auto s11 = [&](const char *s) { n11.insert(n11.end(), s, s + strlen(s) + 1); };
    s11("bob_2"); n11.insert(n11.end(), (const uint8_t *)"NPWR99999_00", (const uint8_t *)"NPWR99999_00" + 12);
    s11("Other game"); s11("busy"); s11(""); n11.insert(n11.end(), {0, 0, 0, 0});
    np::basic_on_notify(rpcn::N_FRIEND_PRESENCE, n11.data(), (uint32_t)n11.size());
    CHECK(hook(0xfd39ae13, {npid, pres, 0}) == 0 && rt::get_be32(G(pres) + 388) == 1);   // out of context

    // MessageDetails {1 com, 3 {1:1}, 4 {}, 8 data}
    uint8_t md[64], msg[96];
    rpcn::PbOut d; d.init(md, sizeof md);
    d.bytes(1, "NPWR01216_00", 12); d.wrap(3, 1); d.wrap(4, 0);
    const uint8_t data[] = {0, 0, 1, 0x0b, 0xaa, 0xbb};   // type 0x10b big-endian + data
    d.bytes(8, data, sizeof data);
    uint32_t mn = 0;
    memcpy(msg, "alice", 6); mn = 6;
    rt::put_le32(msg + mn, d.n); mn += 4;
    memcpy(msg + mn, md, d.n); mn += d.n;
    np::basic_on_notify(rpcn::N_MESSAGE, msg, mn);
    rt_host::run_frame();
    CHECK(has_event(g_basic, 1, 0) && has_event(g_basic, 2, 0));
    { std::lock_guard<std::mutex> l(g_m); CHECK(!g_basic.empty() && g_basic[0].a[3] == 0x1234); }
    uint32_t ev = rt_host::galloc(4), from = rt_host::galloc(212), buf = rt_host::galloc(512), sz = rt_host::galloc(4);
    rt::put_be32(G(sz), 512);
    CHECK(hook(0xe035f7d6, {ev, from, buf, sz}) == 0 && rt::get_be32(G(ev)) == 1 && !memcmp(G(from), "bob_2", 6));
    rt::put_be32(G(sz), 512);
    CHECK(hook(0xe035f7d6, {ev, from, buf, sz}) == 0 && rt::get_be32(G(ev)) == 2 && !memcmp(G(from), "alice", 6));
    CHECK(rt::get_be32(G(sz)) == sizeof data && !memcmp(G(buf), data, sizeof data));
    CHECK(hook(0xe035f7d6, {ev, from, buf, sz}) == (int32_t)np::BASIC_ERROR_NO_EVENT);
    // a message for another title is dropped
    memcpy(msg + 10 + 2, "NPWR00000", 9);
    np::basic_on_notify(rpcn::N_MESSAGE, msg, mn);
    rt_host::run_frame();
    CHECK(hook(0xe035f7d6, {ev, from, buf, sz}) == (int32_t)np::BASIC_ERROR_NO_EVENT);
    // GUI: cancelled
    uint32_t det = rt_host::galloc(40);
    rt::put_be16(G(det) + 8, 3);   // INVITE
    CHECK(hook(0x01fbbc9b, {det, 0}) == 0);
    rt_host::run_frame();
    rt::put_be32(G(sz), 512);
    CHECK(hook(0xe035f7d6, {ev, from, buf, sz}) == 0 && rt::get_be32(G(ev)) == 13);
    { std::lock_guard<std::mutex> l(g_m); CHECK((int32_t)g_basic.back().a[1] == (int32_t)np::BASIC_ERROR_CANCEL); }
    // send while offline
    rt::mem_set(G(npid), 0, 36); memcpy(G(npid), "alice", 5);
    CHECK(hook(0xec0a1fbf, {npid, buf, 4}) == (int32_t)np::BASIC_ERROR_NOT_CONNECTED);
    CHECK(hook(0xec0a1fbf, {npid, buf, 513}) == (int32_t)np::BASIC_ERROR_EXCEEDS_MAX);
    // players history
    CHECK(hook(0x168a3117, {npid, 0}) == 0 && hook(0xa15f35fe, {0, cnt}) == 0 && rt::get_be32(G(cnt)) == 3);   // two from the file
}


// The friend list at RPCN's size: 300 friends in the Login reply, each with the longest presence. The layer keeps
// MAX_FRIENDS (250, np_basic.cpp) and the reply and the list fit the layer's 512 KiB heap with room to spare.
static void test_many_friends() {
    const size_t before = rt_host::heap_in_use();
    std::vector<uint8_t> b;
    auto str = [&](const std::string &s) { b.insert(b.end(), s.c_str(), s.c_str() + s.size() + 1); };
    auto u32 = [&](uint32_t v) { uint8_t x[4]; rt::put_le32(x, v); b.insert(b.end(), x, x + 4); };
    u32(300);
    for (int i = 0; i < 300; i++) {
        char name[17];
        snprintf(name, sizeof name, "friend_%03d", i);
        str(name);
        b.push_back(i % 2);
        b.insert(b.end(), (const uint8_t *)"NPWR01216_00", (const uint8_t *)"NPWR01216_00" + 12);
        str(std::string(127, 't')); str(std::string(63, 's')); str(std::string(63, 'c'));
        u32(128);
        b.insert(b.end(), 128, (uint8_t)i);
    }
    u32(0); u32(0);
    np::basic_on_login(b.data(), (uint32_t)b.size());
    uint32_t cnt = rt_host::galloc(4), npid = rt_host::galloc(36), user = rt_host::galloc(212), pres = rt_host::galloc(392);
    CHECK(hook(0xafef640d, {cnt}) == 0 && rt::get_be32(G(cnt)) == 250);
    CHECK(hook(0x04372385, {249, npid}) == 0 && !memcmp(G(npid), "friend_249", 11));
    CHECK(hook(0x04372385, {250, npid}) == (int32_t)np::BASIC_ERROR_INVALID_ARGUMENT);
    CHECK(hook(0x32c78a6a, {249, user, pres, 0}) == 0 && !memcmp(G(user), "friend_249", 11) &&
          rt::get_be32(G(pres) + 384) == 128 && G(pres)[256] == 249 && strlen((char *)G(pres)) == 127);
    CHECK(rt_host::heap_in_use() == before);   // the list is part of the state taken at start, nothing more is taken
    // what the console would hold at the worst moment: the state, plus the reply's packet while it is read
    const size_t worst = rt_host::heap_in_use() + b.size();
    printf("  250 friends: %zu bytes in use, %zu with the Login reply in memory (heap: %u)\n", rt_host::heap_in_use(), worst, 512u * 1024);
    CHECK(worst < 512u * 1024 / 2);
}

// Players met: the list read at start (main wrote two good names and two bad lines), 50 kept, written a moment after
// the last change, and a friend request for one of them.
static void test_players_met(const std::string &file) {
    uint32_t cnt = rt_host::galloc(4), npid = rt_host::galloc(36);
    auto count = [&] { return hook(0xa15f35fe, {0, cnt}) == 0 ? rt::get_be32(G(cnt)) : 99999u; };
    auto name_at = [&](uint32_t i) { return hook(0xbab91fc9, {0, i, npid}) == 0 ? std::string((char *)G(npid)) : std::string("?"); };
    auto read = [&] {
        std::string t(2048, 0);
        const int32_t n = rt::file_read(file.c_str(), &t[0], 2048);
        t.resize(n > 0 ? (size_t)n : 0);
        return t;
    };
    CHECK(count() == 3 && name_at(0) == "met_one" && name_at(1) == "met_two" && name_at(2) == "alice");
    for (int i = 0; i < 200; i++) rt_host::run_frame();
    CHECK(read() == "met_one\nmet_two\nalice\n");
    for (int i = 0; i < 60; i++) {
        char name[17];
        snprintf(name, sizeof name, "rival_%02d", i);
        rt::mem_set(G(npid), 0, 36);
        memcpy(G(npid), name, strlen(name));
        CHECK(hook(0x168a3117, {npid, 0}) == 0);
    }
    CHECK(count() == 50 && name_at(0) == "rival_10" && name_at(49) == "rival_59");
    CHECK(hook(0xbab91fc9, {0, 50, npid}) == (int32_t)np::BASIC_ERROR_INVALID_ARGUMENT);
    rt_host::run_frame();
    CHECK(read() == "met_one\nmet_two\nalice\n");   // not written on every change
    for (int i = 0; i < 200; i++) rt_host::run_frame();
    const std::string t = read();
    CHECK(t.size() == 50 * 9 && t.compare(0, 9, "rival_10\n") == 0 && t.compare(t.size() - 9, 9, "rival_59\n") == 0);
    // a friend request for a player met: offline here, so the game is told it is not connected (online it goes to RPCN)
    CHECK(hook(0xbab91fc9, {0, 7, npid}) == 0);
    const int32_t r = hook(0x27c69eba, {npid, 0, 0});
    printf("  friend request for %s while offline: %08x\n", (char *)G(npid), (uint32_t)r);
    CHECK(r != 0);
}

static std::vector<uint8_t> make_ticket() {
    std::vector<uint8_t> body;
    auto item = [&](uint16_t type, const void *d, uint16_t len) {
        uint8_t h[4]; rt::put_be16(h, type); rt::put_be16(h + 2, len);
        body.insert(body.end(), h, h + 4);
        body.insert(body.end(), (const uint8_t *)d, (const uint8_t *)d + len);
    };
    uint8_t serial[0x14] = {1, 2, 3}, u32[4], u64[8], t1[8], t2[8], online[0x20] = "TestUser", region[4] = {'b', 'r', 0, 0},
            dom[4] = {'u', 'n', 0, 0}, svc[0x18] = "EP0000-SERVICE";
    item(8, serial, sizeof serial);
    rt::put_be32(u32, 0x100); item(1, u32, 4);
    rt::put_be64(t1, 1000); item(7, t1, 8);
    rt::put_be64(t2, 2000); item(7, t2, 8);
    rt::put_be64(u64, 0xabcdef0123ull); item(2, u64, 8);
    item(4, online, sizeof online);
    item(8, region, 4);
    item(4, dom, 4);
    item(8, svc, sizeof svc);
    rt::put_be32(u32, 0); item(1, u32, 4);
    item(0, nullptr, 0);
    item(0, nullptr, 0);
    std::vector<uint8_t> t(8);
    rt::put_be32(t.data(), 0x21010000);
    std::vector<uint8_t> sec(4);
    rt::put_be16(sec.data(), 0x3000);
    rt::put_be16(sec.data() + 2, (uint16_t)body.size());
    sec.insert(sec.end(), body.begin(), body.end());
    rt::put_be32(t.data() + 4, (uint32_t)sec.size());
    t.insert(t.end(), sec.begin(), sec.end());
    return t;
}

static void test_manager() {
    uint32_t st = rt_host::galloc(4), npid = rt_host::galloc(36);
    CHECK(hook(0xa7bff757, {st}) == 0 && (int32_t)rt::get_be32(G(st)) == 2);   // connecting
    uint32_t cb = rt_host::make_opd(f_mgr);
    CHECK(hook(0xe7dcd3b4, {cb, 0x55}) == 0);
    np::mgr_on_rpcn_state(rpcn::ONLINE, 0);
    rt_host::run_frame();
    CHECK(hook(0xa7bff757, {st}) == 0 && rt::get_be32(G(st)) == 3);
    { std::lock_guard<std::mutex> l(g_m); CHECK(g_mgr.size() == 1 && g_mgr[0].a[0] == 3 && g_mgr[0].a[2] == 0x55); }
    CHECK(hook(0xfe37a7f4, {npid}) == 0 && !memcmp(G(npid), "tester01", 9) && G(npid)[16] == 0 && G(npid)[28] == 1);
    // ticket
    std::vector<uint8_t> t = make_ticket();
    np::mgr_on_ticket(0, t.data(), (uint32_t)t.size());
    rt_host::run_frame();
    { std::lock_guard<std::mutex> l(g_m); CHECK(g_mgr.size() == 2 && g_mgr[1].a[0] == 255 && g_mgr[1].a[1] == t.size()); }
    uint32_t sz = rt_host::galloc(4), buf = rt_host::galloc(1024), prm = rt_host::galloc(256);
    CHECK(hook(0x0968aa36, {0, sz}) == 0 && rt::get_be32(G(sz)) == t.size());
    rt::put_be32(G(sz), 10);
    CHECK(hook(0x0968aa36, {buf, sz}) == (int32_t)np::NP_ERROR_INVALID_ARGUMENT);
    rt::put_be32(G(sz), 1024);
    CHECK(hook(0x0968aa36, {buf, sz}) == 0 && !memcmp(G(buf), t.data(), t.size()));
    CHECK(hook(0x58fa4fcd, {5, prm}) == 0 && !strcmp((char *)G(prm), "TestUser"));
    CHECK(hook(0x58fa4fcd, {4, prm}) == 0 && rt::get_be64(G(prm)) == 0xabcdef0123ull);
    CHECK(hook(0x58fa4fcd, {1, prm}) == 0 && rt::get_be32(G(prm)) == 0x100);
    CHECK(hook(0x58fa4fcd, {3, prm}) == 0 && rt::get_be64(G(prm)) == 2000);
    CHECK(hook(0x58fa4fcd, {11, prm}) == (int32_t)np::NP_ERROR_TICKET_PARAM_NOT_FOUND);
    // region, languages, flags, time
    uint32_t cc = rt_host::galloc(4), lang = rt_host::galloc(4), langs = rt_host::galloc(16), tick = rt_host::galloc(8);
    CHECK(hook(0xb1e0718b, {cc, lang}) == 0 && !memcmp(G(cc), "us", 3) && rt::get_be32(G(lang)) == 1);
    CHECK(hook(0x32200389, {langs}) == 0 && rt::get_be32(G(langs)) == 1 && rt::get_be32(G(langs) + 4) == 0xffffffffu);
    CHECK(hook(0xbdc07fd5, {tick}) == 0);
    uint64_t want = rt::unix_time_us() + 62135596800000000ull, got = rt::get_be64(G(tick));
    CHECK(got <= want && want - got < 5000000);
    CHECK(hook(0x442381f7, {0, 0, 0, 0}) == (int32_t)np::NP_ERROR_INVALID_STATE);
    // lost session: OFFLINE event, status back to "logging in"
    np::mgr_on_rpcn_state(rpcn::CONNECTING, 1);
    rt_host::run_frame();
    { std::lock_guard<std::mutex> l(g_m); CHECK(g_mgr.size() == 3 && (int32_t)g_mgr[2].a[0] == -1); }
    CHECK(hook(0xa7bff757, {st}) == 0 && rt::get_be32(G(st)) == 2);
}

static void test_util() {
    uint32_t res = rt_host::galloc(24), on = rt_host::galloc(20), npid = rt_host::galloc(36);
    CHECK(hook(0xc2ced2b7, {100, 0x10000}) == 0 && hook(0xc880f37d, {}) == 2 && hook(0x432b3cbf, {res}) == 0);
    double up = 2.0e7, down = 1.0e8;
    uint64_t ub, db;
    memcpy(&ub, &up, 8);
    memcpy(&db, &down, 8);
    CHECK(rt::get_be64(G(res)) == ub && rt::get_be64(G(res) + 8) == db && rt::get_be32(G(res) + 16) == 0);
    int32_t title = (int32_t)hook(0xce81c7f0, {rt_host::galloc(12), npid});
    int32_t trans = (int32_t)hook(0xea2e9ffc, {(uint64_t)title});
    CHECK(title > 0 && trans > 0);
    memcpy(G(on), "SomeOne-9", 9);
    CHECK(hook(0x166dcc11, {(uint64_t)trans, on, npid, 0}) == 0 && !memcmp(G(npid), "SomeOne-9", 10) && G(npid)[28] == 1);
    CHECK(hook(0xfb87cf5e, {(uint64_t)trans}) == 0 && hook(0x5de61626, {(uint64_t)title}) == 0);
}

static void test_packets() {
    // notification 12: u32 len + {1 "peer_x", 2 {1 ip4, 2 {1 3658}}}
    uint8_t a[32], m[64], body[80];
    rpcn::PbOut pa; pa.init(a, sizeof a);
    const uint8_t ip[4] = {192, 168, 1, 20};
    pa.bytes(1, ip, 4); pa.wrap(2, 3658);
    rpcn::PbOut pm; pm.init(m, sizeof m);
    pm.str(1, "peer_x"); pm.bytes(2, a, pa.n);
    rt::put_le32(body, pm.n);
    memcpy(body + 4, m, pm.n);
    char npid[17];
    uint32_t pip; uint16_t pport;
    CHECK(rpcn::parse_signaling_helper(body, pm.n + 4, npid, &pip, &pport));
    CHECK(!strcmp(npid, "peer_x") && pip == 0xc0a80114 && pport == 3658);
    // RequestSignalingInfos reply: u8 0 + u32 len + SignalingAddr
    uint8_t r[40] = {0};
    rt::put_le32(r + 1, pa.n);
    memcpy(r + 5, a, pa.n);
    CHECK(rpcn::parse_signaling_infos(r, pa.n + 5, &pip, &pport) && pip == 0xc0a80114 && pport == 3658);
    r[0] = 26;
    CHECK(!rpcn::parse_signaling_infos(r, pa.n + 5, &pip, &pport));
    // signaling packet layout
    uint8_t s[75];
    sig::build(s, sig::S_CONNECT, 0x1122334455667788ull, 7, 0x0a000002, 3658, "tester01");
    CHECK(s[0] == 0 && s[1] == 0 && s[2] == 1 && !memcmp(s + 3, "SIGN", 4) && s[7] == 3 && s[8] == 0);
    CHECK(s[11] == 0x88 && s[18] == 0x11 && s[19] == 7 && s[27] == 2);
    CHECK(s[31] == 10 && s[34] == 2 && s[35] == 0x4a && s[36] == 0x0e && !memcmp(s + 37, "tester01", 9) && s[37 + 28] == 1);
    uint32_t cmd, sip; uint64_t ts, tr; uint16_t sport;
    CHECK(sig::parse(s + 3, 72, &cmd, &ts, &tr, npid, &sip, &sport) && cmd == 2 && ts == 0x1122334455667788ull &&
          tr == 7 && !strcmp(npid, "tester01") && sip == 0x0a000002 && sport == 3658);
    s[3 + 34 + 16] = 1;   // term set: dropped
    CHECK(!sig::parse(s + 3, 72, &cmd, &ts, &tr, npid, &sip, &sport));
    // P2P header: little-endian {dst, src, flags}
    uint8_t h[6];
    p2p::put_header(h, 3233, 1, 1);
    const uint8_t hw[] = {0xa1, 0x0c, 0x01, 0x00, 0x01, 0x00};
    CHECK(!memcmp(h, hw, 6));
}

static void test_password() {
    uint8_t h[32];
    rpcn::sha3_256(nullptr, 0, h);
    const uint8_t e[4] = {0xa7, 0xff, 0xc6, 0xf8};   // SHA3-256("") = a7ffc6f8bf1ed766...
    CHECK(!memcmp(h, e, 4));
    char ours[65], theirs[65];
    rpcn::derive_password("hunter2!", ours);
    pc::derive("hunter2!", theirs);
    CHECK(!strcmp(ours, theirs));
    rpcn::derive_password("0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef", ours);
    CHECK(!strcmp(ours, "0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF"));
}

// ---- loopback: our net thread on UDP 3658.. against a fake peer socket on 127.0.0.1
#ifdef _WIN32
typedef SOCKET Sock;
#else
typedef int Sock;
#endif
static Sock g_peer;
static uint16_t g_peer_port;
static int peer_recv(uint8_t *b, int cap, int ms) {
    fd_set r;
    FD_ZERO(&r);
    FD_SET(g_peer, &r);
    timeval tv{ms / 1000, (ms % 1000) * 1000};
    if (select((int)g_peer + 1, &r, nullptr, nullptr, &tv) <= 0) return -1;
    return (int)recv(g_peer, (char *)b, cap, 0);
}
static void peer_send(const uint8_t *b, int n) {
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_addr.s_addr = htonl(0x7f000001);
    to.sin_port = htons(p2p::port());
    sendto(g_peer, (const char *)b, n, 0, (sockaddr *)&to, sizeof to);
}
// waits for a signaling packet with this command from the layer
static bool peer_wait_sig(uint32_t want, uint64_t *ts_s, uint64_t *ts_r, int ms = 2000) {
    uint8_t b[2048];
    uint64_t end = rt::now_us() + (uint64_t)ms * 1000;
    while (rt::now_us() < end) {
        int n = peer_recv(b, sizeof b, 50);
        if (n != 75 || b[2] != 1) continue;
        uint32_t cmd, ip; uint16_t port; char npid[17];
        uint64_t s, r;
        if (sig::parse(b + 3, 72, &cmd, &s, &r, npid, &ip, &port) && cmd == want) {
            if (ts_s) *ts_s = s;
            if (ts_r) *ts_r = r;
            return true;
        }
    }
    return false;
}
static void peer_sig(uint32_t cmd, uint64_t ts_s, uint64_t ts_r) {
    uint8_t b[75];
    sig::build(b, cmd, ts_s, ts_r, 0x7f000001, p2p::port(), "peer_pc");
    peer_send(b, 75);
}
static bool wait_for(std::vector<Call> &v, int32_t ev, int ms = 2000) {
    uint64_t end = rt::now_us() + (uint64_t)ms * 1000;
    while (rt::now_us() < end) {
        if (has_event(v, ev, 2)) return true;
        rt::sleep_us(5000);
    }
    return false;
}

static void test_loopback() {
    CHECK(p2p::start());
    printf("  layer UDP port %u\n", p2p::port());
    g_peer = socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in me{};
    me.sin_family = AF_INET;
    me.sin_addr.s_addr = htonl(0x7f000001);
    bind(g_peer, (sockaddr *)&me, sizeof me);
    socklen_t l = sizeof me;
    getsockname(g_peer, (sockaddr *)&me, &l);
    g_peer_port = ntohs(me.sin_port);

    uint32_t own = rt_host::galloc(36), ctxp = rt_host::galloc(4), connp = rt_host::galloc(4), pn = rt_host::galloc(36);
    np::npid_write(G(own), "tester01");
    np::npid_write(G(pn), "peer_pc");
    uint32_t h = rt_host::make_opd(f_sig), he = rt_host::make_opd(f_ext);
    CHECK(hook(0x6356082e, {own, h, 0x77, ctxp}) == 0);
    uint32_t ctx = rt::get_be32(G(ctxp));
    CHECK(ctx == 1 && hook(0x50b86d94, {ctx, he, 0x88}) == 0);

    // the peer connects first: CONNECT_ACK with its stamp echoed, then its CONFIRM = "peer activated"
    peer_sig(sig::S_CONNECT, 4242, 0);
    uint64_t ts, tr;
    CHECK(peer_wait_sig(sig::S_CONNECT_ACK, &ts, &tr) && ts == 4242 && tr != 0);
    peer_sig(sig::S_CONFIRM, 999, tr);
    CHECK(wait_for(g_ext, sig::EV_EXT_PEER_ACTIVATED));
    // the game activates it back: CONNECT to the known address, our CONNECT_ACK answer -> ESTABLISHED + MUTUAL
    CHECK(hook(0x60897c38, {ctx, pn, connp}) == 0);
    uint32_t conn = rt::get_be32(G(connp));
    CHECK(conn != 0);
    CHECK(peer_wait_sig(sig::S_CONNECT, &ts, &tr));
    peer_sig(sig::S_CONNECT_ACK, ts, rt::now_us());
    CHECK(peer_wait_sig(sig::S_CONFIRM, nullptr, nullptr));
    CHECK(wait_for(g_sig, sig::EV_ESTABLISHED) && wait_for(g_ext, sig::EV_EXT_MUTUAL_ACTIVATED));
    { std::lock_guard<std::mutex> l2(g_m); CHECK(g_sig[0].a[0] == ctx && g_sig[0].a[1] == conn && g_sig[0].a[4] == 0x77); }
    uint32_t st = rt_host::galloc(4), ad = rt_host::galloc(4), po = rt_host::galloc(2), info = rt_host::galloc(36);
    CHECK(hook(0xca0a2d04, {ctx, conn, st, ad, po}) == 0 && rt::get_be32(G(st)) == 2 &&
          rt::get_be32(G(ad)) == 0x7f000001 && rt::get_be16(G(po)) == g_peer_port);
    CHECK(hook(0x155de760, {ctx, conn, 3, info}) == 0 && !memcmp(G(info), "peer_pc", 8));
    CHECK(hook(0x155de760, {ctx, conn, 4, info}) == 0 && rt::get_be16(G(info) + 4) == g_peer_port);
    CHECK(hook(0x155de760, {ctx, conn, 5, info}) == 0 && rt::get_be32(G(info)) == 0x7f000001 &&
          rt::get_be16(G(info) + 4) == p2p::port());
    uint32_t c2 = rt_host::galloc(4);
    CHECK(hook(0xe853d388, {ctx, pn, c2}) == 0 && rt::get_be32(G(c2)) == conn);
    // PING -> PONG with the stamp echoed
    peer_sig(sig::S_PING, 5555, 0);
    CHECK(peer_wait_sig(sig::S_PONG, &ts, nullptr) && ts == 5555);

    // P2P datagrams on vport 1
    int32_t fd = (int32_t)hook(0x9c056962, {2, 6, 0});
    CHECK(fd >= p2p::VFD_BASE && fd < p2p::VFD_BASE + p2p::VFD_COUNT);
    uint32_t sa = rt_host::galloc(16), sl = rt_host::galloc(4), opt = rt_host::galloc(4), buf = rt_host::galloc(64);
    G(sa)[0] = 16; G(sa)[1] = 2; rt::put_be16(G(sa) + 2, 3658); rt::put_be16(G(sa) + 8, 1);
    CHECK(hook(0xb0a59804, {(uint64_t)fd, sa, 16}) == 0);
    CHECK(hook(0xb0a59804, {(uint64_t)fd, sa, 16}) == -1);
    rt::put_be32(G(opt), 1);
    CHECK(hook(0x88f03575, {(uint64_t)fd, 0xffff, 0x1100, opt, 4}) == 0);
    rt::put_be16(G(sa) + 2, g_peer_port); rt::put_be32(G(sa) + 4, 0x7f000001); rt::put_be16(G(sa) + 8, 1);
    memcpy(G(buf), "hello", 5);
    CHECK(hook(0x9647570b, {(uint64_t)fd, buf, 5, 0, sa, 16}) == 5);
    uint8_t b[256];
    int n = -1;
    for (int k = 0; k < 20 && n != 11; k++) n = peer_recv(b, sizeof b, 100);   // (skip signaling pings)
    CHECK(n == 11 && !memcmp(b, "\x01\x00\x01\x00\x01\x00hello", 11));
    rt::put_be32(G(sl), 16);
    CHECK(hook(0x1f953b9f, {(uint64_t)fd, buf, 64, 0, sa, sl}) == -1 && rt::get_be32(G(g_errno_loc)) == 35);
    const uint8_t in[] = {0x01, 0x00, 0x05, 0x00, 0x01, 0x00, 'w', 'o', 'r', 'l', 'd'};
    peer_send(in, sizeof in);
    // socketpoll mixing a real descriptor (orig) and ours
    uint32_t pf = rt_host::galloc(16);
    rt::put_be32(G(pf), 5); rt::put_be16(G(pf) + 4, 1);
    rt::put_be32(G(pf) + 8, (uint32_t)fd); rt::put_be16(G(pf) + 12, 1);
    rt_host::set_orig(0x051ee3ee, [](const uint64_t *, int) -> uint64_t { return 0; });
    CHECK(hook(0x051ee3ee, {pf, 2, 1000}) == 1 && rt::get_be16(G(pf) + 14) == 1 && rt::get_be16(G(pf) + 6) == 0);
    rt::mem_set(G(sa), 0, 16);
    rt::put_be32(G(sl), 16);
    CHECK(hook(0x1f953b9f, {(uint64_t)fd, buf, 64, 0, sa, sl}) == 5 && !memcmp(G(buf), "world", 5));
    CHECK(G(sa)[0] == 16 && G(sa)[1] == 2 && rt::get_be16(G(sa) + 2) == g_peer_port &&
          rt::get_be32(G(sa) + 4) == 0x7f000001 && rt::get_be16(G(sa) + 8) == 5);
    CHECK(hook(0x13efe7f5, {(uint64_t)fd, sa, sl}) == 0 && rt::get_be16(G(sa) + 8) == 1 && rt::get_be16(G(sa) + 2) == p2p::port());
    // socketselect with only our descriptor: readable after a datagram
    peer_send(in, sizeof in);
    uint32_t rs = rt_host::galloc(128), tv = rt_host::galloc(16);
    rt::put_be32(G(rs) + (fd >> 5) * 4, 1u << (fd & 31));
    rt::put_be64(G(tv), 1);
    CHECK(hook(0x3f09e20a, {(uint64_t)(fd + 1), rs, 0, 0, tv}) == 1 && (rt::get_be32(G(rs) + (fd >> 5) * 4) >> (fd & 31) & 1));
    CHECK(hook(0x6db6e8cd, {(uint64_t)fd}) == 0 && hook(0x6db6e8cd, {(uint64_t)fd}) == -1);
    CHECK(hook(0x6db6e8cd, {5}) == 0x0ddba11);   // a real descriptor: the original

    // terminate: FINISHED to the peer, DEAD (terminated by myself) to the handler, status inactive
    CHECK(hook(0x95c7bba3, {ctx, conn}) == 0);
    CHECK(peer_wait_sig(sig::S_FINISHED, nullptr, nullptr));
    peer_sig(sig::S_FINISHED_ACK, 0, 0);
    CHECK(wait_for(g_sig, sig::EV_DEAD));
    { std::lock_guard<std::mutex> l2(g_m); CHECK((uint32_t)g_sig.back().a[3] == np::SIG_ERROR_TERMINATED_BY_MYSELF); }
    CHECK(hook(0xca0a2d04, {ctx, conn, st, 0, 0}) == 0 && rt::get_be32(G(st)) == 0);
    // the peer finishes a link it activated: PEER_DEACTIVATED
    peer_sig(sig::S_FINISHED, 0, 0);
    CHECK(peer_wait_sig(sig::S_FINISHED_ACK, nullptr, nullptr));
    CHECK(hook(0xa8cf8451, {ctx}) == 0 && hook(0xa8cf8451, {ctx}) == (int32_t)np::SIG_ERROR_CTX_NOT_FOUND);
}

// ---- live: TLS to the RPCN server and its greeting (ServerInfo), no login
// ============================================================================================ Matching2
// An independent proto3 writer (std::vector) for the expected bodies and the fake replies.
namespace ref {
struct W {
    std::vector<uint8_t> b;
    W &v(uint64_t x) { while (x >= 0x80) { b.push_back(uint8_t(x) | 0x80); x >>= 7; } b.push_back(uint8_t(x)); return *this; }
    W &u(uint32_t f, uint64_t x) { if (x) { v(uint64_t(f) << 3); v(x); } return *this; }
    W &by(uint32_t f, const void *p, size_t n) {
        v(uint64_t(f) << 3 | 2); v(n);
        const uint8_t *c = (const uint8_t *)p;
        b.insert(b.end(), c, c + n);
        return *this;
    }
    W &m(uint32_t f, const W &s) { return by(f, s.b.data(), s.b.size()); }
    W &w(uint32_t f, uint32_t x) { W s; s.u(1, x); return m(f, s); }
    W &s(uint32_t f, const char *str) { return by(f, str, strlen(str)); }
};
static const char COM[] = "NPWR00462_00";
std::vector<uint8_t> shape_a(const W &w) {
    std::vector<uint8_t> o(COM, COM + 12);
    uint8_t l[4];
    rt::put_le32(l, (uint32_t)w.b.size());
    o.insert(o.end(), l, l + 4);
    o.insert(o.end(), w.b.begin(), w.b.end());
    return o;
}
// a reply body: error byte + u32 length + message
std::vector<uint8_t> reply(const W &w) {
    std::vector<uint8_t> o = {0, 0, 0, 0, 0};
    rt::put_le32(o.data() + 1, (uint32_t)w.b.size());
    o.insert(o.end(), w.b.begin(), w.b.end());
    return o;
}
W bin(uint16_t id, const void *d, size_t n) { W x; x.w(1, id); if (n) x.by(2, d, n); return x; }
W intattr(uint16_t id, uint32_t num) { W x; x.w(1, id).u(2, num); return x; }
}  // namespace ref

static bool body_is(uint8_t *b, uint32_t n, const std::vector<uint8_t> &want) {
    bool ok = b && n == want.size() && !memcmp(b, want.data(), n);
    if (b && !ok) {
        printf("  body (%u):", n);
        for (uint32_t i = 0; i < n; i++) printf(" %02x", b[i]);
        printf("\n  want (%zu):", want.size());
        for (uint8_t c : want) printf(" %02x", c);
        printf("\n");
    }
    if (b) rt::release(b);
    return ok;
}
static uint32_t gstr(const char *s, uint32_t n) {   // n bytes of s in game memory
    uint32_t a = rt_host::galloc(n + 1);
    memcpy(G(a), s, n);
    return a;
}
static void gbin(uint32_t at, uint16_t id, uint32_t data, uint32_t size) {
    rt::put_be16(G(at), id);
    rt::put_be32(G(at + 4), data);
    rt::put_be32(G(at + 8), size);
}
static void gint(uint32_t at, uint16_t id, uint32_t num) {
    rt::put_be16(G(at), id);
    rt::put_be32(G(at + 4), num);
}
static uint32_t g_mdata;   // the 48-byte member data U2 publishes (0x59)

// U2's CreateJoinRoom request (PORT-MATCHMAKING.md 1.3): name 0x58, ints 0x4C / 0x4E / 0x53, external 0x55,
// member 0x59, team 0, no signaling
static uint32_t u2_create_request() {
    uint32_t req = rt_host::galloc(112);
    rt::put_be32(G(req + m2::CJR_WORLD_ID), 65537);
    rt::put_be32(G(req + m2::CJR_MAX_SLOT), 10);
    rt::put_be32(G(req + m2::CJR_FLAG_ATTR), 0x80000000u);
    uint32_t bi = rt_host::galloc(12), si = rt_host::galloc(24), be = rt_host::galloc(12), mb = rt_host::galloc(12);
    gbin(bi, 0x58, gstr("Me.42", 5), 5);
    gint(si, 0x4c, 0x90001);
    gint(si + 8, 0x4e, 40);
    gint(si + 16, 0x53, 0);
    gbin(be, 0x55, gstr("\x01\x02\x03\x04\x05\x06\x07\x08", 8), 8);
    if (!g_mdata) { g_mdata = rt_host::galloc(48); for (int i = 0; i < 48; i++) G(g_mdata)[i] = (uint8_t)(i * 3); }
    gbin(mb, 0x59, g_mdata, 48);
    rt::put_be32(G(req + m2::CJR_BIN_INTERNAL), bi);
    rt::put_be32(G(req + m2::CJR_BIN_INTERNAL_NUM), 1);
    rt::put_be32(G(req + m2::CJR_SINT), si);
    rt::put_be32(G(req + m2::CJR_SINT_NUM), 3);
    rt::put_be32(G(req + m2::CJR_BIN_EXTERNAL), be);
    rt::put_be32(G(req + m2::CJR_BIN_EXTERNAL_NUM), 1);
    rt::put_be32(G(req + m2::CJR_MEMBER_BIN), mb);
    rt::put_be32(G(req + m2::CJR_MEMBER_BIN_NUM), 1);
    return req;
}
static ref::W u2_create_body() {
    using ref::W;
    W e;
    e.u(1, 65537).u(3, 10).u(4, 0x80000000u);
    e.m(5, ref::bin(0x58, "Me.42", 5));
    e.m(6, ref::intattr(0x4c, 0x90001)).m(6, ref::intattr(0x4e, 40)).m(6, ref::intattr(0x53, 0));
    e.m(8, ref::bin(0x55, "\x01\x02\x03\x04\x05\x06\x07\x08", 8));
    e.m(15, ref::bin(0x59, G(g_mdata), 48));
    e.w(16, 0);
    return e;
}

// A room: me (tester01, member 0x10) and peer_b (0x21, team 1, member data 0x59, avatar), owner `owner`
static ref::W room_data(uint64_t room, uint16_t owner) {
    using ref::W;
    W me_u, b_u, m1, m2_, mbi, rbi, r;
    me_u.s(1, "tester01").s(2, "Tester One");
    b_u.s(1, "peer_b").s(2, "Peer B").s(3, "http://a/b.png");
    m1.m(1, me_u).u(2, 63000000000000000ull).u(3, 0x10).w(4, 0).w(6, 2).u(7, owner == 0x10 ? 0x80000000u : 0);
    mbi.u(1, 63000000000000001ull).m(2, ref::bin(0x59, "\x01\x02\x03", 3));
    m2_.m(1, b_u).u(2, 63000000000000002ull).u(3, 0x21).w(4, 1).w(6, 2).u(7, owner == 0x21 ? 0x80000000u : 0).m(8, mbi);
    rbi.u(1, 5).w(2, 0x10).m(3, ref::bin(0x58, "Room.1", 6));
    r.w(1, 1).u(2, 65537).u(4, room).u(6, 10).m(7, m1).m(7, m2_).w(8, owner).u(10, 0x80000000u).m(11, rbi);
    return r;
}

static bool inside(uint32_t p, uint32_t buf, uint32_t size) { return p >= buf && p < buf + size; }
static uint32_t place(m2::Blob &b) {   // into game memory as GetEventData would
    uint32_t a = rt_host::galloc(b.size + 8);
    m2::blob_place(b, G(a), a);
    return a;
}
static bool all_inside(const m2::Blob &b, uint32_t a) {
    for (uint32_t i = 0; i < b.nrel; i++)
        if (!inside(rt::get_be32(G(a + b.rel[i])), a, b.size)) return false;
    return true;
}
static bool npid_at(uint32_t a, const char *name) {
    char n[17];
    return np::npid_read(G(a), n) && !strcmp(n, name) && G(a)[28] == 1;
}

static void test_m2_bodies() {
    using ref::W;
    const char *com = ref::COM;
    uint8_t cid[12] = {'N', 'P', 'W', 'R', '0', '0', '4', '6', '2', 0, 0, 0};
    char text[13];
    CHECK(m2::com_id_text(cid, text) && !strcmp(text, "NPWR00462_00"));
    cid[10] = 7;
    CHECK(m2::com_id_text(cid, text) && !strcmp(text, "NPWR00462_07"));
    cid[2] = 'w';
    CHECK(!m2::com_id_text(cid, text));
    uint32_t len = 0;
    int32_t err = 0;
    // CreateJoinRoom
    uint32_t req = u2_create_request();
    CHECK(body_is(m2::body_create_join_room(com, req, &len, &err), len, ref::shape_a(u2_create_body())) && !err);
    rt::put_be32(G(req + m2::CJR_MAX_SLOT), 0);
    CHECK(!m2::body_create_join_room(com, req, &len, &err) && err == (int32_t)m2::ERR_INVALID_MAX_SLOT);
    rt::put_be32(G(req + m2::CJR_MAX_SLOT), 10);
    uint32_t si = rt::get_be32(G(req + m2::CJR_SINT));
    rt::put_be16(G(si), 0x60);
    CHECK(!m2::body_create_join_room(com, req, &len, &err) && err == (int32_t)m2::ERR_INVALID_ATTRIBUTE_ID);
    rt::put_be16(G(si), 0x4c);
    uint32_t bi = rt::get_be32(G(req + m2::CJR_BIN_INTERNAL));
    rt::put_be32(G(bi + 8), 300);
    CHECK(!m2::body_create_join_room(com, req, &len, &err) && err == (int32_t)m2::ERR_INVALID_ATTRIBUTE_SIZE);
    rt::put_be32(G(bi + 8), 5);
    // with a mesh signaling option and a password
    uint32_t sop = rt_host::galloc(8), pw = gstr("12345678", 8);
    G(sop)[0] = 1;
    rt::put_be32(G(req + m2::CJR_SIG_OPT), sop);
    rt::put_be32(G(req + m2::CJR_PASSWORD), pw);
    {
        W e = u2_create_body();
        W want;
        want.b.assign(e.b.begin(), e.b.end());
        // fields in number order: 9 (password) goes after 8 and before 15
        W pre, post;
        pre.u(1, 65537).u(3, 10).u(4, 0x80000000u).m(5, ref::bin(0x58, "Me.42", 5));
        pre.m(6, ref::intattr(0x4c, 0x90001)).m(6, ref::intattr(0x4e, 40)).m(6, ref::intattr(0x53, 0));
        pre.m(8, ref::bin(0x55, "\x01\x02\x03\x04\x05\x06\x07\x08", 8)).by(9, "12345678", 8);
        pre.m(15, ref::bin(0x59, G(g_mdata), 48)).w(16, 0);
        W sp;
        sp.w(1, 1).w(2, 0).w(3, 0);
        pre.m(17, sp);
        CHECK(body_is(m2::body_create_join_room(com, req, &len, &err), len, ref::shape_a(pre)));
    }
    rt::put_be32(G(req + m2::CJR_SIG_OPT), 0);
    rt::put_be32(G(req + m2::CJR_PASSWORD), 0);
    // JoinRoom {roomId 7, member data 0x59, team 0}
    uint32_t jr = rt_host::galloc(48), mb = rt_host::galloc(12);
    rt::put_be64(G(jr), 7);
    gbin(mb, 0x59, g_mdata, 48);
    rt::put_be32(G(jr + m2::JR_MEMBER_BIN), mb);
    rt::put_be32(G(jr + m2::JR_MEMBER_BIN_NUM), 1);
    static const uint8_t zero16[16] = {};
    {
        W e, opt;
        opt.by(1, zero16, 16);
        e.u(1, 7).m(4, ref::bin(0x59, G(g_mdata), 48)).m(5, opt).w(6, 0);
        CHECK(body_is(m2::body_join_room(com, jr, &len, &err), len, ref::shape_a(e)));
    }
    // LeaveRoom {roomId 7, optData}
    {
        W e, opt;
        opt.by(1, zero16, 16);
        e.u(1, 7).m(2, opt);
        CHECK(body_is(m2::body_leave_room(com, 7, 0, &len), len, ref::shape_a(e)));
    }
    // SearchRoom as U2's custom game list: option 0x13, world, range {1, 5}, 0x4C EQ, attr 0x55
    uint32_t sr = rt_host::galloc(56), inf = rt_host::galloc(12), at = rt_host::galloc(2);
    rt::put_be32(G(sr + m2::SR_OPTION), 0x13);
    rt::put_be32(G(sr + m2::SR_WORLD_ID), 65537);
    rt::put_be32(G(sr + m2::SR_START), 1);
    rt::put_be32(G(sr + m2::SR_MAX), 5);
    G(inf)[0] = 1;
    gint(inf + 4, 0x4c, 0x90001);
    rt::put_be32(G(sr + m2::SR_INT_FILTER), inf);
    rt::put_be32(G(sr + m2::SR_INT_FILTER_NUM), 1);
    rt::put_be16(G(at), 0x55);
    rt::put_be32(G(sr + m2::SR_ATTR), at);
    rt::put_be32(G(sr + m2::SR_ATTR_NUM), 1);
    {
        W e, f;
        f.w(1, 1).m(2, ref::intattr(0x4c, 0x90001));
        e.u(1, 0x13).u(2, 65537).u(4, 1).u(5, 5).m(8, f).w(10, 0x55);
        CHECK(body_is(m2::body_search_room(com, sr, &len, &err), len, ref::shape_a(e)));
    }
    uint32_t bnf = rt_host::galloc(16);
    G(bnf)[0] = 3;   // LT on a binary attribute: refused (RPCN's search task would panic)
    gbin(bnf + 4, 0x54, gstr("ab", 2), 2);
    rt::put_be32(G(sr + m2::SR_BIN_FILTER), bnf);
    rt::put_be32(G(sr + m2::SR_BIN_FILTER_NUM), 1);
    CHECK(!m2::body_search_room(com, sr, &len, &err) && err == (int32_t)m2::ERR_INVALID_ARGUMENT);
    G(bnf)[0] = 2;
    {
        W e, f, g;
        f.w(1, 1).m(2, ref::intattr(0x4c, 0x90001));
        g.w(1, 2).m(2, ref::bin(0x54, "ab", 2));
        e.u(1, 0x13).u(2, 65537).u(4, 1).u(5, 5).m(8, f).m(9, g).w(10, 0x55);
        CHECK(body_is(m2::body_search_room(com, sr, &len, &err), len, ref::shape_a(e)));
    }
    // SetRoomDataExternal {room 7, 0x53 = 1}
    uint32_t sre = rt_host::galloc(32), ia = rt_host::galloc(8);
    rt::put_be64(G(sre), 7);
    gint(ia, 0x53, 1);
    rt::put_be32(G(sre + m2::SRE_SINT), ia);
    rt::put_be32(G(sre + m2::SRE_SINT_NUM), 1);
    {
        W e;
        e.u(1, 7).m(2, ref::intattr(0x53, 1));
        CHECK(body_is(m2::body_set_room_data_external(com, sre, &len, &err), len, ref::shape_a(e)));
    }
    // SetRoomDataInternal: HostMigrate flags, room name 0x58, password slot mask (packed), HostRank list
    uint32_t sri = rt_host::galloc(48), rb = rt_host::galloc(12), rk = rt_host::galloc(4), mask = rt_host::galloc(8);
    rt::put_be64(G(sri), 7);
    rt::put_be32(G(sri + m2::SRI_FLAG_FILTER), 0x80000000u);
    rt::put_be32(G(sri + m2::SRI_FLAG_ATTR), 0x80000000u);
    gbin(rb, 0x58, gstr("R", 1), 1);
    rt::put_be32(G(sri + m2::SRI_BIN), rb);
    rt::put_be32(G(sri + m2::SRI_BIN_NUM), 1);
    rt::put_be64(G(mask), 0x8000000000000000ull);
    rt::put_be32(G(sri + m2::SRI_PASSWORD_SLOT_MASK), mask);
    rt::put_be16(G(rk), 0x10);
    rt::put_be16(G(rk + 2), 0x21);
    rt::put_be32(G(sri + m2::SRI_OWNER_RANK), rk);
    rt::put_be32(G(sri + m2::SRI_OWNER_RANK_NUM), 2);
    {
        W e, packed;
        packed.v(0x8000000000000000ull);
        e.u(1, 7).u(2, 0x80000000u).u(3, 0x80000000u).m(4, ref::bin(0x58, "R", 1)).by(6, packed.b.data(), packed.b.size());
        e.w(7, 0x10).w(7, 0x21);
        CHECK(body_is(m2::body_set_room_data_internal(com, sri, &len, &err), len, ref::shape_a(e)));
    }
    // SetRoomMemberDataInternal {room 7, member 0 (me), team 0, 0x59}
    uint32_t smi = rt_host::galloc(32);
    rt::put_be64(G(smi), 7);
    rt::put_be32(G(smi + m2::SMI_BIN), mb);
    rt::put_be32(G(smi + m2::SMI_BIN_NUM), 1);
    {
        W e;
        e.u(1, 7).w(2, 0).w(3, 0).m(4, ref::bin(0x59, G(g_mdata), 48));
        CHECK(body_is(m2::body_set_room_member_data_internal(com, smi, &len, &err), len, ref::shape_a(e)));
    }
    rt::put_be32(G(smi + m2::SMI_BIN_NUM), 0);
    CHECK(!m2::body_set_room_member_data_internal(com, smi, &len, &err) && err == (int32_t)m2::ERR_INVALID_ARGUMENT);
    // GetRoomDataInternal {room 7}; shape B bodies
    { W e; e.u(1, 7); CHECK(body_is(m2::body_get_room_data_internal(com, 7, &len), len, ref::shape_a(e))); }
    std::vector<uint8_t> raw(com, com + 12);
    CHECK(body_is(m2::body_raw(com, 0, 0, &len), len, raw));
    raw.push_back(1); raw.push_back(0);
    CHECK(body_is(m2::body_raw(com, 1, 2, &len), len, raw));
    raw.resize(12);
    raw.insert(raw.end(), {0x2a, 0, 0, 0, 0, 0, 0, 0});
    CHECK(body_is(m2::body_raw(com, 42, 8, &len), len, raw));
}

static void test_m2_event_data() {
    using ref::W;
    m2::Who w{"tester01", 3};
    // CreateJoinRoom / JoinRoom response
    W resp;
    resp.m(1, room_data(42, 0x10));
    m2::Blob b;
    m2::RoomFacts f;
    CHECK(m2::ev_join_room(resp.b.data(), (uint32_t)resp.b.size(), w, &b, &f));
    CHECK(f.room == 42 && f.me == 0x10 && f.owner == 0x10);
    uint32_t a = place(b);
    CHECK(all_inside(b, a) && b.size % 8 == 0);
    uint32_t r = rt::get_be32(G(a));
    CHECK(r == a + 8);
    CHECK(rt::get_be16(G(r + m2::RDI_SERVER_ID)) == 1 && rt::get_be32(G(r + m2::RDI_WORLD_ID)) == 65537 &&
          rt::get_be64(G(r + m2::RDI_ROOM_ID)) == 42 && rt::get_be32(G(r + m2::RDI_MAX_SLOT)) == 10 &&
          rt::get_be32(G(r + m2::RDI_FLAG_ATTR)) == 0x80000000u);
    uint32_t m1 = rt::get_be32(G(r + m2::RDI_MEMBERS));
    CHECK(rt::get_be32(G(r + m2::RDI_MEMBERS_NUM)) == 2 && rt::get_be32(G(r + m2::RDI_ME)) == m1 &&
          rt::get_be32(G(r + m2::RDI_OWNER)) == m1 && m1 % 8 == 0);
    uint32_t mm2 = rt::get_be32(G(m1 + m2::MDI_NEXT));
    CHECK(mm2 == m1 + m2::MDI_SIZE && rt::get_be32(G(mm2 + m2::MDI_NEXT)) == 0);
    CHECK(npid_at(m1 + m2::MDI_USER, "tester01") && rt::get_be16(G(m1 + m2::MDI_MEMBER_ID)) == 0x10 &&
          rt::get_be64(G(m1 + m2::MDI_JOIN_DATE)) == 63000000000000000ull && G(m1 + m2::MDI_NAT_TYPE)[0] == 2 &&
          rt::get_be32(G(m1 + m2::MDI_FLAG_ATTR)) == 0x80000000u && rt::get_be32(G(m1 + m2::MDI_BIN)) == 0);
    uint32_t on = rt::get_be32(G(m1 + m2::MDI_USER + m2::UI2_ONLINE_NAME));
    uint32_t av1 = rt::get_be32(G(m1 + m2::MDI_USER + m2::UI2_AVATAR_URL));   // none from RPCN: an empty one
    CHECK(on && !strcmp((const char *)G(on), "Tester One") && av1 && G(av1)[0] == 0);
    uint32_t av = rt::get_be32(G(mm2 + m2::MDI_USER + m2::UI2_AVATAR_URL));
    CHECK(npid_at(mm2 + m2::MDI_USER, "peer_b") && G(mm2 + m2::MDI_TEAM_ID)[0] == 1 && av &&
          !strcmp((const char *)G(av), "http://a/b.png"));
    uint32_t mbe = rt::get_be32(G(mm2 + m2::MDI_BIN));
    CHECK(mbe && rt::get_be32(G(mm2 + m2::MDI_BIN_NUM)) == 1 && rt::get_be64(G(mbe)) == 63000000000000001ull &&
          rt::get_be16(G(mbe + m2::MBI_DATA)) == 0x59 && rt::get_be32(G(mbe + m2::MBI_DATA + 8)) == 3);
    uint32_t md = rt::get_be32(G(mbe + m2::MBI_DATA + 4));
    CHECK(md && !memcmp(G(md), "\x01\x02\x03", 3));
    uint32_t rbe = rt::get_be32(G(r + m2::RDI_BIN));
    CHECK(rbe && rt::get_be32(G(r + m2::RDI_BIN_NUM)) == 1 && rt::get_be64(G(rbe)) == 5 &&
          rt::get_be16(G(rbe + m2::RBI_MEMBER)) == 0x10 && rt::get_be16(G(rbe + m2::RBI_DATA)) == 0x58 &&
          rt::get_be32(G(rbe + m2::RBI_DATA + 8)) == 6 && !memcmp(G(rt::get_be32(G(rbe + m2::RBI_DATA + 4))), "Room.1", 6));
    m2::blob_free(&b);
    // without the online-name / avatar option no names are given
    m2::Who w0{"tester01", 0};
    CHECK(m2::ev_join_room(resp.b.data(), (uint32_t)resp.b.size(), w0, &b, &f));
    a = place(b);
    r = rt::get_be32(G(a));
    m1 = rt::get_be32(G(r + m2::RDI_MEMBERS));
    CHECK(!rt::get_be32(G(m1 + m2::MDI_USER + m2::UI2_ONLINE_NAME)));
    m2::blob_free(&b);
    // SearchRoom response: two rooms
    W owner, ext1, ext2, srr;
    owner.s(1, "peer_b").s(2, "Peer B");
    ext1.w(1, 1).u(2, 65537).w(3, 10).u(6, 42).w(7, 8).w(8, 10).w(10, 2).m(12, owner);
    ext1.m(15, ref::intattr(0x4c, 0x90001)).m(17, ref::bin(0x55, "\x01\x02\x03\x04\x05\x06\x07\x08", 8));
    ext2.w(1, 1).u(2, 65537).u(6, 43).w(10, 1);
    srr.u(1, 1).u(2, 2).m(3, ext1).m(3, ext2);
    CHECK(m2::ev_search_room(srr.b.data(), (uint32_t)srr.b.size(), w, &b));
    a = place(b);
    CHECK(all_inside(b, a) && rt::get_be32(G(a)) == 1 && rt::get_be32(G(a + 4)) == 2 && rt::get_be32(G(a + 8)) == 2);
    uint32_t e1 = rt::get_be32(G(a + 12)), e2 = e1 ? rt::get_be32(G(e1 + m2::RDE_NEXT)) : 0;
    CHECK(e1 && e2 && rt::get_be32(G(e2 + m2::RDE_NEXT)) == 0);
    CHECK(rt::get_be64(G(e1 + m2::RDE_ROOM_ID)) == 42 && rt::get_be64(G(e2 + m2::RDE_ROOM_ID)) == 43 &&
          rt::get_be16(G(e1 + m2::RDE_SERVER_ID)) == 1 && rt::get_be32(G(e1 + m2::RDE_WORLD_ID)) == 65537 &&
          rt::get_be16(G(e1 + m2::RDE_PUBLIC_SLOTS)) == 10 && rt::get_be16(G(e1 + m2::RDE_OPEN_PUBLIC_SLOTS)) == 8 &&
          rt::get_be16(G(e1 + m2::RDE_MAX_SLOT)) == 10 && rt::get_be16(G(e1 + m2::RDE_CUR_MEMBERS)) == 2);
    uint32_t ow = rt::get_be32(G(e1 + m2::RDE_OWNER));
    CHECK(ow && npid_at(ow, "peer_b") && !strcmp((const char *)G(rt::get_be32(G(ow + m2::UI2_ONLINE_NAME))), "Peer B"));
    uint32_t ints = rt::get_be32(G(e1 + m2::RDE_INT)), bins = rt::get_be32(G(e1 + m2::RDE_BIN));
    CHECK(rt::get_be32(G(e1 + m2::RDE_INT_NUM)) == 1 && rt::get_be16(G(ints)) == 0x4c && rt::get_be32(G(ints + 4)) == 0x90001);
    CHECK(rt::get_be32(G(e1 + m2::RDE_BIN_NUM)) == 1 && rt::get_be16(G(bins)) == 0x55 && rt::get_be32(G(bins + 8)) == 8 &&
          G(rt::get_be32(G(bins + 4)))[7] == 8);
    CHECK(!rt::get_be32(G(e2 + m2::RDE_OWNER)) && !rt::get_be32(G(e2 + m2::RDE_INT_NUM)));
    m2::blob_free(&b);
    // world list (raw: u32 count + ids)
    uint8_t wl[12];
    rt::put_le32(wl, 2); rt::put_le32(wl + 4, 65537); rt::put_le32(wl + 8, 65538);
    CHECK(m2::ev_world_list(wl, 12, &b));
    a = place(b);
    uint32_t wp = rt::get_be32(G(a));
    CHECK(rt::get_be32(G(a + 4)) == 2 && rt::get_be32(G(wp)) == 65537 && rt::get_be32(G(wp + m2::WORLD_SIZE)) == 65538);
    m2::blob_free(&b);
    CHECK(!m2::ev_world_list(wl, 8, &b));   // count larger than the data
    // member external list
    W mx, mxl, bu;
    bu.s(1, "peer_b").s(2, "Peer B");
    mx.m(1, bu).u(2, 77).w(3, 2);
    mxl.m(1, mx);
    CHECK(m2::ev_member_ext_list(mxl.b.data(), (uint32_t)mxl.b.size(), w, &b));
    a = place(b);
    uint32_t x1 = rt::get_be32(G(a));
    CHECK(rt::get_be32(G(a + 4)) == 1 && npid_at(x1 + m2::MDE_USER, "peer_b") && rt::get_be64(G(x1 + m2::MDE_JOIN_DATE)) == 77 &&
          G(x1 + m2::MDE_ROLE)[0] == 2 && !rt::get_be32(G(x1 + m2::MDE_NEXT)));
    m2::blob_free(&b);
    // ping info
    W pi;
    pi.w(1, 1).u(2, 65537).u(3, 42).u(4, 20000);
    CHECK(m2::ev_ping_info(pi.b.data(), (uint32_t)pi.b.size(), &b));
    a = place(b);
    CHECK(b.size == m2::PING_INFO_SIZE && rt::get_be16(G(a)) == 1 && rt::get_be32(G(a + 4)) == 65537 && rt::get_be64(G(a + 8)) == 42 &&
          rt::get_be32(G(a + 16)) == 20000);
    m2::blob_free(&b);
    // server info, leave, owner change
    CHECK(m2::ev_server_info(3, 1, &b));
    a = place(b);
    CHECK(rt::get_be16(G(a)) == 3 && G(a)[2] == 1);
    m2::blob_free(&b);
    CHECK(m2::ev_leave_room(42, &b));
    a = place(b);
    CHECK(rt::get_be64(G(a)) == 42);
    m2::blob_free(&b);
    CHECK(m2::ev_owner_update(0x21, 0x10, 1, &b));
    a = place(b);
    CHECK(rt::get_be16(G(a)) == 0x21 && rt::get_be16(G(a + 2)) == 0x10 && G(a + 4)[0] == 1 && b.size == 32);
    m2::blob_free(&b);
    CHECK(m2::server_error(15, 16) == (int32_t)m2::SRV_ROOM_FULL && m2::server_error(16, 26) == (int32_t)m2::SRV_NO_SUCH_ROOM &&
          m2::server_error(23, 26) == (int32_t)m2::SRV_NO_SUCH_USER && m2::server_error(14, 14) == (int32_t)m2::SRV_NO_SUCH_ROOM &&
          m2::server_error(14, 33) == (int32_t)m2::SRV_SERVICE_UNAVAILABLE && m2::server_error(14, 0) == 0);
}

// notification bodies as RPCN frames them
static std::vector<uint8_t> notif(uint16_t type, uint64_t room, uint16_t src, const ref::W &w) {
    std::vector<uint8_t> o;
    uint8_t x[8];
    if (type != 0) { rt::put_le64(x, room); o.insert(o.end(), x, x + 8); }
    if (type == 9) { rt::put_le16(x, src); o.insert(o.end(), x, x + 2); }
    rt::put_le32(x, (uint32_t)w.b.size());
    o.insert(o.end(), x, x + 4);
    o.insert(o.end(), w.b.begin(), w.b.end());
    return o;
}
static ref::W member_b(uint32_t team) {
    using ref::W;
    W b_u, mbi, m;
    b_u.s(1, "peer_b").s(2, "Peer B");
    mbi.u(1, 9).m(2, ref::bin(0x59, "\x0a\x0b", 2));
    m.m(1, b_u).u(2, 63000000000000002ull).u(3, 0x21).w(4, team).w(6, 2).m(8, mbi);
    return m;
}

static void test_m2_notifications() {
    using ref::W;
    m2::Who w{"tester01", 3};
    m2::Blob b;
    uint64_t room;
    uint16_t src, member;
    const uint8_t *pb;
    uint32_t pn;
    // 0: UserJoinedRoom
    W ui, nj, opt;
    opt.by(1, "0123456789abcdef", 16).u(2, 16);
    ui.m(1, member_b(1)).w(2, 0).m(3, opt);
    nj.u(1, 42).m(2, ui);
    std::vector<uint8_t> n0 = notif(0, 0, 0, nj);
    CHECK(m2::notify_split(0, n0.data(), (uint32_t)n0.size(), &room, &src, &pb, &pn) && room == 42);
    CHECK(m2::ev_member_update(pb, pn, w, &b, &member) && member == 0x21);
    uint32_t a = place(b);
    uint32_t m = rt::get_be32(G(a + m2::MUI_MEMBER));
    CHECK(all_inside(b, a) && npid_at(m + m2::MDI_USER, "peer_b") && G(a + m2::MUI_CAUSE)[0] == 0 &&
          !memcmp(G(a + m2::MUI_OPT), "0123456789abcdef", 16) && rt::get_be32(G(a + m2::MUI_OPT + 16)) == 16);
    m2::blob_free(&b);
    // 1: UserLeftRoom, cause LeaveAction
    W ul;
    ul.m(1, member_b(1)).w(2, 1);
    std::vector<uint8_t> n1 = notif(1, 42, 0, ul);
    CHECK(m2::notify_split(1, n1.data(), (uint32_t)n1.size(), &room, &src, &pb, &pn) && room == 42);
    CHECK(m2::ev_member_update(pb, pn, w, &b, &member) && member == 0x21);
    a = place(b);
    CHECK(G(a + m2::MUI_CAUSE)[0] == 1);
    m2::blob_free(&b);
    CHECK(!m2::notify_split(1, n1.data(), 6, &room, &src, &pb, &pn));   // cut short
    // 2: RoomDestroyed
    W ru;
    ru.w(1, 5).u(2, 0x80022b13u);
    std::vector<uint8_t> n2 = notif(2, 42, 0, ru);
    CHECK(m2::notify_split(2, n2.data(), (uint32_t)n2.size(), &room, &src, &pb, &pn) && m2::ev_room_update(pb, pn, &b));
    a = place(b);
    CHECK(G(a + m2::RUI_CAUSE)[0] == 5 && rt::get_be32(G(a + m2::RUI_ERROR)) == 0x80022b13u);
    m2::blob_free(&b);
    // 3: UpdatedRoomDataInternal: flag changed, bin 0x58 changed
    W rdu;
    rdu.m(1, room_data(42, 0x21)).u(2, 0x10000000u).w(5, 0x58);
    std::vector<uint8_t> n3 = notif(3, 42, 0, rdu);
    m2::RoomFacts f;
    CHECK(m2::notify_split(3, n3.data(), (uint32_t)n3.size(), &room, &src, &pb, &pn) &&
          m2::ev_room_data_internal_update(pb, pn, w, &b, &f) && f.owner == 0x21 && f.me == 0x10);
    a = place(b);
    uint32_t r = rt::get_be32(G(a + m2::RDU_ROOM));
    CHECK(all_inside(b, a) && rt::get_be64(G(r + m2::RDI_ROOM_ID)) == 42 &&
          rt::get_be32(G(a + m2::RDU_NEW_FLAG)) == r + m2::RDI_FLAG_ATTR &&
          rt::get_be32(G(rt::get_be32(G(a + m2::RDU_PREV_FLAG)))) == 0x10000000u &&
          rt::get_be32(G(a + m2::RDU_NEW_MASK)) == r + m2::RDI_PASSWORD_SLOT_MASK && rt::get_be32(G(a + m2::RDU_BIN_NUM)) == 1);
    uint32_t ch = rt::get_be32(G(a + m2::RDU_BIN));
    CHECK(ch && rt::get_be32(G(ch)) == rt::get_be32(G(r + m2::RDI_BIN)) &&
          rt::get_be32(G(r + m2::RDI_OWNER)) == rt::get_be32(G(r + m2::RDI_MEMBERS)) + m2::MDI_SIZE);
    m2::blob_free(&b);
    // 4: UpdatedRoomMemberDataInternal: team 1 -> 2, 0x59 changed
    W mdu;
    mdu.m(1, member_b(2)).u(2, 0).w(3, 1).w(4, 0x59);
    std::vector<uint8_t> n4 = notif(4, 42, 0, mdu);
    CHECK(m2::notify_split(4, n4.data(), (uint32_t)n4.size(), &room, &src, &pb, &pn) &&
          m2::ev_member_data_internal_update(pb, pn, w, &b));
    a = place(b);
    m = rt::get_be32(G(a + m2::MDU_MEMBER));
    CHECK(all_inside(b, a) && rt::get_be32(G(a + m2::MDU_NEW_TEAM)) == m + m2::MDI_TEAM_ID && G(m + m2::MDI_TEAM_ID)[0] == 2 &&
          rt::get_be32(G(a + m2::MDU_NEW_FLAG)) == m + m2::MDI_FLAG_ATTR && rt::get_be32(G(a + m2::MDU_BIN_NUM)) == 1 &&
          rt::get_be32(G(rt::get_be32(G(a + m2::MDU_BIN)))) == rt::get_be32(G(m + m2::MDI_BIN)));
    m2::blob_free(&b);
    // 9: RoomMessageReceived, broadcast from 0x21
    W mi, su;
    su.s(1, "peer_b");
    mi.w(2, 1).m(4, su).by(5, "hi", 2);
    std::vector<uint8_t> n9 = notif(9, 42, 0x21, mi);
    CHECK(m2::notify_split(9, n9.data(), (uint32_t)n9.size(), &room, &src, &pb, &pn) && room == 42 && src == 0x21 &&
          m2::ev_room_message(pb, pn, w, &b));
    a = place(b);
    CHECK(G(a + m2::MSG_CAST)[0] == 1 && npid_at(rt::get_be32(G(a + m2::MSG_SRC)), "peer_b") &&
          rt::get_be32(G(a + m2::MSG_LEN)) == 2 && !memcmp(G(rt::get_be32(G(a + m2::MSG_DATA))), "hi", 2));
    m2::blob_free(&b);
    // multicast to two members
    W mc;
    mc.w(2, 3).w(3, 0x10).w(3, 0x21).by(5, "x", 1);
    CHECK(m2::ev_room_message(mc.b.data(), (uint32_t)mc.b.size(), w, &b));
    a = place(b);
    uint32_t dst = rt::get_be32(G(a + m2::MSG_DST));
    uint32_t d = dst ? rt::get_be32(G(dst + m2::DST_TARGET)) : 0;
    CHECK(dst && d && rt::get_be32(G(dst + m2::DST_NUM)) == 2 && rt::get_be16(G(d)) == 0x10 && rt::get_be16(G(d + 2)) == 0x21);
    m2::blob_free(&b);
}

// ---- the hooks with a fake RPCN
struct Sent { uint16_t cmd; uint32_t cookie; std::vector<uint8_t> body; };
static std::vector<Sent> g_sent;
static int g_fake_state = rpcn::ONLINE;
static bool fake_send(uint16_t cmd, uint8_t *b, uint32_t n, uint32_t cookie) {
    g_sent.push_back(Sent{cmd, cookie, std::vector<uint8_t>(b, b + n)});
    rt::release(b);
    return true;
}
static int fake_state() { return g_fake_state; }
struct Call8 { uint64_t a[8]; };
static std::vector<Call8> g_m2ctx, g_m2req, g_m2room, g_m2msg;
static uint64_t rec8(std::vector<Call8> &v, const uint64_t *a, int n) {
    Call8 c{};
    for (int i = 0; i < n && i < 8; i++) c.a[i] = a[i];
    v.push_back(c);
    return 0;
}
static uint64_t f_m2ctx(const uint64_t *a, int n) { return rec8(g_m2ctx, a, n); }
static uint64_t f_m2req(const uint64_t *a, int n) { return rec8(g_m2req, a, n); }
static uint64_t f_m2room(const uint64_t *a, int n) { return rec8(g_m2room, a, n); }
static uint64_t f_m2msg(const uint64_t *a, int n) { return rec8(g_m2msg, a, n); }
static void reply_to(const Sent &s, const std::vector<uint8_t> &body) {
    np::m2_on_reply(s.cmd, s.cookie, body.data(), (uint32_t)body.size());
}

static void test_m2_flow() {
    using ref::W;
    const int32_t NOT_STARTED = (int32_t)m2::ERR_CONTEXT_NOT_STARTED;
    m2::set_transport(fake_send, fake_state);
    np::m2_init();
    uint32_t buf = rt_host::galloc(4096);
    // before Init2 GetEventData / ClearEventData are the system's (Uncharted 3 imports them)
    uint32_t before = rt_host::orig_calls(0x3c00c9d4);
    CHECK(hook(0x3c00c9d4, {1, 1, buf, 16}) == 0x0ddba11 && rt_host::orig_calls(0x3c00c9d4) == before + 1);
    CHECK(hook(0xaa6c2c43, {1, 1}) == 0x0ddba11);
    size_t heap0 = rt_host::heap_in_use();
    CHECK(hook(0xf4babd3f, {0, 0, 0}) == 0 && hook(0xf4babd3f, {0, 0, 0}) == (int32_t)m2::ERR_ALREADY_INITIALIZED);
    uint32_t cid = gstr("NPWR00462", 9);
    rt_host::galloc(3);
    uint32_t npid = rt_host::galloc(36), ctxp = rt_host::galloc(4);
    np::npid_write(G(npid), "tester01");
    CHECK(hook(0x9cbce3f2, {npid, cid, 0, ctxp, 3}) == 0);
    uint64_t ctx = rt::get_be16(G(ctxp));
    CHECK(ctx == 1);
    CHECK(hook(0x748029a2, {ctx, rt_host::make_opd(f_m2ctx), 0x11}) == 0);
    CHECK(hook(0xdcb6b27d, {ctx, rt_host::make_opd(f_m2room), 0x22}) == 0);
    CHECK(hook(0xfee11e72, {ctx, rt_host::make_opd(f_m2msg), 0x33}) == 0);
    uint32_t opt = rt_host::galloc(16), idp = rt_host::galloc(4);
    rt::put_be32(G(opt + m2::OPT_CB), rt_host::make_opd(f_m2req));
    rt::put_be32(G(opt + m2::OPT_ARG), 0x44);
    rt::put_be32(G(opt + m2::OPT_TIMEOUT), 20000000);
    CHECK(hook(0xdb87b088, {ctx, opt}) == 0);
    uint32_t ids = rt_host::galloc(16);
    CHECK(hook(0x8e5cfe9f, {ctx, ids, 8}) == NOT_STARTED);
    // start: waits for RPCN, asks for the server list, then Start
    g_fake_state = rpcn::CONNECTING;
    CHECK(hook(0x6ba4c668, {ctx, 10000000}) == 0 && hook(0x6ba4c668, {ctx, 10000000}) == (int32_t)m2::ERR_CONTEXT_ALREADY_STARTED);
    rt_host::run_frame();
    CHECK(g_sent.empty() && g_m2ctx.empty());
    g_fake_state = rpcn::ONLINE;
    rt_host::run_frame();
    CHECK(g_sent.size() == 1 && g_sent[0].cmd == 12 && g_sent[0].body == std::vector<uint8_t>(ref::COM, ref::COM + 12));
    reply_to(g_sent[0], {0, 1, 0, 1, 0});
    rt_host::run_frame();
    CHECK(g_m2ctx.size() == 1 && g_m2ctx[0].a[0] == 1 && g_m2ctx[0].a[1] == 0x6f02 && g_m2ctx[0].a[2] == 11 &&
          g_m2ctx[0].a[3] == 0 && g_m2ctx[0].a[4] == 0x11);
    CHECK(hook(0x8e5cfe9f, {ctx, ids, 8}) == 1 && rt::get_be16(G(ids)) == 1);
    // GetServerInfo (local)
    uint32_t sreq = rt_host::galloc(4);
    rt::put_be16(G(sreq), 1);
    CHECK(hook(0x3457c0db, {ctx, sreq, 0, idp}) == 0);
    uint32_t id1 = rt::get_be32(G(idp));
    rt_host::run_frame();
    CHECK(g_m2req.size() == 1 && g_m2req[0].a[1] == id1 && g_m2req[0].a[2] == 1 && g_m2req[0].a[4] == 0 &&
          g_m2req[0].a[5] == 8 && g_m2req[0].a[6] == 0x44);
    uint64_t key = g_m2req[0].a[3];
    CHECK(hook(0x3c00c9d4, {ctx, key, buf, 4}) == (int32_t)m2::ERR_INSUFFICIENT_BUFFER);
    CHECK(hook(0x3c00c9d4, {ctx, key, buf, 64}) == 8 && rt::get_be16(G(buf)) == 1 && G(buf)[2] == 1);
    CHECK(hook(0x3c00c9d4, {ctx, key, buf, 64}) == (int32_t)m2::ERR_EVENT_DATA_NOT_FOUND);
    rt::put_be16(G(sreq), 9);
    CHECK(hook(0x3457c0db, {ctx, sreq, 0, idp}) == 0);
    rt_host::run_frame();
    CHECK(g_m2req.size() == 2 && (int32_t)g_m2req[1].a[4] == (int32_t)m2::ERR_SERVER_NOT_FOUND && g_m2req[1].a[5] == 0);
    // GetWorldInfoList: only for a listed server (RPCN closes the session otherwise)
    CHECK(hook(0x05bf2fbd, {ctx, sreq, 0, idp}) == (int32_t)m2::ERR_SERVER_NOT_FOUND && g_sent.size() == 1);
    rt::put_be16(G(sreq), 1);
    CHECK(hook(0x05bf2fbd, {ctx, sreq, 0, idp}) == 0 && g_sent.size() == 2 && g_sent[1].cmd == 13 &&
          g_sent[1].body.size() == 14 && g_sent[1].body[12] == 1 && g_sent[1].body[13] == 0);
    reply_to(g_sent[1], {0, 1, 0, 0, 0, 1, 0, 1, 0});
    rt_host::run_frame();
    CHECK(g_m2req.size() == 3 && g_m2req[2].a[2] == 2 && g_m2req[2].a[4] == 0);
    CHECK(hook(0x3c00c9d4, {ctx, g_m2req[2].a[3], buf, 4096}) > 0 && rt::get_be32(G(buf + 4)) == 1 &&
          rt::get_be32(G(rt::get_be32(G(buf)))) == 65537);
    // CreateJoinRoom
    uint32_t creq = u2_create_request();
    CHECK(hook(0xe7a3bc7a, {ctx, creq, 0, idp}) == 0 && g_sent.size() == 3 && g_sent[2].cmd == 14 &&
          g_sent[2].body == ref::shape_a(u2_create_body()));
    W cr;
    cr.m(1, room_data(42, 0x10));
    reply_to(g_sent[2], ref::reply(cr));
    rt_host::run_frame();
    CHECK(g_m2req.size() == 4 && g_m2req[3].a[2] == 0x101 && g_m2req[3].a[4] == 0);
    int64_t got = hook(0x3c00c9d4, {ctx, g_m2req[3].a[3], buf, 4096});
    CHECK(got == (int64_t)g_m2req[3].a[5] && got > 0);
    uint32_t rd = rt::get_be32(G(buf));
    CHECK(inside(rd, buf, (uint32_t)got) && rt::get_be64(G(rd + m2::RDI_ROOM_ID)) == 42);
    // a room that is not ours: answered without RPCN
    uint32_t sre = rt_host::galloc(32), ia = rt_host::galloc(8);
    rt::put_be64(G(sre), 99);
    gint(ia, 0x53, 1);
    rt::put_be32(G(sre + m2::SRE_SINT), ia);
    rt::put_be32(G(sre + m2::SRE_SINT_NUM), 1);
    CHECK(hook(0x215b0d75, {ctx, sre, 0, idp}) == 0 && g_sent.size() == 3);
    rt_host::run_frame();
    CHECK(g_m2req.size() == 5 && (int32_t)g_m2req[4].a[4] == (int32_t)m2::ERR_ROOM_NOT_FOUND);
    rt::put_be64(G(sre), 42);
    CHECK(hook(0x215b0d75, {ctx, sre, 0, idp}) == 0 && g_sent.size() == 4 && g_sent[3].cmd == 19);
    reply_to(g_sent[3], {0});
    rt_host::run_frame();
    CHECK(g_m2req.size() == 6 && g_m2req[5].a[2] == 4 && g_m2req[5].a[4] == 0 && g_m2req[5].a[5] == 0);
    // JoinRoom 43, owned by peer_b
    uint32_t jr = rt_host::galloc(48);
    rt::put_be64(G(jr), 43);
    CHECK(hook(0x5721e711, {ctx, jr, 0, idp}) == 0 && g_sent.size() == 5 && g_sent[4].cmd == 15);
    W jresp;
    jresp.m(1, room_data(43, 0x21));
    reply_to(g_sent[4], ref::reply(jresp));
    rt_host::run_frame();
    CHECK(g_m2req.size() == 7 && g_m2req[6].a[2] == 0x102 && g_m2req[6].a[4] == 0);
    CHECK(hook(0xaa6c2c43, {ctx, g_m2req[6].a[3]}) == 0 && hook(0xaa6c2c43, {ctx, g_m2req[6].a[3]}) ==
          (int32_t)m2::ERR_EVENT_DATA_NOT_FOUND);
    // room events: a member joins room 42; the owner of 43 leaves -> MemberLeft, then RoomOwnerChanged from the
    // room data RPCN gives again
    W ui, nj;
    ui.m(1, member_b(1)).w(2, 0);
    nj.u(1, 42).m(2, ui);
    std::vector<uint8_t> n0 = notif(0, 0, 0, nj);
    np::m2_on_notify(0, n0.data(), (uint32_t)n0.size());
    rt_host::run_frame();
    CHECK(g_m2room.size() == 1 && g_m2room[0].a[0] == ctx && g_m2room[0].a[1] == 42 && g_m2room[0].a[2] == 0x1101 &&
          g_m2room[0].a[4] == 0 && g_m2room[0].a[6] == 0x22);
    got = hook(0x3c00c9d4, {ctx, g_m2room[0].a[3], buf, 4096});
    CHECK(got == (int64_t)g_m2room[0].a[5] && rt::get_be16(G(rt::get_be32(G(buf)) + m2::MDI_MEMBER_ID)) == 0x21);
    W ul;
    ul.m(1, member_b(1)).w(2, 1);
    std::vector<uint8_t> n1 = notif(1, 43, 0, ul);
    np::m2_on_notify(1, n1.data(), (uint32_t)n1.size());
    CHECK(g_sent.size() == 6 && g_sent[5].cmd == 20);
    W gq;
    gq.u(1, 43);
    CHECK(g_sent[5].body == ref::shape_a(gq));
    reply_to(g_sent[5], ref::reply(room_data(43, 0x10)));
    rt_host::run_frame();
    CHECK(g_m2room.size() == 3 && g_m2room[1].a[2] == 0x1102 && g_m2room[2].a[1] == 43 && g_m2room[2].a[2] == 0x1105);
    CHECK(hook(0x3c00c9d4, {ctx, g_m2room[2].a[3], buf, 4096}) == 32 && rt::get_be16(G(buf)) == 0x21 &&
          rt::get_be16(G(buf + 2)) == 0x10 && G(buf + 4)[0] == 1);
    // a member who is not the owner leaves: no room data request
    np::m2_on_notify(1, n1.data(), (uint32_t)n1.size());
    CHECK(g_sent.size() == 6);
    // a room message
    W mi, su;
    su.s(1, "peer_b");
    mi.w(2, 1).m(4, su).by(5, "hi", 2);
    std::vector<uint8_t> n9 = notif(9, 42, 0x21, mi);
    np::m2_on_notify(9, n9.data(), (uint32_t)n9.size());
    rt_host::run_frame();
    CHECK(g_m2msg.size() == 1 && g_m2msg[0].a[1] == 42 && g_m2msg[0].a[2] == 0x21 && g_m2msg[0].a[3] == 0x2102 &&
          g_m2msg[0].a[7] == 0x33 && hook(0x3c00c9d4, {ctx, g_m2msg[0].a[4], buf, 4096}) == (int64_t)g_m2msg[0].a[6]);
    // notifications for a room we are not in are dropped
    std::vector<uint8_t> nx = notif(1, 77, 0, ul);
    np::m2_on_notify(1, nx.data(), (uint32_t)nx.size());
    rt_host::run_frame();
    CHECK(g_m2room.size() == 4);
    // Kickout / GrantRoomOwner: local
    uint32_t kreq = rt_host::galloc(32);
    rt::put_be64(G(kreq), 42);
    rt::put_be16(G(kreq + 8), 0x21);
    CHECK(hook(0x66f19527, {ctx, kreq, 0, idp}) == 0 && hook(0x9344d41f, {ctx, kreq, 0, idp}) == 0 && g_sent.size() == 6);
    rt_host::run_frame();
    size_t nreq = g_m2req.size();
    CHECK(nreq == 9 && g_m2req[7].a[2] == 0x105 && g_m2req[7].a[4] == 0 && g_m2req[8].a[2] == 0x104 && g_m2req[8].a[4] == 0);
    // LeaveRoom 42 -> LeaveRoomResponse; the room is gone afterwards
    uint32_t lreq = rt_host::galloc(32);
    rt::put_be64(G(lreq), 42);
    CHECK(hook(0x1f372697, {ctx, lreq, 0, idp}) == 0 && g_sent.size() == 7 && g_sent[6].cmd == 16);
    reply_to(g_sent[6], {0, 42, 0, 0, 0, 0, 0, 0, 0});
    rt_host::run_frame();
    CHECK(g_m2req.size() == nreq + 1 && g_m2req[nreq].a[2] == 0x103 && g_m2req[nreq].a[4] == 0);
    CHECK(hook(0x3c00c9d4, {ctx, g_m2req[nreq].a[3], buf, 4096}) == 8 && rt::get_be64(G(buf)) == 42);
    CHECK(hook(0x215b0d75, {ctx, sre, 0, idp}) == 0 && g_sent.size() == 7);
    rt_host::run_frame();
    CHECK((int32_t)g_m2req.back().a[4] == (int32_t)m2::ERR_ROOM_NOT_FOUND);
    // a refused request (RPCN error 16 RoomFull) and a request without an answer (time-out from its own option)
    CHECK(hook(0x5721e711, {ctx, jr, 0, idp}) == 0 && g_sent.size() == 8);
    reply_to(g_sent[7], {16});
    rt_host::run_frame();
    CHECK((int32_t)g_m2req.back().a[4] == (int32_t)m2::SRV_ROOM_FULL && g_m2req.back().a[5] == 0);
    uint32_t opt2 = rt_host::galloc(16), sr = rt_host::galloc(56);
    rt::put_be32(G(opt2 + m2::OPT_CB), rt_host::make_opd(f_m2req));
    rt::put_be32(G(opt2 + m2::OPT_ARG), 0x55);
    rt::put_be32(G(opt2 + m2::OPT_TIMEOUT), 1000);
    rt::put_be32(G(sr + m2::SR_WORLD_ID), 65537);
    CHECK(hook(0x0d22867f, {ctx, sr, opt2, idp}) == 0 && g_sent.size() == 9 && g_sent[8].cmd == 17);
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    rt_host::run_frame();
    CHECK((int32_t)g_m2req.back().a[4] == (int32_t)m2::ERR_TIMEDOUT && g_m2req.back().a[6] == 0x55);
    size_t n_before = g_m2req.size();
    W srr;
    srr.u(1, 1);
    reply_to(g_sent[8], ref::reply(srr));   // too late: ignored
    rt_host::run_frame();
    CHECK(g_m2req.size() == n_before);
    // a late JoinRoom success (its request timed out): the room is left again
    CHECK(hook(0x5721e711, {ctx, jr, opt2, idp}) == 0 && g_sent.size() == 10);
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    rt_host::run_frame();
    reply_to(g_sent[9], ref::reply(jresp));
    CHECK(g_sent.size() == 11 && g_sent[10].cmd == 16 && g_sent[10].cookie == 0);
    // the session ends: StartOver, the context needs a new start
    g_fake_state = rpcn::CONNECTING;
    rt_host::run_frame();
    CHECK(g_m2ctx.size() == 2 && g_m2ctx[1].a[1] == 0x6f01 && (int32_t)g_m2ctx[1].a[3] == (int32_t)m2::ERR_KEEPALIVE_TIMEOUT);
    CHECK(hook(0x0d22867f, {ctx, sr, 0, idp}) == NOT_STARTED);
    g_fake_state = rpcn::ONLINE;
    // stop / destroy / term; then the system's functions again
    CHECK(hook(0xf43c647a, {ctx}) == NOT_STARTED && hook(0x01379fd7, {ctx}) == 0 &&
          hook(0x01379fd7, {ctx}) == (int32_t)m2::ERR_CONTEXT_NOT_FOUND && hook(0x23009d07, {}) == 0);
    rt_host::run_frame();
    before = rt_host::orig_calls(0x3c00c9d4);
    CHECK(hook(0x3c00c9d4, {1, 1, buf, 16}) == 0x0ddba11 && rt_host::orig_calls(0x3c00c9d4) == before + 1);
    CHECK(rt_host::heap_in_use() == heap0);   // every event data block and body was freed
    m2::set_transport(nullptr, nullptr);
}

// The other U2-only NP functions
static uint64_t f_sig2(const uint64_t *a, int n) { return rec8(g_m2msg, a, n); }
static void test_u2_extras() {
    uint32_t out = rt_host::galloc(32), npid = rt_host::galloc(36), ctxp = rt_host::galloc(4), reqp = rt_host::galloc(4);
    CHECK(hook(0xb9f93bbb, {rt_host::galloc(12), 0, npid}) == (int32_t)np::COMMUNITY_ERROR_TOO_MANY_OBJECTS);
    // title user storage is real now (np_tus.cpp): a context needs the passphrase
    CHECK(hook(0x7caf58ee, {rt_host::galloc(12), 0, npid}) == (int32_t)np::COMMUNITY_ERROR_INVALID_ARGUMENT);
    CHECK(hook(0xa8afa7d4, {out}) == 0 && rt::get_be32(G(out)) == 0);
    int32_t title = (int32_t)hook(0xce81c7f0, {rt_host::galloc(12), npid});
    int32_t trans = (int32_t)hook(0xea2e9ffc, {(uint64_t)title});
    CHECK(hook(0x860b1756, {(uint64_t)trans, out, 32, out, 0}) == (int32_t)np::COMMUNITY_ERROR_TOO_MANY_OBJECTS);
    CHECK(hook(0x7508112e, {(uint64_t)trans, out}) == 0 && rt::get_be32(G(out)) == 0);
    CHECK(hook(0x7508112e, {31, out}) == (int32_t)np::COMMUNITY_ERROR_INVALID_ID);
    CHECK(hook(0xfb87cf5e, {(uint64_t)trans}) == 0 && hook(0x5de61626, {(uint64_t)title}) == 0);
    // GetPeerNetInfo: NETINFO_RESULT for the request id, then the result once
    np::npid_write(G(npid), "tester01");
    g_m2msg.clear();
    CHECK(hook(0x6356082e, {npid, rt_host::make_opd(f_sig2), 0x66, ctxp}) == 0);
    uint32_t sctx = rt::get_be32(G(ctxp));
    np::npid_write(G(npid), "peer_q");
    CHECK(hook(0x75eb50cb, {sctx, npid, reqp}) == 0);
    uint32_t req = rt::get_be32(G(reqp));
    sig::deliver();
    CHECK(g_m2msg.size() == 1 && g_m2msg[0].a[0] == sctx && g_m2msg[0].a[1] == req && g_m2msg[0].a[2] == 3 &&
          g_m2msg[0].a[4] == 0x66);
    CHECK(hook(0xd0958814, {sctx, req, out}) == 0 && rt::get_be32(G(out)) == 28 && rt::get_be32(G(out + 12)) == 2 &&
          rt::get_be32(G(out + 20)) == 1);
    CHECK(hook(0xd0958814, {sctx, req, out}) == (int32_t)np::SIG_ERROR_REQ_NOT_FOUND);
    CHECK(sig::destroy_ctx(sctx) == 0);
    g_m2msg.clear();
}

static void test_live(const char *host, uint16_t port) {
    uint32_t ip;
    if (!rt::net_resolve(host, &ip)) { printf("FAIL live: cannot resolve %s\n", host); g_fail++; return; }
    int s = rt::net_socket(rt::NET_SOCK_STREAM);
    rt::net_nonblock(s);
    rt::SockAddr a;
    a.ip = ip;
    a.port = port;
    rt::net_connect(s, a);
    rt::PollFd p{s, 4, 0};
    CHECK(rt::net_poll(&p, 1, 10000) == 1 && (p.revents & 4));
    tls::Conn *c = tls::open(s, host);
    uint64_t t0 = rt::now_us(), end = t0 + 15000000;
    while (!tls::ready(c) && tls::pump(c, 100) && rt::now_us() < end) {}
    CHECK(tls::ready(c));
    printf("  TLS handshake with %s:%u in %u ms (session %u bytes)\n", host, port, (unsigned)((rt::now_us() - t0) / 1000),
           tls::memory_size());
    uint8_t h[19];
    uint32_t got = 0;
    while (got < sizeof h && rt::now_us() < end) {
        int r = tls::read(c, h + got, sizeof h - got);
        if (r < 0) break;
        got += (uint32_t)r;
        if (got < sizeof h && !tls::pump(c, 100)) break;
    }
    CHECK(got == sizeof h);
    uint8_t t; uint16_t cmd; uint32_t size; uint64_t id;
    rpcn::parse_header(h, &t, &cmd, &size, &id);
    printf("  server greeting: type %u, size %u, protocol %u\n", t, size, rt::get_le32(h + 15));
    CHECK(t == rpcn::T_SERVER_INFO && size == 19 && rt::get_le32(h + 15) == rpcn::PROTOCOL);
    tls::close(c);
    rt::net_close(s);
}

int main(int argc, char **argv) {
    bool live = argc > 1 && !strcmp(argv[1], "--live");
    // the game folder of the test: a folder of its own, with a players met list from "an earlier start" in it
    std::error_code fe;
    const std::filesystem::path usr = std::filesystem::temp_directory_path(fe) / "ucmr-ps3net-host-test";
    std::filesystem::remove_all(usr, fe);
    std::filesystem::create_directories(usr / "ucmr", fe);
    const std::string usrdir = usr.generic_string(), met = usrdir + "/ucmr/players.txt";
    const char met_text[] = "met_one\r\nmet_two\n\nthis_name_is_far_too_long\nx\n";
    rt::file_write(met.c_str(), met_text, sizeof met_text - 1);
    rt_host::init(3, "BLUS30758", usrdir.c_str());
    rt_host::quiet(true);
    g_errno_loc = rt_host::galloc(4);
    rt_host::set_import(0x6005cde1, f_errno_loc);
    test_pass_through();
    test_cfg();
    set_cfg("tester01");
    np::mgr_init();
    np::basic_init();
    np::util_init();
    sig::init();
    printf("framing / proto3\n");   test_framing_pb();
    printf("packets\n");            test_packets();
    printf("login + friends + basic\n"); test_login_and_friends();
    printf("players met\n");        test_players_met(met);
    printf("manager\n");            test_manager();
    printf("lookup / bandwidth\n"); test_util();
    printf("matching2 bodies\n");   test_m2_bodies();
    printf("matching2 event data\n"); test_m2_event_data();
    printf("matching2 notifications\n"); test_m2_notifications();
    printf("matching2 through the hooks\n"); test_m2_flow();
    printf("U2 extras (score, tus, tss, invitations, peer net info)\n"); test_u2_extras();
    printf("password\n");           test_password();
    printf("signaling + P2P loopback\n"); test_loopback();
    if (live) { printf("live RPCN greeting\n"); test_live(RELOADED_SERVER_IP, RELOADED_RPCN_PORT); }
    printf("250 friends\n");        test_many_friends();
    printf("heap: %zu bytes in use, peak %zu\n", rt_host::heap_in_use(), rt_host::heap_peak());
    std::filesystem::remove_all(usr, fe);
    printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
