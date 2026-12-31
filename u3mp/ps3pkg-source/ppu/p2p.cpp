// p2p.cpp - sys_net replacements for the P2P socket types and the net thread (see p2p.h).
//
// Only sockets created as SOCK_DGRAM_P2P (6) are ours; every call on any other descriptor (and every call while the
// layer is inactive) goes to the original import with the game's registers. socketpoll / socketselect that mix
// both kinds poll the real ones with a zero timeout through the original import and ours directly, until something
// is ready or the timeout ends (1 ms steps). Errors follow the libnet contract: -1 and the thread's sys_net errno
// (written through _sys_net_errno_loc).
//
// sockaddr_in_p2p (16 bytes, big-endian): u8 len, u8 family, u16 port (the peer's UDP port), u32 addr, u16 vport,
// u8 zero[6].
#include "p2p.h"

#include "np_common.h"
#include "rpcn.h"
#include "sig.h"
#include "tlou.h"

namespace p2p {

namespace {

// sys_net values (PS3)
enum : int { E_BADF = 9, E_INVAL = 22, E_MFILE = 24, E_WOULDBLOCK = 35, E_DESTADDRREQ = 39, E_MSGSIZE = 40,
             E_PROTONOSUPPORT = 43, E_OPNOTSUPP = 45, E_ADDRINUSE = 48, E_NETDOWN = 50, E_NOBUFS = 55,
             E_NOTCONN = 57 };
enum : uint32_t { SOL_SOCKET = 0xffff, SO_SNDBUF = 0x1001, SO_RCVBUF = 0x1002, SO_SNDTIMEO = 0x1005,
                  SO_RCVTIMEO = 0x1006, SO_ERROR = 0x1007, SO_TYPE = 0x1008, SO_NBIO = 0x1100 };
enum : uint32_t { MSG_PEEK = 0x2, MSG_DONTWAIT = 0x80 };
enum : int16_t { POLLIN = 1, POLLOUT = 4, POLLRDNORM = 0x40 };
enum : uint32_t { NID_ERRNO_LOC = 0x6005cde1 };
constexpr uint32_t MAX_DGRAM = 65507 - 6;

struct Dgram {
    Dgram *next;
    uint32_t ip;
    uint16_t port, vport;
    uint32_t len;
    uint8_t data[1];
};
struct VSock {
    bool used, bound, nbio, connected;
    uint16_t vport;
    uint32_t cip;
    uint16_t cport, cvport;
    uint64_t rcvtimeo, sndtimeo;   // microseconds, 0 = none
    uint32_t rcvbuf, sndbuf;
    Dgram *head, *tail;
    uint32_t bytes;
};

rt::Lock g_lock;
VSock g_vs[VFD_COUNT];
int g_udp = -1;
uint16_t g_port;
uint32_t g_local_ip;
uint32_t g_pub_ip;
uint16_t g_pub_port;
bool g_pub, g_stream_note;
uint16_t g_next_vport = 30000;
// net thread only
uint8_t g_rx[0x2800];
uint64_t g_next_ping;
bool g_pong;

int32_t fail(int e) {
    uint32_t loc = (uint32_t)rt::import(NID_ERRNO_LOC);
    if (loc) rt::put_be32((uint8_t *)rt::ptr(loc), (uint32_t)e);
    return -1;
}

VSock *vs(int32_t fd) {   // g_lock held
    if (fd < VFD_BASE || fd >= VFD_BASE + VFD_COUNT) return nullptr;
    VSock *v = &g_vs[fd - VFD_BASE];
    return v->used ? v : nullptr;
}
inline bool is_virtual(int32_t fd) { return np::active() && fd >= VFD_BASE && fd < VFD_BASE + VFD_COUNT; }
// A result of tlou.h: a negative one is an error number.
int32_t done(int32_t r) { return r < 0 ? fail(-r) : r; }

bool vport_used(uint16_t vp) {   // g_lock held
    for (uint32_t i = 0; i < VFD_COUNT; i++)
        if (g_vs[i].used && g_vs[i].bound && g_vs[i].vport == vp) return true;
    return false;
}
void auto_bind(VSock &v) {   // g_lock held
    for (uint32_t k = 0; k < 30000 && !v.bound; k++) {
        uint16_t vp = g_next_vport++;
        if (g_next_vport < 30000) g_next_vport = 30000;
        if (!vport_used(vp)) { v.vport = vp; v.bound = true; }
    }
}
void free_queue(VSock &v) {
    Dgram *d = v.head;
    v.head = v.tail = nullptr;
    v.bytes = 0;
    while (d) { Dgram *n = d->next; rt::release(d); d = n; }
}

void put_addr(uint32_t addr, uint32_t lenp, uint32_t ip, uint16_t port, uint16_t vport) {
    if (!addr) return;
    if (lenp) {
        uint8_t *l = (uint8_t *)rt::ptr(lenp);
        if (rt::get_be32(l) < 16) { rt::put_be32(l, 16); return; }
        rt::put_be32(l, 16);
    }
    uint8_t *a = (uint8_t *)rt::ptr(addr);
    rt::mem_set(a, 0, 16);
    a[0] = 16;
    a[1] = 2;   // AF_INET
    rt::put_be16(a + 2, port);
    rt::put_be32(a + 4, ip);
    rt::put_be16(a + 8, vport);
}

uint64_t timeval_us(const uint8_t *t, uint32_t len) {
    if (len >= 16) return rt::get_be64(t) * 1000000ull + rt::get_be64(t + 8);
    if (len >= 8) return (uint64_t)rt::get_be32(t) * 1000000ull + rt::get_be32(t + 4);
    return 0;
}

// Any socket that does not exist for the system: ours above, or a connection of The Last of Us.
bool is_ours(int32_t fd) { return is_virtual(fd) || (np::active() && tlou::is_fd(fd)); }
int32_t first_ours() { return tlou::on() ? (int32_t)tlou::FIRST_FD : (int32_t)VFD_BASE; }
// What can be done with it: tlou::CAN_READ, CAN_WRITE, NO_SOCKET.
uint32_t events(int32_t fd) {   // g_lock held
    if (tlou::is_fd(fd)) return tlou::net_events(fd);
    const VSock *v = vs(fd);
    return !v ? tlou::NO_SOCKET : v->head ? tlou::CAN_WRITE | tlou::CAN_READ : (uint32_t)tlou::CAN_WRITE;
}

int32_t do_recvfrom(int32_t s, uint32_t buf, uint32_t len, uint32_t flags, uint32_t addr, uint32_t lenp) {
    uint64_t deadline = 0;
    bool nonblock;
    {
        rt::Guard l(g_lock);
        VSock *v = vs(s);
        if (!v) return fail(E_BADF);
        nonblock = v->nbio || (flags & MSG_DONTWAIT);
        if (v->rcvtimeo) deadline = rt::now_us() + v->rcvtimeo;
    }
    for (;;) {
        Dgram *d = nullptr;
        uint32_t k = 0;
        {
            rt::Guard l(g_lock);
            VSock *v = vs(s);
            if (!v) return fail(E_BADF);
            if (v->head) {
                d = v->head;
                k = d->len < len ? d->len : len;
                if (flags & MSG_PEEK) {   // copied while the queue holds it
                    if (k && buf) np::to_game(buf, d->data, k);
                    put_addr(addr, lenp, d->ip, d->port, d->vport);
                    return (int32_t)k;
                }
                v->head = d->next;
                if (!v->head) v->tail = nullptr;
                v->bytes -= d->len;
            }
        }
        if (d) {
            if (k && buf) np::to_game(buf, d->data, k);
            put_addr(addr, lenp, d->ip, d->port, d->vport);
            rt::release(d);
            return (int32_t)k;
        }
        if (nonblock || (deadline && rt::now_us() >= deadline)) return fail(E_WOULDBLOCK);
        rt::sleep_us(1000);
    }
}

int32_t do_sendto(int32_t s, uint32_t buf, uint32_t len, uint32_t addr, uint32_t addrlen) {
    uint32_t ip;
    uint16_t port, dvport, svport;
    {
        rt::Guard l(g_lock);
        VSock *v = vs(s);
        if (!v) return fail(E_BADF);
        if (addr) {
            if (addrlen < 16) return fail(E_INVAL);
            const uint8_t *a = (const uint8_t *)rt::ptr(addr);
            port = rt::get_be16(a + 2);
            ip = rt::get_be32(a + 4);
            dvport = rt::get_be16(a + 8);
        } else if (v->connected) {
            ip = v->cip;
            port = v->cport;
            dvport = v->cvport;
        } else {
            return fail(E_DESTADDRREQ);
        }
        if (!v->bound) auto_bind(*v);
        svport = v->vport;
    }
    if (len > MAX_DGRAM) return fail(E_MSGSIZE);
    if (g_udp < 0) return fail(E_NETDOWN);
    if (!port) port = NP_PORT;
    uint8_t *p = (uint8_t *)rt::alloc(len + 6);
    if (!p) return fail(E_NOBUFS);
    put_header(p, dvport, svport, FLAG_DGRAM);
    if (len) np::from_game(p + 6, buf, len);
    rt::SockAddr to;
    to.ip = ip;
    to.port = port;
    int r = rt::net_sendto(g_udp, p, len + 6, to);
    int e = rt::net_errno();
    rt::release(p);
    if (r < 0) return fail(e);
    return (int32_t)len;
}

int32_t tlou_recv(int32_t s, uint32_t buf, uint32_t len, uint32_t flags, uint32_t addr, uint32_t lenp) {
    uint32_t ip = 0;
    uint16_t port = 0;
    const int32_t n = tlou::net_recv(s, (uint8_t *)rt::ptr(buf), len, flags & MSG_PEEK, !(flags & MSG_DONTWAIT), &ip, &port);
    if (n >= 0) put_addr(addr, lenp, ip, port, 0);
    return done(n);
}

void net_main(void *) {
    rt::log("p2p: net thread on UDP %u", g_port);
    for (;;) {
        rt::PollFd p{g_udp, POLLIN, 0};
        rt::net_poll(&p, 1, 5);
        uint64_t now = rt::now_us();
        for (int k = 0; k < 64; k++) {
            rt::SockAddr from;
            int n = rt::net_recvfrom(g_udp, g_rx, sizeof g_rx, &from);
            if (n <= 0) break;
            on_datagram(g_rx, (uint32_t)n, from.ip, from.port, now);
        }
        now = rt::now_us();
        if (now >= g_next_ping) {   // RPCN learns our public address (and keeps the NAT mapping) from this socket
            uint8_t pl[13];
            uint32_t sip;
            if (rpcn::ping_payload(pl) && rpcn::server_ip(&sip)) {
                send_raw(sip, rpcn::UDP_PORT, pl, sizeof pl);
                g_next_ping = now + (g_pong ? 5000000 : 500000);
            } else {
                g_next_ping = now + 500000;
            }
        }
        sig::tick(now);
        sig::deliver();
        if (tlou::on()) tlou::rooms_tick(rt::now_us());
    }
}

}  // namespace

void put_header(uint8_t out[6], uint16_t dst, uint16_t src, uint16_t flags) {
    rt::put_le16(out, dst);
    rt::put_le16(out + 2, src);
    rt::put_le16(out + 4, flags);
}

uint16_t port() { return g_port; }

bool public_address(uint32_t *ip, uint16_t *port) {
    rt::Guard l(g_lock);
    *ip = g_pub_ip;
    *port = g_pub_port;
    return g_pub;
}

bool send_raw(uint32_t ip, uint16_t port, const void *d, uint32_t n) {
    if (g_udp < 0) return false;
    rt::SockAddr to;
    to.ip = ip;
    to.port = port;
    return rt::net_sendto(g_udp, d, n, to) == (int)n;
}

void on_datagram(const uint8_t *b, uint32_t n, uint32_t ip, uint16_t port, uint64_t now) {
    if (n < 3) return;
    uint16_t dst = rt::get_le16(b);
    if (dst == 0) {
        if (b[2] == 0) {   // RPCN's answer to our ping: {00 00 00, u8[4] IPv4, u16 BE port}
            uint32_t sip;
            if (n != 9 || !rpcn::server_ip(&sip) || ip != sip) return;
            uint32_t pip = rt::get_be32(b + 3);
            uint16_t pport = rt::get_be16(b + 7);
            g_pong = true;
            rt::Guard l(g_lock);
            if (!g_pub || pip != g_pub_ip || pport != g_pub_port)
                rt::log("p2p: RPCN sees us at %u.%u.%u.%u:%u", pip >> 24, (pip >> 16) & 255, (pip >> 8) & 255, pip & 255, pport);
            g_pub = true;
            g_pub_ip = pip;
            g_pub_port = pport;
        } else if (b[2] == 1) {
            sig::on_packet(b + 3, n - 3, ip, port, now);
        }
        return;
    }
    if (n < 6) return;
    uint16_t src = rt::get_le16(b + 2), flags = rt::get_le16(b + 4);
    if ((flags & FLAG_STREAM) || !(flags & FLAG_DGRAM)) {
        if (!g_stream_note) { g_stream_note = true; rt::log("p2p: stream P2P datagrams are not supported (dropped)"); }
        return;
    }
    uint32_t len = n - 6;
    if (tlou::on() && dst == tlou::CONTROL_PORT) return tlou::rooms_control(b + 6, len, ip, port);
    rt::Guard l(g_lock);
    for (uint32_t i = 0; i < VFD_COUNT; i++) {
        VSock &v = g_vs[i];
        if (!v.used || !v.bound || v.vport != dst) continue;
        if (v.bytes + len > v.rcvbuf) return;   // the socket's buffer is full: dropped, as UDP does
        Dgram *d = (Dgram *)rt::alloc(sizeof(Dgram) + len);
        if (!d) return;
        d->next = nullptr;
        d->ip = ip;
        d->port = port;
        d->vport = src;
        d->len = len;
        if (len) rt::mem_copy(d->data, b + 6, len);
        if (v.tail) v.tail->next = d;
        else v.head = d;
        v.tail = d;
        v.bytes += len;
        return;
    }
}

bool start() {
    int s = rt::net_socket(rt::NET_SOCK_DGRAM);
    if (s < 0) { rt::log("p2p: UDP socket failed (%d)", rt::net_errno()); return false; }
    rt::SockAddr a;
    for (uint16_t p = NP_PORT; p < NP_PORT + 10; p++) {
        a.ip = 0;
        a.port = p;
        if (rt::net_bind(s, a) == 0) { g_port = p; break; }
    }
    if (!g_port) {
        rt::log("p2p: UDP ports 3658..3667 are all taken");
        rt::net_close(s);
        return false;
    }
    rt::net_nonblock(s);
    rt::net_setopt_int(s, (int)SOL_SOCKET, (int)SO_RCVBUF, 256 * 1024);
    g_udp = s;
    rt::net_local_ip(&g_local_ip);
    if (!rt::thread_start(net_main, nullptr, "ps3net_net", 64 * 1024, 1200)) {
        rt::log("p2p: net thread start failed");
        return false;
    }
    return true;
}

}  // namespace p2p

