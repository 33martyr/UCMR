// rpcn.cpp - the RPCN client (see rpcn.h). Adapted from our PC client (online-source/u3_online.cpp: login, friends,
// keep-alive; u2_online.cpp: proto3 bodies, messages, presence, signaling lookups) to rt: no std library, fixed
// buffers, one thread.
#include "rpcn.h"

#include "np_common.h"
#include "rpcn_password.h"
#include "sig.h"
#include "tls/tls.h"

namespace rpcn {

// ============================================================================================ proto3
void PbOut::raw(const void *p, uint32_t k) {
    if (k > cap - n) { err = true; return; }
    rt::mem_copy(b + n, p, k);
    n += k;
}
void PbOut::varint(uint64_t v) {
    while (v >= 0x80) { byte((uint8_t)v | 0x80); v >>= 7; }
    byte((uint8_t)v);
}
void PbOut::wrap(uint32_t f, uint32_t v) {   // {uint32 value = 1}; an empty message for 0 (the field stays present)
    key(f, 2);
    if (!v) { byte(0); return; }
    uint32_t len = 1;
    for (uint32_t x = v; x >= 0x80; x >>= 7) len++;
    varint(1 + len);
    byte(0x08);
    varint(v);
}

uint64_t PbIn::varint() {
    uint64_t r = 0;
    for (int s = 0; s < 64; s += 7) {
        if (p >= e) { err = true; return 0; }
        uint8_t c = *p++;
        r |= (uint64_t)(c & 0x7f) << s;
        if (!(c & 0x80)) return r;
    }
    err = true;
    return 0;
}
bool PbIn::next(uint32_t *f, uint64_t *v, const uint8_t **sp, uint32_t *sn) {
    while (p < e && !err) {
        uint64_t k = varint();
        *f = (uint32_t)(k >> 3);
        uint32_t wt = (uint32_t)(k & 7);
        *v = 0; *sp = nullptr; *sn = 0;
        if (wt == 0) { *v = varint(); return !err; }
        if (wt == 2) {
            uint64_t n = varint();
            if (err || n > (uint64_t)(e - p)) { err = true; return false; }
            *sp = p; *sn = (uint32_t)n; p += n;
            return true;
        }
        if (wt == 1) { if (e - p < 8) { err = true; return false; } p += 8; continue; }
        if (wt == 5) { if (e - p < 4) { err = true; return false; } p += 4; continue; }
        err = true;
        return false;
    }
    return false;
}
uint32_t pb_wrapped(const uint8_t *p, uint32_t n) {
    PbIn in;
    in.init(p, n);
    uint32_t f, sn, r = 0;
    uint64_t v;
    const uint8_t *sp;
    while (in.next(&f, &v, &sp, &sn)) if (f == 1 && !sp) r = (uint32_t)v;
    return r;
}

// ============================================================================================ packets / parsers
uint32_t frame(uint8_t *out, uint32_t cap, uint8_t type, uint16_t cmd, uint64_t id, const uint8_t *body, uint32_t len) {
    if (len > cap || cap - len < HEADER) return 0;
    out[0] = type;
    rt::put_le16(out + 1, cmd);
    rt::put_le32(out + 3, HEADER + len);
    rt::put_le64(out + 7, id);
    if (len) rt::mem_copy(out + HEADER, body, len);
    return HEADER + len;
}
void parse_header(const uint8_t h[HEADER], uint8_t *type, uint16_t *cmd, uint32_t *size, uint64_t *id) {
    *type = h[0];
    *cmd = rt::get_le16(h + 1);
    *size = rt::get_le32(h + 3);
    *id = rt::get_le64(h + 7);
}

namespace {
// A C string at p (bounded by e) into out; returns the position after its NUL, or nullptr.
const uint8_t *cstr(const uint8_t *p, const uint8_t *e, char *out, uint32_t cap) {
    const uint8_t *s = p;
    while (p < e && *p) p++;
    if (p >= e) return nullptr;
    uint32_t k = (uint32_t)(p - s);
    if (out) {
        if (k >= cap) k = cap - 1;
        rt::mem_copy(out, s, k);
        out[k] = 0;
    }
    return p + 1;
}
}  // namespace

bool parse_login(const uint8_t *body, uint32_t n, LoginInfo *out) {
    rt::mem_set(out, 0, sizeof *out);
    if (n < 1 || body[0]) return false;
    const uint8_t *p = body + 1, *e = body + n;
    p = cstr(p, e, out->online_name, sizeof out->online_name);
    if (p) p = cstr(p, e, out->avatar_url, sizeof out->avatar_url);
    if (!p || e - p < 8) return false;
    out->user_id = rt::get_le64(p);
    p += 8;
    out->friends = p;
    out->friends_len = (uint32_t)(e - p);
    return true;
}

bool parse_signaling_addr(const uint8_t *pb, uint32_t n, uint32_t *ip, uint16_t *port) {
    PbIn in;
    in.init(pb, n);
    uint32_t f, sn;
    uint64_t v;
    const uint8_t *sp;
    bool v4 = false;
    *ip = 0;
    *port = 0;
    while (in.next(&f, &v, &sp, &sn)) {
        if (f == 1 && sp && sn == 4) { *ip = rt::get_be32(sp); v4 = true; }
        else if (f == 2 && sp) *port = (uint16_t)pb_wrapped(sp, sn);
    }
    if (in.err || !v4) { *ip = 0; *port = 0; return false; }
    return true;
}

bool parse_signaling_helper(const uint8_t *body, uint32_t n, char npid[17], uint32_t *ip, uint16_t *port) {
    npid[0] = 0;
    if (n < 4) return false;
    uint32_t len = rt::get_le32(body);
    if (len > n - 4) return false;
    PbIn in;
    in.init(body + 4, len);
    uint32_t f, sn;
    uint64_t v;
    const uint8_t *sp;
    bool addr = false;
    while (in.next(&f, &v, &sp, &sn)) {
        if (f == 1 && sp && sn <= 16) { rt::mem_copy(npid, sp, sn); npid[sn] = 0; }
        else if (f == 2 && sp) addr = parse_signaling_addr(sp, sn, ip, port);
    }
    return !in.err && addr && np::npid_name_ok(npid);
}

bool parse_signaling_infos(const uint8_t *body, uint32_t n, uint32_t *ip, uint16_t *port) {
    *ip = 0;
    *port = 0;
    if (n < 5 || body[0]) return false;
    uint32_t len = rt::get_le32(body + 1);
    if (len > n - 5) return false;
    return parse_signaling_addr(body + 5, len, ip, port);
}

// ============================================================================================ password (SHA3)
// rpcn_password.h holds the derivation (shared with the host maker, which writes the derived form into rpcn.cfg).
void sha3_256(const uint8_t *p, uint32_t n, uint8_t out[32]) { rpcn_pw::sha3_256(p, n, out); }
void derive_password(const char *pw, char out[65]) { rpcn_pw::derive(pw, out); }

// ============================================================================================ client
namespace {

// A reply to request() (body nullptr: the session ended first): title user storage or Matching2
void deliver(uint16_t cmd, uint32_t cookie, const uint8_t *b, uint32_t n) {
    if (cmd == C_TUS_SET_DATA || cmd == C_TUS_GET_DATA) np::tus_on_reply(cmd, cookie, b, n);
    else np::m2_on_reply(cmd, cookie, b, n);
}

constexpr uint32_t QUEUE = 16, PENDING = 32, MAX_BODY = 256 * 1024;
constexpr int64_t HEARTBEAT_US = 60 * 1000000LL, BEAT_WAIT_US = 30 * 1000000LL;

struct Req {
    uint16_t cmd;
    uint32_t len;
    uint8_t *body;
    char tag[17];   // the NP ID a reply belongs to (lookups, friend requests)
    uint32_t cookie;
    bool generic;   // request(): the reply goes to deliver()
};
struct Pend {
    uint64_t id;
    uint16_t cmd;
    char tag[17];
    uint32_t cookie;
    bool generic;
};

rt::Lock g_lock;                 // everything below that other threads read or queue
volatile int g_state = -1;   // not started (the first set_state always reaches the manager)
volatile bool g_server_ok;   // the RPCN server answered this session's connection (its greeting arrived)
int g_login_error;
uint64_t g_user_id;
char g_online_name[49];
char g_avatar_url[128];
uint32_t g_server_ip, g_local_ip;
bool g_have_ip;
bool g_time_ok;
uint64_t g_time_tick, g_time_mono;
Req g_q[QUEUE];
uint32_t g_qh, g_qt;             // ring: head = next free, tail = next to send

// ---- client thread only ----
char g_pw[65];
Pend g_pend[PENDING];
uint64_t g_next_id = 1;
tls::Conn *g_tls;
int g_fd = -1;
// packet reader
uint8_t g_hdr[HEADER];
uint32_t g_hdr_have;
uint8_t *g_body;
uint32_t g_body_len, g_body_have;
bool g_skip;
uint8_t g_sink[512];

void set_state(int s, int err) {
    {
        rt::Guard l(g_lock);
        if (g_state == s && !err) return;
        g_state = s;
        if (s == FAILED) g_login_error = err;
    }
    np::mgr_on_rpcn_state(s, err);
}

void reader_reset() {
    if (g_body) { rt::release(g_body); g_body = nullptr; }
    g_hdr_have = g_body_len = g_body_have = 0;
    g_skip = false;
}

// Reads what TLS has; true when one whole packet is ready (header in g_hdr, body in g_body / g_body_len).
// -1: the session ended or the server sent a bad packet.
int read_some() {
    for (;;) {
        if (g_hdr_have < HEADER) {
            int r = tls::read(g_tls, g_hdr + g_hdr_have, HEADER - g_hdr_have);
            if (r < 0) return -1;
            if (r == 0) return 0;
            g_hdr_have += (uint32_t)r;
            if (g_hdr_have < HEADER) continue;
            uint32_t size = rt::get_le32(g_hdr + 3);
            if (size < HEADER || size > 0x800000) { rt::log("rpcn: bad packet size %u", size); return -1; }
            g_body_len = size - HEADER;
            g_body_have = 0;
            g_skip = g_body_len > MAX_BODY;
            if (!g_skip && g_body_len) {
                g_body = (uint8_t *)rt::alloc(g_body_len);
                if (!g_body) g_skip = true;
            }
            if (g_skip) rt::log("rpcn: packet of %u bytes skipped (type %u, command %u)", size, g_hdr[0], rt::get_le16(g_hdr + 1));
        }
        if (g_body_have < g_body_len) {
            uint32_t want = g_body_len - g_body_have;
            int r;
            if (g_skip) r = tls::read(g_tls, g_sink, want > sizeof g_sink ? (uint32_t)sizeof g_sink : want);
            else r = tls::read(g_tls, g_body + g_body_have, want);
            if (r < 0) return -1;
            if (r == 0) return 0;
            g_body_have += (uint32_t)r;
            if (g_body_have < g_body_len) continue;
        }
        if (g_skip) { reader_reset(); continue; }
        return 1;
    }
}
void packet_done() {
    if (g_body) {
        rt::mem_set(g_body, 0, g_body_len);
        rt::release(g_body);
        g_body = nullptr;
    }
    g_hdr_have = g_body_len = g_body_have = 0;
}

// Waits for the next whole packet (handshake phase); false on timeout or a lost session.
bool wait_packet(int timeout_ms) {
    uint64_t end = rt::now_us() + (uint64_t)timeout_ms * 1000;
    for (;;) {
        int r = read_some();
        if (r < 0) return false;
        if (r > 0) return true;
        if (rt::now_us() > end) return false;
        if (!tls::pump(g_tls, 50)) {
            if (read_some() > 0) return true;
            return false;
        }
    }
}

bool send_packet(uint16_t cmd, const uint8_t *body, uint32_t len, uint64_t *id_out) {
    uint32_t size = HEADER + len;
    uint8_t *b = (uint8_t *)rt::alloc(size);
    if (!b) return false;
    uint64_t id = g_next_id++;
    frame(b, size, T_REQUEST, cmd, id, body, len);
    bool ok = tls::write(g_tls, b, size, 10000);
    rt::mem_set(b, 0, size);
    rt::release(b);
    if (id_out) *id_out = id;
    return ok;
}

void add_pending(uint64_t id, const Req &r) {
    for (uint32_t i = 0; i < PENDING; i++)
        if (!g_pend[i].id) {
            g_pend[i].id = id;
            g_pend[i].cmd = r.cmd;
            rt::str_copy(g_pend[i].tag, sizeof g_pend[i].tag, r.tag);
            g_pend[i].cookie = r.cookie;
            g_pend[i].generic = r.generic;
            return;
        }
    rt::log("rpcn: too many requests in flight (command %u reply dropped)", r.cmd);
    if (r.generic) deliver(r.cmd, r.cookie, nullptr, 0);
}

void on_time(const uint8_t *b, uint32_t n) {
    if (n < 9 || b[0]) return;
    uint64_t v = rt::get_le64(b + 1);
    if (v < 62135596800000000ull) return;   // not a CellRtcTick
    rt::Guard l(g_lock);
    g_time_tick = v;
    g_time_mono = rt::now_us();
    g_time_ok = true;
}

void on_reply(uint16_t cmd, const char *tag, const uint8_t *b, uint32_t n) {
    int err = n ? b[0] : 0xff;
    switch (cmd) {
    case C_SIGNALING_INFOS: {
        uint32_t ip;
        uint16_t port;
        bool ok = parse_signaling_infos(b, n, &ip, &port);
        if (!ok) rt::log("rpcn: no address for %s (error %d)", tag, err);
        sig::on_infos(tag, ok, ip, port);
        break;
    }
    case C_REQUEST_TICKET: {
        if (err || n < 5) { np::mgr_on_ticket(err ? err : 1, nullptr, 0); break; }
        uint32_t len = rt::get_le32(b + 1);
        if (len > n - 5) { np::mgr_on_ticket(1, nullptr, 0); break; }
        np::mgr_on_ticket(0, b + 5, len);
        break;
    }
    case C_ADD_FRIEND:
        np::basic_on_add_friend(tag, err);
        break;
    case C_NETWORK_TIME:
        on_time(b, n);
        break;
    default:
        if (err) rt::log("rpcn: command %u refused (error %d)", cmd, err);
        break;
    }
}

void on_notify(uint16_t cmd, const uint8_t *b, uint32_t n) {
    if (cmd <= N_UPDATED_ROOM_MEMBER_DATA_INTERNAL || cmd == N_ROOM_MESSAGE) {
        np::m2_on_notify(cmd, b, n);
        return;
    }
    if (cmd == N_SIGNALING_HELPER) {
        char npid[17];
        uint32_t ip;
        uint16_t port;
        if (parse_signaling_helper(b, n, npid, &ip, &port)) sig::on_helper(npid, ip, port);
        return;
    }
    if ((cmd >= N_FRIEND_QUERY && cmd <= N_FRIEND_STATUS) || cmd == N_MESSAGE || cmd == N_FRIEND_PRESENCE)
        np::basic_on_notify(cmd, b, n);
}

// Sends what other threads queued. false: the session broke.
bool drain_queue() {
    for (;;) {
        Req r;
        {
            rt::Guard l(g_lock);
            if (g_qt == g_qh) return true;
            r = g_q[g_qt % QUEUE];
            g_q[g_qt % QUEUE].body = nullptr;
            g_qt++;
        }
        uint64_t id = 0;
        bool ok = send_packet(r.cmd, r.body, r.len, &id);
        if (r.body) { rt::mem_set(r.body, 0, r.len); rt::release(r.body); }
        if (!ok) {
            if (r.generic) deliver(r.cmd, r.cookie, nullptr, 0);
            return false;
        }
        if (r.generic || r.cmd == C_SIGNALING_INFOS || r.cmd == C_REQUEST_TICKET || r.cmd == C_ADD_FRIEND ||
            r.cmd == C_SEND_MESSAGE || r.cmd == C_SET_PRESENCE)
            add_pending(id, r);
    }
}

// Drops what was queued but not sent; generic requests are told (outside the lock: Matching2 takes its own).
void drop_queue() {
    for (;;) {
        Req r;
        {
            rt::Guard l(g_lock);
            if (g_qt == g_qh) return;
            r = g_q[g_qt % QUEUE];
            g_q[g_qt % QUEUE].body = nullptr;
            g_qt++;
        }
        if (r.body) { rt::mem_set(r.body, 0, r.len); rt::release(r.body); }
        if (r.generic) deliver(r.cmd, r.cookie, nullptr, 0);
    }
}

void close_session() {
    if (g_tls) { tls::close(g_tls); g_tls = nullptr; }
    if (g_fd >= 0) { rt::net_close(g_fd); g_fd = -1; }
    reader_reset();
    for (uint32_t i = 0; i < PENDING; i++) {
        if (g_pend[i].id && g_pend[i].generic) deliver(g_pend[i].cmd, g_pend[i].cookie, nullptr, 0);
        else if (g_pend[i].id && g_pend[i].cmd == C_SIGNALING_INFOS) sig::on_infos(g_pend[i].tag, false, 0, 0);
        else if (g_pend[i].id && g_pend[i].cmd == C_REQUEST_TICKET) np::mgr_on_ticket(1, nullptr, 0);
        g_pend[i].id = 0;
    }
}

enum Result { LOST = 0, REFUSED = 1 };

// The server's address: host as a dotted quad as it is; else DNS (gethostbyname); else the address the maker
// resolved when it made the package (rpcn.cfg ip=), because U3 players' DNS (the community server that answers the
// Naughty Dog names) may not answer an RPCN server's name. The source is logged whenever it changes.
volatile uint32_t g_gen;       // bumped by restart(): the session ends and the client starts over with np::cfg()
uint32_t g_session_gen;         // the generation the running session belongs to
bool restarted() { return __atomic_load_n(&g_gen, __ATOMIC_ACQUIRE) != g_session_gen; }

int g_resolved_by = -1;   // 0 literal, 1 DNS, 2 the maker's address, 3 none
bool resolve(const np::Cfg &c, uint32_t *ip) {
    int how;
    if (np::parse_ipv4(c.host, ip)) how = 0;
    else if (rt::net_resolve(c.host, ip)) how = 1;
    else if (c.ip) { *ip = c.ip; how = 2; }
    else how = 3;
    if (how != g_resolved_by) {
        g_resolved_by = how;
        uint32_t a = *ip;
        if (how == 0) rt::log("rpcn: server %s (address given)", c.host);
        else if (how == 1) rt::log("rpcn: %s resolved by DNS to %u.%u.%u.%u", c.host, a >> 24, (a >> 16) & 255, (a >> 8) & 255, a & 255);
        else if (how == 2) rt::log("rpcn: DNS has no answer for %s; using the address the maker resolved, %u.%u.%u.%u", c.host,
                                   a >> 24, (a >> 16) & 255, (a >> 8) & 255, a & 255);
        else rt::log("rpcn: cannot resolve %s and rpcn.cfg has no ip=", c.host);
    }
    return how != 3;
}

// One session: connect, TLS, server hello, login, then serve until the connection is lost.
Result session(int *refusal) {
    g_server_ok = false;
    const np::Cfg &c = np::cfg();
    uint32_t ip = 0;
    if (!resolve(c, &ip)) return LOST;
    {
        rt::Guard l(g_lock);
        g_server_ip = ip;
        g_have_ip = true;
    }
    g_fd = rt::net_socket(rt::NET_SOCK_STREAM);
    if (g_fd < 0) { rt::log("rpcn: socket failed (%d)", rt::net_errno()); return LOST; }
    rt::net_nonblock(g_fd);
    rt::net_setopt_int(g_fd, 6, 1, 1);   // IPPROTO_TCP, TCP_NODELAY
    rt::SockAddr a;
    a.ip = ip;
    a.port = c.port;
    if (rt::net_connect(g_fd, a) < 0) {
        int e = rt::net_errno();
        if (e != rt::NET_EINPROGRESS && e != rt::NET_EWOULDBLOCK && e != rt::NET_EALREADY) {
            rt::log("rpcn: connect to %s:%u failed (%d)", c.host, c.port, e);
            return LOST;
        }
        rt::PollFd p{g_fd, 4, 0};
        if (rt::net_poll(&p, 1, 10000) <= 0 || (p.revents & (8 | 0x10)) || !(p.revents & 4)) {
            rt::log("rpcn: connect to %s:%u timed out or refused", c.host, c.port);
            return LOST;
        }
    }
    rt::SockAddr me;
    if (rt::net_getsockname(g_fd, &me) == 0 && me.ip) g_local_ip = me.ip;
    else rt::net_local_ip(&g_local_ip);

    g_tls = tls::open(g_fd, c.host);
    if (!g_tls) { rt::log("rpcn: no memory for TLS (%u bytes)", tls::memory_size()); return LOST; }
    uint64_t end = rt::now_us() + 15000000;
    while (!tls::ready(g_tls)) {
        if (!tls::pump(g_tls, 100) || rt::now_us() > end) {
            rt::log("rpcn: TLS handshake failed (%d)", tls::error(g_tls));
            return LOST;
        }
    }
    if (!wait_packet(10000) || g_hdr[0] != T_SERVER_INFO) { rt::log("rpcn: no server greeting"); return LOST; }
    uint32_t version = g_body_len >= 4 ? rt::get_le32(g_body) : 0;
    packet_done();
    g_server_ok = true;
    if (version != PROTOCOL) rt::log("rpcn: server protocol %u (layer %u)", version, PROTOCOL);

    // Login: user\0 password\0 token\0
    uint32_t ul = (uint32_t)rt::str_len(c.user), tl = (uint32_t)rt::str_len(c.token);
    uint8_t login[17 + 65 + 68];
    uint32_t n = 0;
    rt::mem_copy(login + n, c.user, ul + 1); n += ul + 1;
    rt::mem_copy(login + n, g_pw, 65); n += 65;
    rt::mem_copy(login + n, c.token, tl + 1); n += tl + 1;
    uint64_t lid = 0;
    bool sent = send_packet(C_LOGIN, login, n, &lid);
    rt::mem_set(login, 0, sizeof login);
    if (!sent) return LOST;
    for (;;) {
        if (!wait_packet(15000)) { rt::log("rpcn: no login reply"); return LOST; }
        uint8_t t; uint16_t cmd; uint32_t sz; uint64_t id;
        parse_header(g_hdr, &t, &cmd, &sz, &id);
        if (t == T_REPLY && cmd == C_LOGIN && id == lid) break;
        packet_done();
    }
    LoginInfo li;
    int err = g_body_len ? g_body[0] : 0xff;
    if (!parse_login(g_body, g_body_len, &li)) {
        packet_done();
        rt::log("rpcn: login refused (error %d)", err);
        if (err == 5 || err == 7 || err == 8 || err == 9) { *refusal = err; return REFUSED; }
        return LOST;   // 6: signed in elsewhere; other errors: try again later
    }
    {
        rt::Guard l(g_lock);
        g_user_id = li.user_id;
        rt::str_copy(g_online_name, sizeof g_online_name, li.online_name);
        rt::str_copy(g_avatar_url, sizeof g_avatar_url, li.avatar_url);
    }
    np::basic_on_login(li.friends, li.friends_len);
    packet_done();
    rt::log("rpcn: signed in as %s", c.user);
    set_state(ONLINE, 0);

    uint64_t beat = 0, beat_sent = 0, last_rx = rt::now_us();
    if (send_packet(C_NETWORK_TIME, nullptr, 0, &beat)) beat_sent = rt::now_us();
    else return LOST;
    for (;;) {
        if (restarted()) { rt::log("rpcn: settings changed: signing in again"); return LOST; }
        if (!drain_queue()) return LOST;
        if (!tls::pump(g_tls, 50)) {
            // what arrived before the close still counts
            while (read_some() > 0) packet_done();
            rt::log("rpcn: connection lost (%d)", tls::error(g_tls));
            return LOST;
        }
        for (;;) {
            int r = read_some();
            if (r < 0) return LOST;
            if (r == 0) break;
            last_rx = rt::now_us();
            uint8_t t; uint16_t cmd; uint32_t sz; uint64_t id;
            parse_header(g_hdr, &t, &cmd, &sz, &id);
            if (t == T_REPLY) {
                if (beat && id == beat) {
                    on_time(g_body, g_body_len);
                    beat = 0;
                } else {
                    for (uint32_t i = 0; i < PENDING; i++)
                        if (g_pend[i].id == id) {
                            g_pend[i].id = 0;
                            if (g_pend[i].generic) {
                                // a reply without even the error byte counts as a refusal, not as a lost session
                                static const uint8_t refused = 0xff;
                                if (g_body_len) deliver(g_pend[i].cmd, g_pend[i].cookie, g_body, g_body_len);
                                else deliver(g_pend[i].cmd, g_pend[i].cookie, &refused, 1);
                            } else {
                                on_reply(g_pend[i].cmd, g_pend[i].tag, g_body, g_body_len);
                            }
                            break;
                        }
                }
            } else if (t == T_NOTIFY) {
                on_notify(cmd, g_body, g_body_len);
            }
            packet_done();
        }
        uint64_t now = rt::now_us();
        if (beat && now - beat_sent > (uint64_t)BEAT_WAIT_US) { rt::log("rpcn: the server stopped answering"); return LOST; }
        if (!beat && now - last_rx > (uint64_t)HEARTBEAT_US) {
            if (!send_packet(C_NETWORK_TIME, nullptr, 0, &beat)) return LOST;
            beat_sent = now;
        }
    }
}

// Waits up to `s` seconds; false as soon as restart() was called.
bool pause_s(uint32_t s) {
    for (uint32_t i = 0; i < s * 10; i++) {
        if (restarted()) return false;
        rt::sleep_us(100000);
    }
    return true;
}

void client_main(void *) {
    for (;;) {
        g_session_gen = __atomic_load_n(&g_gen, __ATOMIC_ACQUIRE);
        const np::Cfg &c = np::cfg();
        if (!c.account) {   // nothing to sign in with: wait for the R2 RPCN menu
            set_state(OFF, 0);
            while (!restarted()) rt::sleep_us(200000);
            continue;
        }
        if (c.password[0] && !rpcn_pw::is_hex64(c.password)) {
            rt::log("rpcn: deriving the password hash (slow on the PPU)");
            derive_password(c.password, g_pw);
            // keep only the derived form, in memory and in rpcn.cfg
            np::Cfg *k = (np::Cfg *)rt::alloc(sizeof(np::Cfg));
            if (k) {
                *k = c;
                rt::str_copy(k->password, sizeof k->password, (const char *)g_pw);
                np::cfg_set(*k);
                np::cfg_save(*k);
                rt::mem_set(k, 0, sizeof *k);
                rt::release(k);
            }
        } else {
            derive_password(c.password, g_pw);
        }
        uint32_t backoff_s = 2;
        for (;;) {
            set_state(CONNECTING, 0);
            int refusal = 0;
            uint64_t began = rt::now_us();
            Result r = session(&refusal);
            bool was_online = g_state == ONLINE;
            close_session();
            drop_queue();
            if (was_online) np::basic_on_rpcn_lost();
            if (restarted()) break;
            if (r == REFUSED) {
                rt::log("rpcn: login refused (error %d); waiting for new settings from the R2 RPCN menu", refusal);
                set_state(FAILED, refusal);
                while (!restarted()) rt::sleep_us(200000);
                break;
            }
            if (was_online && rt::now_us() - began > 60000000ull) backoff_s = 2;
            set_state(CONNECTING, was_online ? 1 : 0);   // error 1: a session was lost
            rt::log("rpcn: reconnecting in %u s", backoff_s);
            if (!pause_s(backoff_s)) break;
            backoff_s = backoff_s >= 32 ? 60 : backoff_s * 2;
        }
    }
}

// Queues a request body (taken over). false (and freed) when not online or the queue is full.
bool queue(uint16_t cmd, uint8_t *body, uint32_t len, const char *tag, uint32_t cookie = 0, bool generic = false) {
    {
        rt::Guard l(g_lock);
        if (g_state == ONLINE && g_qh - g_qt < QUEUE) {
            Req &r = g_q[g_qh % QUEUE];
            r.cmd = cmd;
            r.len = len;
            r.body = body;
            rt::str_copy(r.tag, sizeof r.tag, tag ? tag : "");
            r.cookie = cookie;
            r.generic = generic;
            g_qh++;
            return true;
        }
    }
    if (body) rt::release(body);
    return false;
}

}  // namespace

bool start() {
    if (!rt::thread_start(client_main, nullptr, "ps3net_rpcn", 64 * 1024, 1500)) {
        rt::log("rpcn: thread start failed");
        return false;
    }
    return true;
}

void restart() { __atomic_fetch_add(&g_gen, 1u, __ATOMIC_ACQ_REL); }
int state() { return g_state; }
bool server_ok() { return g_server_ok; }
int login_error() { rt::Guard l(g_lock); return g_login_error; }
uint64_t user_id() { rt::Guard l(g_lock); return g_user_id; }
void online_name(char out[49]) { rt::Guard l(g_lock); rt::str_copy(out, 49, g_online_name); }
void avatar_url(char out[128]) { rt::Guard l(g_lock); rt::str_copy(out, 128, g_avatar_url); }
bool server_ip(uint32_t *ip) {
    rt::Guard l(g_lock);
    *ip = g_server_ip;
    return g_have_ip;
}

bool ping_payload(uint8_t out[13]) {
    rt::Guard l(g_lock);
    if (g_state != ONLINE || !g_user_id) return false;
    out[0] = 1;
    rt::put_le64(out + 1, g_user_id);
    rt::put_be32(out + 9, g_local_ip);   // network order
    return true;
}

bool network_tick(uint64_t *tick) {
    rt::Guard l(g_lock);
    if (!g_time_ok) return false;
    *tick = g_time_tick + (rt::now_us() - g_time_mono);
    return true;
}

bool send_message(const char *to, const char com_id[12], uint16_t main_type, uint16_t sub_type, const uint8_t *data,
                  uint32_t len) {
    if (!np::npid_name_ok(to) || len > np::MAX_MESSAGE || (len && !data)) return false;
    // MessageDetails {1 com id, 3 mainType, 4 subType, 8 data} (msgId, features, subject and body left out, as
    // RPCS3's sceNpBasicSendMessage sends them)
    // (called from hooks on the game's stack: both buffers come from our heap)
    const uint32_t mcap = np::MAX_MESSAGE + 48, cap = mcap + 40;
    uint8_t *md = (uint8_t *)rt::alloc(mcap + cap);
    if (!md) return false;
    uint8_t *b = md + mcap;
    PbOut d;
    d.init(md, mcap);
    d.bytes(1, com_id, 12);
    d.wrap(3, main_type);
    d.wrap(4, sub_type);
    d.bytes(8, data, len);
    PbOut q;   // u32 LE length + SendMessageRequest {1 MessageDetails bytes, 2 repeated npid}
    q.init(b + 4, cap - 4);
    q.bytes(1, md, d.n);
    q.str(2, to);
    if (d.err || q.err) { rt::release(md); return false; }
    rt::put_le32(b, q.n);
    uint8_t *body = (uint8_t *)rt::alloc(q.n + 4);
    if (body) rt::mem_copy(body, b, q.n + 4);
    rt::release(md);
    return body && queue(C_SEND_MESSAGE, body, q.n + 4, to);
}

bool set_presence(const char com_id[12], const char *title, const char *status, const char *comment,
                  const uint8_t *data, uint32_t len) {
    // RPCN keeps title < 128, status < 192, comment < 64, data <= 128 bytes
    if ((title && rt::str_len(title) >= 128) || (status && rt::str_len(status) >= 192) ||
        (comment && rt::str_len(comment) >= 64) || len > 128 || (len && !data))
        return false;
    const uint32_t cap = 16 + 128 + 192 + 64 + 128 + 16;
    uint8_t *b = (uint8_t *)rt::alloc(cap);
    if (!b) return false;
    rt::mem_copy(b, com_id, 12);
    PbOut q;
    q.init(b + 16, cap - 16);
    if (title) q.str(1, title);
    if (status) q.str(2, status);
    if (comment) q.str(3, comment);
    q.bytes(4, data, len);
    if (q.err) { rt::release(b); return false; }
    rt::put_le32(b + 12, q.n);
    return queue(C_SET_PRESENCE, b, q.n + 16, nullptr);
}

bool request_ticket(const char *service_id, const uint8_t *cookie, uint32_t cookie_len) {
    uint32_t sl = (uint32_t)rt::str_len(service_id);
    if (!sl || sl > 64 || cookie_len > 1024 || (cookie_len && !cookie)) return false;
    uint32_t n = sl + 1 + 4 + cookie_len;
    uint8_t *b = (uint8_t *)rt::alloc(n);
    if (!b) return false;
    rt::mem_copy(b, service_id, sl + 1);
    rt::put_le32(b + sl + 1, cookie_len);
    if (cookie_len) rt::mem_copy(b + sl + 5, cookie, cookie_len);
    return queue(C_REQUEST_TICKET, b, n, nullptr);
}

namespace {
bool npid_request(uint16_t cmd, const char *npid) {
    if (!np::npid_name_ok(npid)) return false;
    uint32_t n = (uint32_t)rt::str_len(npid) + 1;
    uint8_t *b = (uint8_t *)rt::alloc(n);
    if (!b) return false;
    rt::mem_copy(b, npid, n);
    return queue(cmd, b, n, npid);
}
}  // namespace
bool request_signaling_infos(const char *npid) { return npid_request(C_SIGNALING_INFOS, npid); }
bool request(uint16_t cmd, uint8_t *body, uint32_t len, uint32_t cookie) { return queue(cmd, body, len, nullptr, cookie, true); }
bool add_friend(const char *npid) { return npid_request(C_ADD_FRIEND, npid); }

}  // namespace rpcn
