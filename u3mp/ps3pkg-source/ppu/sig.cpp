// sig.cpp - the signaling state machine (see sig.h). Rules as RPCS3 applies them on the wire, from our own code and
// notes (online-source/u2_online.cpp send_sig / signaling / udp_tick; helper "v7.253 link"; RPCN-MATCHING2.md 5.3):
//   - CONNECT every 200 ms until CONNECT_ACK, a new sender stamp each time; ACTIVE (ESTABLISHED) only when OUR
//     CONNECT is answered; every CONNECT_ACK gets a CONFIRM.
//   - a CONNECT is answered at once with CONNECT_ACK (its stamp echoed), repeated every 200 ms until a CONFIRM;
//     the peer's CONFIRM means "peer activated" (EXT_PEER_ACTIVATED, EXT_MUTUAL_ACTIVATED once both sides are).
//   - PING 500 ms after activation, every 500 ms until a PONG, then every 10 s; FINISHED every 500 ms until
//     FINISHED_ACK; INFO x10, 200 ms apart, toward a player RPCN says looked us up (notification 12).
//   - CONNECT, CONNECT_ACK, CONFIRM and INFO move a peer's address to the packet's source.
//   - 60 s without any signaling packet from a peer: the link is dead (DEAD / TIMEOUT); game datagrams do not count.
//   - packets from an unknown NP ID are ignored unless they are CONNECT, INFO or FINISHED (acknowledged).
#include "sig.h"

#include "np_common.h"
#include "p2p.h"
#include "rpcn.h"