// ============================================================================================ sys_net hooks
using p2p::VFD_BASE;
using p2p::VFD_COUNT;
using namespace p2p;

// socket(family, type, protocol)
extern "C" int32_t p2p_socket(int32_t family, int32_t type, int32_t protocol) {
    if (np::active() && tlou::on() && (type == rt::NET_SOCK_STREAM || type == rt::NET_SOCK_DGRAM)) return done(tlou::net_open(type));
    if (!np::active() || (type != rt::NET_SOCK_DGRAM_P2P && type != rt::NET_SOCK_STREAM_P2P))
        return rt::orig(0x9c056962, family, type, protocol);
    if (type == rt::NET_SOCK_STREAM_P2P) {
        rt::log("p2p: SOCK_STREAM_P2P requested: not supported");
        return fail(E_PROTONOSUPPORT);
    }
    if (g_udp < 0) return fail(E_NOBUFS);
    rt::Guard l(g_lock);
    for (int32_t i = 0; i < VFD_COUNT; i++) {
        VSock &v = g_vs[i];
        if (v.used) continue;
        rt::mem_set(&v, 0, sizeof v);
        v.used = true;
        v.rcvbuf = 64 * 1024;
        v.sndbuf = 64 * 1024;
        return VFD_BASE + i;
    }
    return fail(E_MFILE);
}
UCMR_HOOK(0x9c056962, p2p_socket)

