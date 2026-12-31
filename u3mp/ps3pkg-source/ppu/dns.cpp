// dns.cpp - the game's own name lookups go to the DNS server the player set in the R2 RPCN menu (np::Cfg::dns), the
// way a console with that DNS server in its network settings would resolve them: the community servers answer the
// game's server names with their own address.
//
// Two ways in: most of the game's lookups run its own resolver, which takes the DNS servers from cellNetCtlGetInfo
// (hooked at the end of this file: they answer as the menu's server). The rest use gethostbyname (the game's import),
// also hooked: with a DNS server set, the name is asked of that server (one A query
// over UDP port 53, two tries) and the answer is returned in a hostent of ours, laid out as the PS3's (u32 h_name,
// u32 h_aliases, s32 h_addrtype, s32 h_length, u32 h_addr_list). With no DNS server set, or no answer from it, the
// console's own resolver answers as before. The layer's own lookups (the RPCN server, rt::net_resolve) call the
// import directly and never come here.
// The Last of Us (tlou.h): every name has the address of its servers inside this layer.
#include "np_common.h"
#include "tlou.h"

namespace {

const uint32_t NID_gethostbyname = 0x71f4c717;

rt::Lock g_lock;   // gethostbyname hands out one shared result, like the system's
char g_name[256];
uint8_t g_addr[4];
uint8_t g_list[8];      // {u32 &g_addr, 0}
uint8_t g_aliases[4];   // {0}
uint8_t g_hostent[20];
uint16_t g_id = 0x5543;

// Builds an A query for `name` in out (at least 300 bytes); its length, 0 when the name does not fit.
uint32_t build_query(uint8_t *out, uint16_t id, const char *name) {
    rt::put_be16(out, id);
    rt::put_be16(out + 2, 0x0100);   // standard query, recursion desired
    rt::put_be16(out + 4, 1);        // one question
    rt::mem_set(out + 6, 0, 6);
    uint32_t n = 12;
    const char *p = name;
    while (*p) {
        const char *dot = p;
        while (*dot && *dot != '.') dot++;
        const uint32_t len = (uint32_t)(dot - p);
        if (!len || len > 63 || n + len + 2 > 270) return 0;
        out[n++] = (uint8_t)len;
        rt::mem_copy(out + n, p, len);
        n += len;
        p = *dot ? dot + 1 : dot;
    }
    out[n++] = 0;
    rt::put_be16(out + n, 1);   // type A
    rt::put_be16(out + n + 2, 1);   // class IN
    return n + 4;
}

// Skips a (possibly compressed) name; the offset after it, 0 when it runs past the end.
uint32_t skip_name(const uint8_t *m, uint32_t len, uint32_t at) {
    while (at < len) {
        const uint8_t l = m[at];
        if (!l) return at + 1;
        if ((l & 0xc0) == 0xc0) return at + 2 <= len ? at + 2 : 0;
        at += 1u + l;
    }
    return 0;
}

// The first A record of a reply to our query `id`; false for anything else (an error code, no A record).
bool parse_reply(const uint8_t *m, uint32_t len, uint16_t id, uint32_t *ip) {
    if (len < 12 || rt::get_be16(m) != id || !(m[2] & 0x80) || (m[3] & 0x0f)) return false;
    const uint32_t qd = rt::get_be16(m + 4), an = rt::get_be16(m + 6);
    uint32_t at = 12;
    for (uint32_t i = 0; i < qd; i++) {
        at = skip_name(m, len, at);
        if (!at || at + 4 > len) return false;
        at += 4;
    }
    for (uint32_t i = 0; i < an; i++) {
        at = skip_name(m, len, at);
        if (!at || at + 10 > len) return false;
        const uint16_t type = rt::get_be16(m + at), cls = rt::get_be16(m + at + 2), rdlen = rt::get_be16(m + at + 8);
        at += 10;
        if (at + rdlen > len) return false;
        if (type == 1 && cls == 1 && rdlen == 4) {
            *ip = rt::get_be32(m + at);
            return true;
        }
        at += rdlen;
    }
    return false;
}

bool ask(uint32_t server, const char *name, uint32_t *ip) {
    uint8_t q[300], r[512];
    const int s = rt::net_socket(rt::NET_SOCK_DGRAM);
    if (s < 0) return false;
    bool ok = false;
    rt::SockAddr to;
    to.ip = server;
    to.port = 53;
    for (int attempt = 0; attempt < 2 && !ok; attempt++) {
        const uint16_t id = ++g_id;
        const uint32_t n = build_query(q, id, name);
        if (!n || rt::net_sendto(s, q, n, to) < 0) break;
        const uint64_t end = rt::now_us() + 1500000;
        while (!ok) {
            const uint64_t now = rt::now_us();
            if (now >= end) break;
            rt::PollFd p{s, 1, 0};
            if (rt::net_poll(&p, 1, (int)((end - now) / 1000) + 1) <= 0) break;
            rt::SockAddr from;
            const int got = rt::net_recvfrom(s, r, sizeof r, &from);
            if (got > 0 && from.ip == server) ok = parse_reply(r, (uint32_t)got, id, ip);
        }
    }
    rt::net_close(s);
    return ok;
}

}  // namespace