namespace sig {

namespace {

constexpr uint32_t MAX_CTX = 8, MAX_PEERS = 32, MAX_EVENTS = 64;
constexpr uint64_t MS = 1000, S = 1000000;

struct Ctx {
    bool used;
    uint32_t handler, arg, ext_handler, ext_arg;
};
struct Peer {
    char npid[17];          // "" = free
    uint32_t conn_id;       // 0 until the game or the peer activated the connection
    uint32_t ctx;           // the context that gets this peer's events (1-based)
    uint32_t ip;            // where our packets go (host order)
    uint16_t port;
    bool proven;            // the address came from a packet of the peer (not from RPCN)
    uint32_t mapped_ip;     // how the peer sees us (its CONNECT_ACK / CONFIRM)
    uint16_t mapped_port;
    bool we_connect;        // the game activated it
    bool active;            // our CONNECT was answered
    bool peer_activated;    // the peer's CONFIRM arrived
    bool acking;            // CONNECT_ACK resends until a CONFIRM
    uint64_t ack_ts;
    bool lookup, lookup_busy;
    uint32_t lookups_left;
    bool finishing;
    uint64_t fin_until;
    uint32_t info_left;
    uint64_t next_connect, next_ack, next_ping, next_info, next_fin, next_lookup;
    uint64_t last_rx;       // 0: no 60-s timer
    uint32_t rtt[6], nrtt, rtt_at;
};
struct Ev {
    uint32_t ctx, conn;
    int32_t event, error;
    bool ext;
};

struct NetReq {
    uint32_t ctx, req;              // req 0 = free
    NetInfo info;
};
constexpr uint32_t MAX_NETREQ = 8;

rt::Lock g_lock;
Ctx g_ctx[MAX_CTX];
Peer g_peers[MAX_PEERS];
Ev g_ev[MAX_EVENTS];
uint32_t g_eh, g_et;
uint32_t g_next_conn = 1;
NetReq g_netreq[MAX_NETREQ];
uint32_t g_next_netreq;

const char *me() { return np::cfg().user; }

void event(Peer &p, int32_t ev, int32_t err, bool ext) {   // g_lock held
    if (!p.ctx || !p.conn_id) return;
    if (g_eh - g_et >= MAX_EVENTS) g_et++;
    g_ev[g_eh % MAX_EVENTS] = Ev{p.ctx, p.conn_id, ev, err, ext};
    g_eh++;
}

uint32_t first_ctx() {
    for (uint32_t i = 0; i < MAX_CTX; i++)
        if (g_ctx[i].used) return i + 1;
    return 0;
}
bool ctx_ok(uint32_t id) { return id >= 1 && id <= MAX_CTX && g_ctx[id - 1].used; }

Peer *find(const char *npid) {
    for (uint32_t i = 0; i < MAX_PEERS; i++)
        if (g_peers[i].npid[0] && !rt::str_cmp(g_peers[i].npid, npid)) return &g_peers[i];
    return nullptr;
}
Peer *find_conn(uint32_t conn) {
    if (!conn) return nullptr;
    for (uint32_t i = 0; i < MAX_PEERS; i++)
        if (g_peers[i].npid[0] && g_peers[i].conn_id == conn) return &g_peers[i];
    return nullptr;
}
Peer *make(const char *npid) {
    Peer *p = find(npid);
    if (p) return p;
    Peer *idle = nullptr;
    for (uint32_t i = 0; i < MAX_PEERS; i++) {
        Peer &q = g_peers[i];
        if (!q.npid[0]) { p = &q; break; }
        // reuse a record nobody uses (no activation, no timers) when the table is full
        if (!idle && !q.we_connect && !q.peer_activated && !q.acking && !q.finishing && !q.info_left) idle = &q;
    }
    if (!p) p = idle;
    if (!p) return nullptr;
    rt::mem_set(p, 0, sizeof *p);
    rt::str_copy(p->npid, sizeof p->npid, npid);
    return p;
}
void ensure_conn(Peer &p, uint32_t ctx) {
    if (!p.conn_id) p.conn_id = g_next_conn++;
    if (!p.ctx || !ctx_ok(p.ctx)) p.ctx = ctx ? ctx : first_ctx();
}

void send(Peer &p, uint32_t cmd, uint64_t ts_sender, uint64_t ts_receiver) {
    if (!p.ip || !p.port) return;
    uint8_t b[3 + PACKET];
    build(b, cmd, ts_sender ? ts_sender : rt::now_us(), ts_receiver, p.ip, p.port, me());
    p2p::send_raw(p.ip, p.port, b, sizeof b);
}

void rtt_add(Peer &p, uint64_t sent, uint64_t now) {
    if (!sent || sent > now || now - sent > 10 * S) return;
    p.rtt[p.rtt_at] = (uint32_t)(now - sent);
    p.rtt_at = (p.rtt_at + 1) % 6;
    if (p.nrtt < 6) p.nrtt++;
}
uint32_t rtt_avg(const Peer &p) {
    if (!p.nrtt) return 0;
    uint32_t s = 0;
    for (uint32_t i = 0; i < p.nrtt; i++) s += p.rtt[i];
    return s / p.nrtt;
}

// The link ends without the peer's word (time-out) or on its FINISHED.
void drop_link(Peer &p, int32_t error) {
    if (p.we_connect) event(p, EV_DEAD, error, false);
    if (p.peer_activated) event(p, EV_EXT_PEER_DEACTIVATED, 0, true);
    p.we_connect = p.active = p.peer_activated = p.acking = false;
    p.lookup = false;
    p.last_rx = 0;
}

void start_connect(Peer &p, uint64_t now) {
    p.lookup = false;
    p.last_rx = now;   // the 60-s rule runs from the first CONNECT
    p.next_connect = now;
}

}  // namespace

// ============================================================================================ packets
void build(uint8_t out[75], uint32_t cmd, uint64_t ts_sender, uint64_t ts_receiver, uint32_t to_ip, uint16_t to_port,
           const char *my_npid) {
    rt::mem_set(out, 0, 75);
    out[2] = 1;   // vport 0, subset 1: signaling
    uint8_t *s = out + 3;
    s[0] = 'S'; s[1] = 'I'; s[2] = 'G'; s[3] = 'N';
    rt::put_le32(s + 4, VERSION);
    rt::put_le64(s + 8, ts_sender);
    rt::put_le64(s + 16, ts_receiver);
    rt::put_le32(s + 24, cmd);
    rt::put_be32(s + 28, to_ip);   // network order
    rt::put_le16(s + 32, to_port);
    np::npid_write(s + 34, my_npid);
}

bool parse(const uint8_t *s, uint32_t n, uint32_t *cmd, uint64_t *ts_sender, uint64_t *ts_receiver, char npid[17],
           uint32_t *sent_ip, uint16_t *sent_port) {
    if (n != PACKET || s[0] != 'S' || s[1] != 'I' || s[2] != 'G' || s[3] != 'N') return false;
    if (rt::get_le32(s + 4) != VERSION) return false;
    *ts_sender = rt::get_le64(s + 8);
    *ts_receiver = rt::get_le64(s + 16);
    *cmd = rt::get_le32(s + 24);
    *sent_ip = rt::get_be32(s + 28);
    *sent_port = rt::get_le16(s + 32);
    return *cmd <= S_INFO && np::npid_read(s + 34, npid);
}

// ============================================================================================ net thread
void init() {}

void on_packet(const uint8_t *s, uint32_t n, uint32_t ip, uint16_t port, uint64_t now) {
    uint32_t cmd, sip;
    uint64_t ts_s, ts_r;
    uint16_t sport;
    char npid[17];
    if (!parse(s, n, &cmd, &ts_s, &ts_r, npid, &sip, &sport)) return;
    if (!rt::str_cmp(npid, me())) return;   // our own packet (loopback)
    rt::Guard l(g_lock);
    Peer *pp = find(npid);
    if (!pp) {
        if (cmd == S_FINISHED) {   // acknowledged, nothing kept
            Peer tmp;
            rt::mem_set(&tmp, 0, sizeof tmp);
            tmp.ip = ip;
            tmp.port = port;
            send(tmp, S_FINISHED_ACK, 0, now);
            return;
        }
        if (cmd != S_CONNECT && cmd != S_INFO) return;
        pp = make(npid);
        if (!pp) return;
    }
    Peer &p = *pp;
    if (cmd == S_CONNECT || cmd == S_CONNECT_ACK || cmd == S_CONFIRM || cmd == S_INFO) {
        p.ip = ip;
        p.port = port;
        p.proven = true;
    }
    p.last_rx = now;
    switch (cmd) {
    case S_CONNECT:
        p.ack_ts = ts_s;
        send(p, S_CONNECT_ACK, ts_s, now);
        p.acking = true;
        p.next_ack = now + 200 * MS;
        // our own CONNECT waited for an address: it has one now
        if (p.we_connect && !p.active && p.lookup) start_connect(p, now);
        break;
    case S_CONNECT_ACK:
        rtt_add(p, ts_s, now);
        p.mapped_ip = sip;
        p.mapped_port = sport;
        send(p, S_CONFIRM, 0, ts_r);
        if (p.we_connect && !p.active) {
            p.active = true;
            p.next_ping = now + 500 * MS;
            event(p, EV_ESTABLISHED, 0, false);
            if (p.peer_activated) event(p, EV_EXT_MUTUAL_ACTIVATED, 0, true);
            rt::log("sig: %s established (rtt %u us)", p.npid, rtt_avg(p));
        }
        break;
    case S_CONFIRM:
        rtt_add(p, ts_r, now);
        p.mapped_ip = sip;
        p.mapped_port = sport;
        p.acking = false;
        if (!p.peer_activated) {
            p.peer_activated = true;
            ensure_conn(p, 0);
            if (!p.next_ping) p.next_ping = now + 500 * MS;
            event(p, EV_EXT_PEER_ACTIVATED, 0, true);
            if (p.active) event(p, EV_EXT_MUTUAL_ACTIVATED, 0, true);
        }
        break;
    case S_PING:
        send(p, S_PONG, ts_s, now);
        break;
    case S_PONG:
        rtt_add(p, ts_s, now);
        p.next_ping = now + 10 * S;
        break;
    case S_FINISHED:
        send(p, S_FINISHED_ACK, 0, now);
        drop_link(p, (int32_t)np::SIG_ERROR_TERMINATED_BY_PEER);
        break;
    case S_FINISHED_ACK:
        p.finishing = false;
        break;
    case S_INFO:
        if (p.we_connect && !p.active && p.lookup) start_connect(p, now);
        break;
    default:
        break;
    }
}

void tick(uint64_t now) {
    rt::Guard l(g_lock);
    for (uint32_t i = 0; i < MAX_PEERS; i++) {
        Peer &p = g_peers[i];
        if (!p.npid[0]) continue;
        if (p.lookup && !p.lookup_busy && now >= p.next_lookup && rpcn::state() == rpcn::ONLINE) {
            if (rpcn::request_signaling_infos(p.npid)) p.lookup_busy = true;
            else p.next_lookup = now + 3 * S;
        }
        if (p.we_connect && !p.active && !p.lookup && now >= p.next_connect) {
            send(p, S_CONNECT, 0, 0);
            p.next_connect = now + 200 * MS;
        }
        if (p.acking && now >= p.next_ack) {
            send(p, S_CONNECT_ACK, p.ack_ts, now);
            p.next_ack = now + 200 * MS;
        }
        if (p.info_left && now >= p.next_info) {
            send(p, S_INFO, 0, 0);
            p.info_left--;
            p.next_info = now + 200 * MS;
        }
        if ((p.active || p.peer_activated) && p.next_ping && now >= p.next_ping) {
            send(p, S_PING, 0, 0);
            p.next_ping = now + 500 * MS;   // a PONG moves it to 10 s
        }
        if (p.finishing && now >= p.next_fin) {
            if (now > p.fin_until) p.finishing = false;
            else {
                send(p, S_FINISHED, 0, 0);
                p.next_fin = now + 500 * MS;
            }
        }
        if (p.last_rx && now - p.last_rx > 60 * S && (p.we_connect || p.peer_activated || p.acking)) {
            rt::log("sig: %s timed out", p.npid);
            if (p.we_connect || p.peer_activated) send(p, S_FINISHED, 0, 0);   // once (the 60-s rule ends it)
            p.finishing = false;
            drop_link(p, (int32_t)np::SIG_ERROR_TIMEOUT);
        }
    }
}

void deliver() {
    for (;;) {
        Ev e;
        uint32_t opd, arg;
        {
            rt::Guard l(g_lock);
            if (g_et == g_eh) return;
            e = g_ev[g_et % MAX_EVENTS];
            g_et++;
            if (!ctx_ok(e.ctx)) continue;
            const Ctx &c = g_ctx[e.ctx - 1];
            opd = e.ext ? c.ext_handler : c.handler;
            arg = e.ext ? c.ext_arg : c.arg;
        }
        // SceNpSignalingHandler(u32 ctx_id, u32 subject_id, s32 event, s32 error_code, void *arg)
        if (opd) rt::call(opd, e.ctx, e.conn, np::sx(e.event), np::sx(e.error), arg);
    }
}

// ============================================================================================ RPCN thread
void on_infos(const char *npid, bool ok, uint32_t ip, uint16_t port) {
    rt::Guard l(g_lock);
    Peer *p = find(npid);
    if (!p) return;
    p->lookup_busy = false;
    if (!p->lookup) return;
    uint64_t now = rt::now_us();
    if (ok && ip && port) {
        if (!p->proven) { p->ip = ip; p->port = port; }
        start_connect(*p, now);
        return;
    }
    // not found / 0.0.0.0 (the player has not pinged RPCN yet): asked again a few times; meanwhile the peer's own
    // CONNECT or INFO gives the address
    if (p->lookups_left) p->lookups_left--;
    if (p->lookups_left) p->next_lookup = now + 3 * S;
    else p->lookup_busy = true;   // no more asking; stays pending without the 60-s timer
}

void on_helper(const char *npid, uint32_t ip, uint16_t port) {
    if (!rt::str_cmp(npid, me()) || !ip || !port) return;
    rt::Guard l(g_lock);
    Peer *p = make(npid);
    if (!p) return;
    if (!p->proven) { p->ip = ip; p->port = port; }
    p->info_left = 10;
    p->next_info = 0;
    if (!p->last_rx) p->last_rx = rt::now_us();
}

bool peer_address(const char *npid, uint32_t *ip, uint16_t *port) {
    rt::Guard l(g_lock);
    const Peer *p = find(npid);
    if (!p || !p->ip || !p->port) return false;
    *ip = p->ip;
    *port = p->port;
    return true;
}
bool peer_at(uint32_t ip, uint16_t port, char npid[17]) {
    rt::Guard l(g_lock);
    for (const Peer &p : g_peers) {
        if (!p.npid[0] || p.ip != ip || p.port != port) continue;
        rt::str_copy(npid, 17, p.npid);
        return true;
    }
    return false;
}

// ============================================================================================ API
int32_t create_ctx(uint32_t handler, uint32_t arg, uint32_t *ctx_id) {
    rt::Guard l(g_lock);
    for (uint32_t i = 0; i < MAX_CTX; i++)
        if (!g_ctx[i].used) {
            g_ctx[i] = Ctx{true, handler, arg, 0, 0};
            *ctx_id = i + 1;
            return 0;
        }
    return (int32_t)np::SIG_ERROR_CTX_MAX;
}

int32_t destroy_ctx(uint32_t ctx_id) {
    rt::Guard l(g_lock);
    if (!ctx_ok(ctx_id)) return (int32_t)np::SIG_ERROR_CTX_NOT_FOUND;
    uint64_t now = rt::now_us();
    for (uint32_t i = 0; i < MAX_PEERS; i++) {   // its connections end (FINISHED, no events)
        Peer &p = g_peers[i];
        if (!p.npid[0] || p.ctx != ctx_id) continue;
        if (p.we_connect || p.peer_activated) {
            p.finishing = true;
            p.next_fin = now;
            p.fin_until = now + 10 * S;
        }
        p.we_connect = p.active = p.peer_activated = p.acking = p.lookup = false;
        p.ctx = 0;
    }
    g_ctx[ctx_id - 1].used = false;
    return 0;
}

int32_t add_ext_handler(uint32_t ctx_id, uint32_t handler, uint32_t arg) {
    rt::Guard l(g_lock);
    if (!ctx_ok(ctx_id)) return (int32_t)np::SIG_ERROR_CTX_NOT_FOUND;
    g_ctx[ctx_id - 1].ext_handler = handler;
    g_ctx[ctx_id - 1].ext_arg = arg;
    return 0;
}

int32_t activate(uint32_t ctx_id, const char *npid, uint32_t *conn_id) {
    if (!np::npid_name_ok(npid)) return (int32_t)np::SIG_ERROR_INVALID_ARGUMENT;
    if (!rt::str_cmp(npid, me())) return (int32_t)np::SIG_ERROR_OWN_NP_ID;
    rt::Guard l(g_lock);
    if (!ctx_ok(ctx_id)) return (int32_t)np::SIG_ERROR_CTX_NOT_FOUND;
    Peer *p = make(npid);
    if (!p) return (int32_t)np::SIG_ERROR_TOO_MANY_CONN;
    ensure_conn(*p, ctx_id);
    p->ctx = ctx_id;
    *conn_id = p->conn_id;
    if (p->we_connect) return 0;   // already activated (pending or active)
    p->we_connect = true;
    p->active = false;
    uint64_t now = rt::now_us();
    if (p->ip && p->port) {
        start_connect(*p, now);
    } else {
        p->lookup = true;
        p->lookup_busy = false;
        p->lookups_left = 10;
        p->next_lookup = 0;
        p->last_rx = 0;   // no 60-s timer until there is an address
    }
    rt::log("sig: activate %s (connection %u)", npid, p->conn_id);
    return 0;
}

int32_t terminate(uint32_t ctx_id, uint32_t conn_id) {
    rt::Guard l(g_lock);
    if (!ctx_ok(ctx_id)) return (int32_t)np::SIG_ERROR_CTX_NOT_FOUND;
    Peer *p = find_conn(conn_id);
    if (!p) return (int32_t)np::SIG_ERROR_CONN_NOT_FOUND;
    if (p->we_connect || p->peer_activated) {
        uint64_t now = rt::now_us();
        p->finishing = true;
        p->next_fin = now;
        p->fin_until = now + 60 * S;
        if (p->we_connect) event(*p, EV_DEAD, (int32_t)np::SIG_ERROR_TERMINATED_BY_MYSELF, false);
    }
    p->we_connect = p->active = p->peer_activated = p->acking = p->lookup = false;
    p->last_rx = 0;
    return 0;
}

int32_t conn_from_npid(uint32_t ctx_id, const char *npid, uint32_t *conn_id) {
    rt::Guard l(g_lock);
    if (!ctx_ok(ctx_id)) return (int32_t)np::SIG_ERROR_CTX_NOT_FOUND;
    Peer *p = find(npid);
    if (!p || !p->conn_id) return (int32_t)np::SIG_ERROR_CONN_NOT_FOUND;
    *conn_id = p->conn_id;
    return 0;
}

int32_t info(uint32_t ctx_id, uint32_t conn_id, Info *o) {
    rt::Guard l(g_lock);
    if (!ctx_ok(ctx_id)) return (int32_t)np::SIG_ERROR_CTX_NOT_FOUND;
    Peer *p = find_conn(conn_id);
    if (!p) return (int32_t)np::SIG_ERROR_CONN_NOT_FOUND;
    o->status = p->we_connect ? (p->active ? CONN_ACTIVE : CONN_PENDING) : CONN_INACTIVE;
    rt::str_copy(o->npid, sizeof o->npid, p->npid);
    o->ip = p->ip;
    o->port = p->port;
    o->mapped_ip = p->mapped_ip;
    o->mapped_port = p->mapped_port;
    o->rtt_us = rtt_avg(*p);
    return 0;
}

int32_t peer_netinfo(uint32_t ctx_id, const char *npid, uint32_t *req_id) {
    if (!np::npid_name_ok(npid)) return (int32_t)np::SIG_ERROR_INVALID_ARGUMENT;
    rt::Guard l(g_lock);
    if (!ctx_ok(ctx_id)) return (int32_t)np::SIG_ERROR_CTX_NOT_FOUND;
    NetReq *r = nullptr;
    for (uint32_t i = 0; i < MAX_NETREQ && !r; i++)
        if (!g_netreq[i].req) r = &g_netreq[i];
    if (!r) r = &g_netreq[g_next_netreq % MAX_NETREQ];   // the oldest unread answer makes room
    do { r->req = ++g_next_netreq; } while (!r->req);
    r->ctx = ctx_id;
    Peer *p = find(npid);
    r->info.ip = p ? p->ip : 0;
    r->info.port = p ? p->port : 0;
    r->info.nat_status = 2;
    *req_id = r->req;
    if (g_eh - g_et >= MAX_EVENTS) g_et++;
    g_ev[g_eh % MAX_EVENTS] = Ev{ctx_id, r->req, EV_NETINFO_RESULT, 0, false};
    g_eh++;
    return 0;
}

int32_t peer_netinfo_result(uint32_t ctx_id, uint32_t req_id, NetInfo *out) {
    rt::Guard l(g_lock);
    if (!ctx_ok(ctx_id)) return (int32_t)np::SIG_ERROR_CTX_NOT_FOUND;
    for (uint32_t i = 0; i < MAX_NETREQ; i++)
        if (req_id && g_netreq[i].req == req_id && g_netreq[i].ctx == ctx_id) {
            *out = g_netreq[i].info;
            g_netreq[i].req = 0;
            return 0;
        }
    return (int32_t)np::SIG_ERROR_REQ_NOT_FOUND;
}

}  // namespace sig