// bind(s, const sockaddr_in_p2p *addr, socklen_t len)
extern "C" int32_t p2p_bind(int32_t s, uint32_t addr, uint32_t len) {
    if (tlou::is_fd(s)) return 0;
    if (!is_virtual(s)) return rt::orig(0xb0a59804, s, addr, len);
    if (!addr || len < 16) return fail(E_INVAL);
    uint16_t vp = rt::get_be16((const uint8_t *)rt::ptr(addr) + 8);
    rt::Guard l(g_lock);
    VSock *v = vs(s);
    if (!v) return fail(E_BADF);
    if (v->bound) return fail(E_INVAL);
    if (!vp) { auto_bind(*v); return 0; }
    if (vport_used(vp)) return fail(E_ADDRINUSE);
    v->vport = vp;
    v->bound = true;
    rt::log("p2p: socket %d bound to vport %u", s, vp);
    return 0;
}
UCMR_HOOK(0xb0a59804, p2p_bind)

extern "C" int32_t p2p_connect(int32_t s, uint32_t addr, uint32_t len) {
    if (tlou::is_fd(s)) {
        if (!addr || len < 8) return fail(E_INVAL);
        const uint8_t *to = (const uint8_t *)rt::ptr(addr);
        return done(tlou::net_connect(s, rt::get_be32(to + 4), rt::get_be16(to + 2)));
    }
    if (!is_virtual(s)) return rt::orig(0x64f66d35, s, addr, len);
    if (!addr || len < 16) return fail(E_INVAL);
    const uint8_t *a = (const uint8_t *)rt::ptr(addr);
    rt::Guard l(g_lock);
    VSock *v = vs(s);
    if (!v) return fail(E_BADF);
    v->cport = rt::get_be16(a + 2);
    v->cip = rt::get_be32(a + 4);
    v->cvport = rt::get_be16(a + 8);
    v->connected = v->cip != 0;
    if (!v->bound) auto_bind(*v);
    return 0;
}
UCMR_HOOK(0x64f66d35, p2p_connect)