// The answer to a lookup, in the shared block.
static uint32_t result(const char *name, uint32_t ip) {
    rt::Guard l(g_lock);
    rt::str_copy(g_name, sizeof g_name, name);
    rt::put_be32(g_addr, ip);
    rt::put_be32(g_list, rt::addr(g_addr));
    rt::put_be32(g_list + 4, 0);
    rt::put_be32(g_aliases, 0);
    rt::put_be32(g_hostent, rt::addr(g_name));
    rt::put_be32(g_hostent + 4, rt::addr(g_aliases));
    rt::put_be32(g_hostent + 8, 2);    // AF_INET
    rt::put_be32(g_hostent + 12, 4);
    rt::put_be32(g_hostent + 16, rt::addr(g_list));
    return rt::addr(g_hostent);
}

// gethostbyname(const char *name) -> hostent * (0 = not found)
extern "C" uint32_t ucmr_gethostbyname(uint32_t name_addr) {
    const char *name = name_addr ? (const char *)rt::ptr(name_addr) : nullptr;
    char dns[16];
    rt::str_copy(dns, sizeof dns, np::cfg().dns);
    uint32_t server = 0, ip = 0;
    if (!name || np::parse_ipv4(name, &ip)) return (uint32_t)rt::orig(NID_gethostbyname, name_addr);
    if (tlou::on()) return result(name, tlou::server_address());
    if (!dns[0] || !np::parse_ipv4(dns, &server)) {
        rt::log("dns: %s: the console's resolver (no DNS server set in the R2 RPCN menu)", name);
        return (uint32_t)rt::orig(NID_gethostbyname, name_addr);
    }
    if (!ask(server, name, &ip)) {
        rt::log("dns: the DNS server set in the R2 RPCN menu has no answer for %s: the console's resolver answers", name);
        return (uint32_t)rt::orig(NID_gethostbyname, name_addr);
    }
    rt::log("dns: %s -> %u.%u.%u.%u (the DNS server set in the R2 RPCN menu)", name, ip >> 24, (ip >> 16) & 255,
            (ip >> 8) & 255, ip & 255);
    return result(name, ip);
}
UCMR_HOOK(0x71f4c717, ucmr_gethostbyname)

// cellNetCtlGetInfo(code, info *): the game's own resolver (its server names, the multiplayer config download) asks the
// console for its primary (code 0x13) and secondary (0x14) DNS server and queries them itself. With a DNS server set in
// the R2 RPCN menu, both answers are that server, as if it were in the console's network settings. Every other code,
// and an error from the system, pass through unchanged.
namespace {
bool g_netctl_logged;
}
extern "C" int32_t ucmr_netctl_get_info(int32_t code, uint32_t info) {
    const int32_t r = rt::orig(0x1e585b5du, code, info);
    if (r != 0 || (code != 0x13 && code != 0x14) || !info) return r;
    char dns[16];
    rt::str_copy(dns, sizeof dns, np::cfg().dns);
    uint32_t server = 0;
    if (!dns[0] || !np::parse_ipv4(dns, &server)) return r;
    char *out = (char *)rt::ptr(info);
    rt::mem_set(out, 0, 16);
    rt::str_copy(out, 16, dns);
    if (!g_netctl_logged) {
        g_netctl_logged = true;
        rt::log("dns: the console's DNS servers answer as %s (the DNS server set in the R2 RPCN menu)", dns);
    }
    return r;
}
UCMR_HOOK(0x1e585b5d, ucmr_netctl_get_info)