// sendto(s, buf, len, flags, addr, addrlen)
extern "C" int32_t p2p_sendto(int32_t s, uint32_t buf, uint32_t len, uint32_t flags, uint32_t addr, uint32_t addrlen) {
    if (tlou::is_fd(s)) {
        const uint8_t *to = addr && addrlen >= 8 ? (const uint8_t *)rt::ptr(addr) : nullptr;
        return done(tlou::net_send(s, (const uint8_t *)rt::ptr(buf), len, to ? rt::get_be32(to + 4) : 0, to ? rt::get_be16(to + 2) : 0));
    }
    if (!is_virtual(s)) return rt::orig(0x9647570b, s, buf, len, flags, addr, addrlen);
    return do_sendto(s, buf, len, addr, addrlen);
}
UCMR_HOOK(0x9647570b, p2p_sendto)

extern "C" int32_t p2p_send(int32_t s, uint32_t buf, uint32_t len, uint32_t flags) {
    if (tlou::is_fd(s)) return done(tlou::net_send(s, (const uint8_t *)rt::ptr(buf), len, 0, 0));
    if (!is_virtual(s)) return rt::orig(0xdc751b40, s, buf, len, flags);
    return do_sendto(s, buf, len, 0, 0);
}
UCMR_HOOK(0xdc751b40, p2p_send)

// recvfrom(s, buf, len, flags, addr, socklen_t *paddrlen)
extern "C" int32_t p2p_recvfrom(int32_t s, uint32_t buf, uint32_t len, uint32_t flags, uint32_t addr, uint32_t lenp) {
    if (tlou::is_fd(s)) return tlou_recv(s, buf, len, flags, addr, lenp);
    if (!is_virtual(s)) return rt::orig(0x1f953b9f, s, buf, len, flags, addr, lenp);
    return do_recvfrom(s, buf, len, flags, addr, lenp);
}
UCMR_HOOK(0x1f953b9f, p2p_recvfrom)

extern "C" int32_t p2p_recv(int32_t s, uint32_t buf, uint32_t len, uint32_t flags) {
    if (tlou::is_fd(s)) return tlou_recv(s, buf, len, flags, 0, 0);
    if (!is_virtual(s)) return rt::orig(0xfba04f37, s, buf, len, flags);
    return do_recvfrom(s, buf, len, flags, 0, 0);
}
UCMR_HOOK(0xfba04f37, p2p_recv)

// setsockopt(s, level, optname, const void *optval, socklen_t optlen)
extern "C" int32_t p2p_setsockopt(int32_t s, int32_t level, int32_t opt, uint32_t val, uint32_t len) {
    if (tlou::is_fd(s)) {
        if ((uint32_t)level != SOL_SOCKET) return 0;
        if (!val || len < 4) return fail(E_INVAL);
        const uint8_t *p = (const uint8_t *)rt::ptr(val);
        return done(tlou::net_option(s, rt::get_be32(p) != 0, timeval_us(p, len), (uint32_t)opt == SO_NBIO, (uint32_t)opt == SO_RCVTIMEO));
    }
    if (!is_virtual(s)) return rt::orig(0x88f03575, s, level, opt, val, len);
    rt::Guard l(g_lock);
    VSock *v = vs(s);
    if (!v) return fail(E_BADF);
    if ((uint32_t)level != SOL_SOCKET) return 0;
    if (!val || len < 4) return fail(E_INVAL);
    const uint8_t *p = (const uint8_t *)rt::ptr(val);
    switch ((uint32_t)opt) {
    case SO_NBIO: v->nbio = rt::get_be32(p) != 0; break;
    case SO_RCVBUF: v->rcvbuf = rt::get_be32(p) < 2048 ? 2048 : rt::get_be32(p); break;
    case SO_SNDBUF: v->sndbuf = rt::get_be32(p); break;
    case SO_RCVTIMEO: v->rcvtimeo = timeval_us(p, len); break;
    case SO_SNDTIMEO: v->sndtimeo = timeval_us(p, len); break;
    default: break;   // reuse, broadcast, ...: nothing to do for a virtual socket
    }
    return 0;
}
UCMR_HOOK(0x88f03575, p2p_setsockopt)

// getsockopt(s, level, optname, void *optval, socklen_t *optlen)
extern "C" int32_t p2p_getsockopt(int32_t s, int32_t level, int32_t opt, uint32_t val, uint32_t lenp) {
    if (tlou::is_fd(s)) {
        if (!val || !lenp || rt::get_be32((const uint8_t *)rt::ptr(lenp)) < 4) return fail(E_INVAL);
        bool nbio;
        const int32_t type = tlou::net_type(s, &nbio);
        if (type < 0) return done(type);
        const uint32_t v = (uint32_t)level != SOL_SOCKET ? 0 : (uint32_t)opt == SO_NBIO ? nbio : (uint32_t)opt == SO_TYPE ? (uint32_t)type : 0;
        rt::put_be32((uint8_t *)rt::ptr(val), v);   // no error is ever pending: connecting ends at once
        rt::put_be32((uint8_t *)rt::ptr(lenp), 4);
        return 0;
    }
    if (!is_virtual(s)) return rt::orig(0x5a045bd1, s, level, opt, val, lenp);
    rt::Guard l(g_lock);
    VSock *v = vs(s);
    if (!v) return fail(E_BADF);
    if (!val || !lenp || rt::get_be32((const uint8_t *)rt::ptr(lenp)) < 4) return fail(E_INVAL);
    uint32_t r = 0;
    if ((uint32_t)level == SOL_SOCKET) {
        switch ((uint32_t)opt) {
        case SO_NBIO: r = v->nbio; break;
        case SO_RCVBUF: r = v->rcvbuf; break;
        case SO_SNDBUF: r = v->sndbuf; break;
        case SO_TYPE: r = (uint32_t)rt::NET_SOCK_DGRAM_P2P; break;
        default: r = 0; break;   // SO_ERROR and the rest
        }
    }
    rt::put_be32((uint8_t *)rt::ptr(val), r);
    rt::put_be32((uint8_t *)rt::ptr(lenp), 4);
    return 0;
}
UCMR_HOOK(0x5a045bd1, p2p_getsockopt)

// getsockname(s, sockaddr_in_p2p *addr, socklen_t *paddrlen)
extern "C" int32_t p2p_getsockname(int32_t s, uint32_t addr, uint32_t lenp) {
    if (tlou::is_fd(s)) {
        if (!addr || !lenp) return fail(E_INVAL);
        put_addr(addr, lenp, g_local_ip, 0, 0);
        return 0;
    }
    if (!is_virtual(s)) return rt::orig(0x13efe7f5, s, addr, lenp);
    if (!addr || !lenp) return fail(E_INVAL);
    uint16_t vp;
    {
        rt::Guard l(g_lock);
        VSock *v = vs(s);
        if (!v) return fail(E_BADF);
        vp = v->vport;
    }
    put_addr(addr, lenp, g_local_ip, g_port, vp);
    return 0;
}
UCMR_HOOK(0x13efe7f5, p2p_getsockname)

extern "C" int32_t p2p_getpeername(int32_t s, uint32_t addr, uint32_t lenp) {
    if (tlou::is_fd(s)) {
        uint32_t ip;
        uint16_t port;
        if (!addr || !lenp) return fail(E_INVAL);
        if (!tlou::net_peer(s, &ip, &port)) return fail(E_NOTCONN);
        put_addr(addr, lenp, ip, port, 0);
        return 0;
    }
    if (!is_virtual(s)) return rt::orig(0xf9ec2db6, s, addr, lenp);
    if (!addr || !lenp) return fail(E_INVAL);
    rt::Guard l(g_lock);
    VSock *v = vs(s);
    if (!v) return fail(E_BADF);
    if (!v->connected) return fail(E_NOTCONN);
    put_addr(addr, lenp, v->cip, v->cport, v->cvport);
    return 0;
}
UCMR_HOOK(0xf9ec2db6, p2p_getpeername)

extern "C" int32_t p2p_shutdown(int32_t s, int32_t how) {
    if (tlou::is_fd(s)) return done(tlou::net_shutdown(s));
    if (!is_virtual(s)) return rt::orig(0xa50777c6, s, how);
    rt::Guard l(g_lock);
    return vs(s) ? 0 : fail(E_BADF);
}
UCMR_HOOK(0xa50777c6, p2p_shutdown)

extern "C" int32_t p2p_socketclose(int32_t s) {
    if (tlou::is_fd(s)) return done(tlou::net_close(s));
    if (!is_virtual(s)) return rt::orig(0x6db6e8cd, s);
    rt::Guard l(g_lock);
    VSock *v = vs(s);
    if (!v) return fail(E_BADF);
    free_queue(*v);
    v->used = false;
    return 0;
}
UCMR_HOOK(0x6db6e8cd, p2p_socketclose)

extern "C" int32_t p2p_listen(int32_t s, int32_t backlog) {
    if (tlou::is_fd(s)) return 0;
    if (!is_virtual(s)) return rt::orig(0x28e208bb, s, backlog);
    return fail(E_OPNOTSUPP);
}
UCMR_HOOK(0x28e208bb, p2p_listen)

extern "C" int32_t p2p_accept(int32_t s, uint32_t addr, uint32_t lenp) {
    if (tlou::is_fd(s)) return done(tlou::net_accept(s));
    if (!is_virtual(s)) return rt::orig(0xc94f6939, s, addr, lenp);
    return fail(E_OPNOTSUPP);
}
UCMR_HOOK(0xc94f6939, p2p_accept)

// sys_net_get_sockinfo(s, sys_net_sockinfo_t *p, n): no record for a virtual socket
extern "C" int32_t p2p_get_sockinfo(int32_t s, uint32_t p, int32_t n) {
    if (!is_ours(s)) return rt::orig(0x3b27c780, s, p, n);
    return 0;
}
UCMR_HOOK(0x3b27c780, p2p_get_sockinfo)

// socketpoll(sys_net_pollfd *fds {s32 fd; s16 events; s16 revents}, u32 nfds, s32 ms)
extern "C" int32_t p2p_socketpoll(uint32_t fds, uint32_t nfds, int32_t ms) {
    if (!np::active() || !fds || !nfds || nfds > 1024) return rt::orig(0x051ee3ee, fds, nfds, ms);
    uint8_t *f = (uint8_t *)rt::ptr(fds);
    uint32_t nv = 0;
    for (uint32_t i = 0; i < nfds; i++) if (is_ours((int32_t)rt::get_be32(f + i * 8))) nv++;
    if (!nv) return rt::orig(0x051ee3ee, fds, nfds, ms);
    uint32_t nr = nfds - nv;
    uint8_t *tmp = nr ? (uint8_t *)rt::alloc(nr * 8) : nullptr;
    if (nr && !tmp) return fail(E_NOBUFS);
    uint64_t end = ms > 0 ? rt::now_us() + (uint64_t)ms * 1000 : 0;
    int32_t count;
    for (;;) {
        count = 0;
        if (nr) {
            uint32_t k = 0;
            for (uint32_t i = 0; i < nfds; i++) {
                uint8_t *e = f + i * 8;
                if (is_ours((int32_t)rt::get_be32(e))) continue;
                rt::mem_copy(tmp + k * 8, e, 6);
                rt::put_be16(tmp + k * 8 + 6, 0);
                k++;
            }
            int32_t r = rt::orig(0x051ee3ee, rt::addr(tmp), nr, 0);
            if (r < 0) { rt::release(tmp); return r; }
        }
        uint32_t k = 0;
        {
            rt::Guard l(g_lock);
            for (uint32_t i = 0; i < nfds; i++) {
                uint8_t *e = f + i * 8;
                int32_t fd = (int32_t)rt::get_be32(e);
                int16_t ev = (int16_t)rt::get_be16(e + 4), re = 0;
                if (is_ours(fd)) {
                    const uint32_t can = events(fd);
                    if (can & tlou::NO_SOCKET) re = 0x20;   // POLLNVAL
                    else {
                        if (can & tlou::CAN_READ) re |= ev & (POLLIN | POLLRDNORM);
                        if (can & tlou::CAN_WRITE) re |= ev & POLLOUT;
                    }
                } else {
                    re = (int16_t)rt::get_be16(tmp + k * 8 + 6);
                    k++;
                }
                rt::put_be16(e + 6, (uint16_t)re);
                if (re) count++;
            }
        }
        if (count || ms == 0 || (ms > 0 && rt::now_us() >= end)) break;
        rt::sleep_us(1000);
    }
    rt::release(tmp);
    return count;
}
UCMR_HOOK(0x051ee3ee, p2p_socketpoll)

// socketselect(nfds, fd_set *r, fd_set *w, fd_set *e, sys_net_timeval *timeout {s64 sec; s64 usec})
// fd_set: 32 big-endian u32 words, bit (fd & 31) of word fd >> 5.
extern "C" int32_t p2p_socketselect(int32_t nfds, uint32_t rs, uint32_t ws, uint32_t es, uint32_t timeout) {
    if (!np::active() || nfds <= first_ours()) return rt::orig(0x3f09e20a, nfds, rs, ws, es, timeout);
    auto bit = [](const uint8_t *set, int fd) { return (rt::get_be32(set + (fd >> 5) * 4) >> (fd & 31)) & 1; };
    auto setbit = [](uint8_t *set, int fd, bool on) {
        uint32_t w = rt::get_be32(set + (fd >> 5) * 4);
        w = on ? w | (1u << (fd & 31)) : w & ~(1u << (fd & 31));
        rt::put_be32(set + (fd >> 5) * 4, w);
    };
    uint8_t *sets[3] = {rs ? (uint8_t *)rt::ptr(rs) : nullptr, ws ? (uint8_t *)rt::ptr(ws) : nullptr,
                        es ? (uint8_t *)rt::ptr(es) : nullptr};
    bool any = false;
    int top = nfds < VFD_BASE + VFD_COUNT ? nfds : VFD_BASE + VFD_COUNT;
    for (int s = 0; s < 3; s++)
        for (int fd = first_ours(); fd < top && sets[s]; fd++) if (bit(sets[s], fd)) any = true;
    if (!any) return rt::orig(0x3f09e20a, nfds, rs, ws, es, timeout);
    // [3 x 128] working sets + [3 x 128] the request + 16 bytes of zero timeout
    uint8_t *work = (uint8_t *)rt::alloc_zero(3 * 128 * 2 + 16);
    if (!work) return fail(E_NOBUFS);
    uint8_t *req = work + 3 * 128, *tz = work + 6 * 128;
    for (int s = 0; s < 3; s++) if (sets[s]) rt::mem_copy(req + s * 128, sets[s], 128);
    uint64_t wait = timeout ? timeval_us((const uint8_t *)rt::ptr(timeout), 16) : 0;
    uint64_t end = rt::now_us() + wait;
    int32_t count;
    for (;;) {
        bool real = false;
        for (int s = 0; s < 3; s++) {
            if (!sets[s]) continue;
            rt::mem_copy(work + s * 128, req + s * 128, 128);
            for (int fd = first_ours(); fd < VFD_BASE + VFD_COUNT; fd++) setbit(work + s * 128, fd, false);
            for (int w = 0; w < 32 && !real; w++) if (rt::get_be32(work + s * 128 + w * 4)) real = true;
        }
        count = 0;
        if (real) {
            count = rt::orig(0x3f09e20a, nfds, rs ? rt::addr(work) : 0u, ws ? rt::addr(work + 128) : 0u,
                             es ? rt::addr(work + 256) : 0u, rt::addr(tz));
            if (count < 0) { rt::release(work); return count; }
        } else {
            for (int s = 0; s < 3; s++) if (sets[s]) rt::mem_set(work + s * 128, 0, 128);
        }
        {
            rt::Guard l(g_lock);
            for (int fd = first_ours(); fd < top; fd++) {
                const uint32_t can = events(fd);
                bool r = sets[0] && bit(req, fd) && (can & tlou::CAN_READ);
                bool w = sets[1] && bit(req + 128, fd) && (can & tlou::CAN_WRITE);
                if (r) { setbit(work, fd, true); count++; }
                if (w) { setbit(work + 128, fd, true); count++; }
            }
        }
        if (count || (timeout && rt::now_us() >= end)) break;
        rt::sleep_us(1000);
    }
    for (int s = 0; s < 3; s++) if (sets[s]) rt::mem_copy(sets[s], work + s * 128, 128);
    rt::release(work);
    return count;
}
UCMR_HOOK(0x3f09e20a, p2p_socketselect)
