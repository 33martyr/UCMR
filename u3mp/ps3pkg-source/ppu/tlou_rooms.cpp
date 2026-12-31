// tlou_rooms.cpp - The Last of Us: the session server's messages, answered through RPCN's rooms (see tlou.h). The PC
// version of the game does the same in gow3_pc/src/runtime_tlou_rooms.cpp: a change of what is kept at RPCN or sent to
// other players goes into both (gow3_pc/src/tlou/session.h has the shared numbers). Ids of rooms and members are RPCN's
// own; a room id is its 8 bytes little-endian, as on PC, because players pass it on to each other.
#include "tlou.h"

#include "../../../gow3_pc/src/tlou/session.h"
#include "m2_wire.h"
#include "p2p.h"
#include "sig.h"

namespace tlou {
namespace {

static_assert(CONTROL_PORT == kControlPort, "tlou.h and session.h");
constexpr uint32_t MAX_MEMBERS = 16, MAX_ROOMS = 8, MAX_REQUESTS = 24, MAX_CONTROLS = 24, MAX_SEEN = 48, MAX_FOUND = 20;

struct Member {
    uint16_t id;
    char npid[17];
    uint8_t size, data[kMemberDataSize];   // as this game has it
};
struct Shared {   // what every member sees besides the members themselves
    char name[kNameSize];
    uint16_t flags, owner;                 // owner: 0 the RPCN room's, else the member it was handed to
    uint8_t attributes;
};
struct Room {
    uint64_t id;
    uint32_t session;                      // the game's number for it
    uint16_t own_id, link_owner, capacity, shown_owner;
    uint32_t count;
    Member members[MAX_MEMBERS];
    Shared now, shown;
};
struct Request {
    uint32_t cookie;                       // 0 = free
    uint32_t what, session;
    uint64_t room;
    uint8_t size, data[kMemberDataSize];   // kSetMemberData: what the game set
};
struct Control {
    char npid[17];
    uint8_t what;
    uint64_t room;
    int left;                              // 0 = free
    uint64_t next;
    uint8_t bytes[kControlSize];
};
struct Seen { char npid[17]; uint8_t what; uint32_t number; };

Room *g_rooms[MAX_ROOMS];
Request g_requests[MAX_REQUESTS];
Control g_controls[MAX_CONTROLS];
Seen g_seen[MAX_SEEN];
uint32_t g_seen_next, g_cookie, g_control_number;
Connection *g_server;                      // the game's connection to the session server
bool g_greeting;                           // it said hello and has no answer yet
bool g_online, g_asking;
uint32_t g_world;
uint64_t g_next_ask;

const char *me() { return np::cfg().user; }
uint64_t room_at(const uint8_t *p) { return rt::get_le64(p); }
uint32_t high(uint64_t id) { return (uint32_t)(id >> 32); }
uint32_t low(uint64_t id) { return (uint32_t)id; }

Room *room_find(uint64_t id) {
    for (Room *r : g_rooms) if (r && r->id == id) return r;
    return nullptr;
}
void room_forget(uint64_t id) {
    for (Room *&r : g_rooms)
        if (r && r->id == id) { rt::release(r); r = nullptr; }
}
Member *member(Room &r, uint16_t id) {
    for (uint32_t i = 0; i < r.count; i++) if (r.members[i].id == id) return &r.members[i];
    return nullptr;
}
uint16_t owner(Room &r) { return r.now.owner && member(r, r.now.owner) ? r.now.owner : r.link_owner; }
bool ours(const Room &r) { return r.own_id == r.link_owner; }
const char *name_of(Room &r, uint16_t id) { const Member *m = member(r, id); return m ? m->npid : ""; }

// ============================================================================================ messages to the game
// A message: a number and zeros, then its fields.
struct Out {
    uint8_t *b;
    uint32_t n;
    Out(Message number, uint32_t size) : b((uint8_t *)rt::alloc_zero(size)), n(size) { u32(0, number); }
    ~Out() { rt::release(b); }
    Out(const Out &) = delete;
    Out &operator=(const Out &) = delete;
    Out &u8(uint32_t at, uint32_t v) { if (b) b[at] = (uint8_t)v; return *this; }
    Out &u16(uint32_t at, uint32_t v) { if (b) rt::put_be16(b + at, (uint16_t)v); return *this; }
    Out &u32(uint32_t at, uint32_t v) { if (b) rt::put_be32(b + at, v); return *this; }
    Out &room(uint32_t at, uint64_t id) { if (b) rt::put_le64(b + at, id); return *this; }
    Out &raw(uint32_t at, const void *d, uint32_t k) { if (b) rt::mem_copy(b + at, d, k); return *this; }
    Out &npid(uint32_t at, const char *name) { if (b) np::npid_write(b + at, name); return *this; }
    Out &member(uint32_t at, const Member &m) {
        return npid(at, m.npid).u16(at + 0x24, m.id).u8(at + 0x27, m.size).raw(at + 0x28, m.data, m.size);
    }
    void send() { if (g_server && !(b && g_server->out.add(b, n))) g_server->ended = true; }
};
void send_not_joined(uint32_t session) { Out(kJoined, 0xa0).u32(8, session).send(); }   // room 0: it failed
void send_none_found(uint32_t session) { Out(kFound, 0x10).u32(8, session).send(); }
void send_joined(Room &r) {
    Out out(kJoined, (uint32_t)(0xa0 + r.count * kMemberSize));
    out.u32(8, r.session).u16(0xc, owner(r)).u16(0xe, r.own_id).room(0x10, r.id).u16(0x18, r.capacity).u16(0x1a, r.count);
    out.raw(0x20, r.now.name, kNameSize);
    for (uint32_t i = 0; i < r.count; i++) out.member((uint32_t)(0xa0 + i * kMemberSize), r.members[i]);
    out.send();
}
void send_member_data(const Room &r, const Member &m) {
    Out(kMemberData, 0x50).u16(4, m.id).u8(6, m.size).room(8, r.id).raw(0x10, m.data, m.size).send();
}
// Tells the game what changed in a room since the last time.
void show(Room &r) {
    if (rt::mem_cmp(r.now.name, r.shown.name, kNameSize)) Out(kName, 0x90).room(8, r.id).raw(0x10, r.now.name, kNameSize).send();
    if (r.now.flags != r.shown.flags) Out(kFlags, 0x10).u16(4, r.now.flags).room(8, r.id).send();
    if (r.now.attributes != r.shown.attributes) Out(kAttributes, 0x10).u8(4, r.now.attributes).room(8, r.id).send();
    const uint16_t o = owner(r);
    if (o != r.shown_owner) Out(kOwner, 0x10).u16(4, o).room(8, r.id).send();
    r.shown_owner = o;
    r.shown = r.now;
}

// ============================================================================================ requests to RPCN
template <class F> bool ask(uint16_t cmd, uint32_t cookie, F fill) {
    m2::Body b;
    if (!b.begin(1024)) return false;
    fill(b);
    uint32_t n = 0;
    int32_t err = 0;
    uint8_t *body = b.finish(kCommunicationId, &n, &err);
    return body && m2::send_request(cmd, body, n, cookie);
}
void put_int(m2::Body &b, uint32_t field, uint16_t id, uint32_t value) {
    m2::sub(b.o, field, b.s1, [&](rpcn::PbOut &m) { m.wrap(1, id); m.u(2, value); });
}
void put_bin(m2::Body &b, uint32_t field, uint16_t id, const uint8_t *d, uint32_t n) {
    m2::sub(b.o, field, b.s1, [&](rpcn::PbOut &m) { m.wrap(1, id); m.bytes(2, d, n); });
}
constexpr uint16_t MEMBER_BIN = 0x59;
// A member's data at RPCN has the PS4 game's form.
void put_member_data(m2::Body &b, uint32_t field, const uint8_t *d, uint32_t n) {
    uint8_t ps4[kPs4MemberData];
    if (n == kPs3MemberData) {
        member_data_to_ps4(d, ps4);
        d = ps4;
        n = kPs4MemberData;
    }
    if (n) put_bin(b, field, MEMBER_BIN, d, n);
}

Request *remember(uint32_t what, uint32_t session, uint64_t room) {
    for (Request &r : g_requests) {
        if (r.cookie) continue;
        rt::mem_set(&r, 0, sizeof r);
        if (!++g_cookie) ++g_cookie;
        r.cookie = g_cookie;
        r.what = what;
        r.session = session;
        r.room = room;
        return &r;
    }
    return nullptr;
}
void failed(uint32_t what, uint32_t session) {
    if (what == kCreate || what == kJoin) send_not_joined(session);
    else if (what == kSearch) send_none_found(session);
}
template <class F> void ask_for(uint16_t cmd, uint32_t what, uint32_t session, uint64_t room, F fill) {
    Request *r = remember(what, session, room);
    if (r && ask(cmd, r->cookie, fill)) return;
    if (r) r->cookie = 0;
    failed(what, session);
}
void leave(uint64_t id) {
    ask(rpcn::C_LEAVE_ROOM, 0, [&](m2::Body &b) { b.o.u(1, id); });
    room_forget(id);
}
// The room's owner at RPCN writes what all members see.
void publish(const Room &r) {
    uint8_t block[kSharedSize];
    rt::mem_copy(block, r.now.name, kNameSize);
    rt::put_be16(block + kSharedFlags, r.now.flags);
    rt::put_be16(block + kSharedOwner, r.now.owner);
    block[kSharedAttributes] = r.now.attributes;
    ask(rpcn::C_SET_ROOM_DATA_INTERNAL, 0, [&](m2::Body &b) { b.o.u(1, r.id); put_bin(b, 4, kSharedAttribute, block, kSharedSize); });
    ask(rpcn::C_SET_ROOM_DATA_EXTERNAL, 0, [&](m2::Body &b) { b.o.u(1, r.id); put_int(b, 2, kFlagsAttribute, r.now.flags); });
}
// RPCN hands the room to the first of these when its owner leaves; the members not named follow.
void set_succession(Room &r, const uint16_t *first, uint32_t n) {
    uint16_t order[MAX_MEMBERS];
    uint32_t k = 0;
    const auto add = [&](uint16_t id) {
        if (id == r.own_id || !member(r, id)) return;
        for (uint32_t i = 0; i < k; i++) if (order[i] == id) return;
        if (k < MAX_MEMBERS) order[k++] = id;
    };
    for (uint32_t i = 0; i < n; i++) add(first[i]);
    for (uint32_t i = 0; i < r.count; i++) add(r.members[i].id);
    if (!k) return;
    ask(rpcn::C_SET_ROOM_DATA_INTERNAL, 0, [&](m2::Body &b) {
        b.o.u(1, r.id);
        for (uint32_t i = 0; i < k; i++) b.o.wrap(7, order[i]);
    });
}

// ============================================================================================ player to player
// What RPCN has no request for (session.h): "leave the room", and changes by an owner the RPCN room does not belong to.
void send_control(const char *npid, uint64_t room, Message what, uint32_t value, uint32_t mask, const char *name) {
    if (!npid[0]) return;
    const uint8_t w = (uint8_t)(what - kHello);
    Control *c = nullptr;
    for (Control &x : g_controls)   // a newer one of a kind takes the older one's place; attribute changes add up
        if (x.left && x.what == w && x.room == room && what != kSetAttributes && !rt::str_cmp(x.npid, npid)) c = &x;
    for (Control &x : g_controls) if (!c && !x.left) c = &x;
    if (!c) return;
    rt::mem_set(c, 0, sizeof *c);
    rt::str_copy(c->npid, sizeof c->npid, npid);
    c->what = w;
    c->room = room;
    c->left = kControlSends;
    rt::mem_copy(c->bytes, kControlMark, 4);
    c->bytes[4] = w;
    c->bytes[5] = (uint8_t)mask;
    rt::put_be16(c->bytes + 6, (uint16_t)value);
    rt::put_be32(c->bytes + 8, ++g_control_number);
    rt::put_le64(c->bytes + 0x10, room);
    if (name) rt::mem_copy(c->bytes + 0x18, name, kNameSize);
}
void send_controls(uint64_t now) {
    for (Control &c : g_controls) {
        if (!c.left || now < c.next) continue;
        c.next = now + kControlEveryMs * 1000;
        --c.left;
        uint32_t ip;
        uint16_t port;
        if (!sig::peer_address(c.npid, &ip, &port)) continue;
        uint8_t packet[6 + kControlSize];
        p2p::put_header(packet, kControlPort, kControlPort, p2p::FLAG_DGRAM);
        rt::mem_copy(packet + 6, c.bytes, kControlSize);
        p2p::send_raw(ip, port, packet, sizeof packet);
    }
}
bool is_news(const char *npid, uint8_t what, uint32_t number) {
    for (Seen &s : g_seen) {
        if (s.what != what || rt::str_cmp(s.npid, npid)) continue;
        if ((int32_t)(number - s.number) <= 0) return false;
        s.number = number;
        return true;
    }
    Seen &s = g_seen[g_seen_next++ % MAX_SEEN];
    rt::str_copy(s.npid, sizeof s.npid, npid);
    s.what = what;
    s.number = number;
    return true;
}

// A change to a room by its owner: here when the RPCN room is ours, else through the player it belongs to.
void change(Room &r, Message what, uint32_t value, uint32_t mask, const char *name) {
    if (!ours(r)) {
        if (owner(r) == r.own_id) send_control(name_of(r, r.link_owner), r.id, what, value, mask, name);
        return;
    }
    if (what == kSetFlags) r.now.flags = (uint16_t)value;
    if (what == kSetAttributes) r.now.attributes = (uint8_t)((r.now.attributes & ~mask) | (value & mask));
    if (what == kSetName) rt::mem_copy(r.now.name, name, kNameSize - 1);
    if (what == kPromote) {
        if (!member(r, (uint16_t)value)) return;
        r.now.owner = (uint16_t)value;
        set_succession(r, &r.now.owner, 1);
    }
    publish(r);
    show(r);
}

// ============================================================================================ requests of the game
void create_room(const uint8_t *at) {
    const uint32_t session = rt::get_be32(at + 8);
    uint32_t slots = rt::get_be16(at + 0x24);
    slots = !slots ? 1 : slots > MAX_MEMBERS ? MAX_MEMBERS : slots;
    uint8_t block[kSharedSize] = {};
    rt::mem_copy(block, at + 0x28, kNameSize - 1);
    block[kSharedAttributes] = at[0x27];
    rt::log("tlou: create a room: session %u, pool %08x, kind %08x, level %u, %u players", session, rt::get_be32(at + 0xc),
            rt::get_be32(at + 0x14), rt::get_be16(at + 0x1c), slots);
    ask_for(rpcn::C_CREATE_ROOM, kCreate, session, 0, [&](m2::Body &b) {
        b.o.u(1, g_world);
        b.o.u(3, slots);
        put_bin(b, 5, kSharedAttribute, block, kSharedSize);
        put_int(b, 6, kPoolAttribute, rt::get_be32(at + 0xc));
        put_int(b, 6, kKindAttribute, shared_kind(rt::get_be32(at + 0x14)));
        put_int(b, 6, kLevelAttribute, rt::get_be16(at + 0x1c));
        put_int(b, 6, kFlagsAttribute, 0);
        put_int(b, 6, kPacksAttribute, rt::get_be32(at + 0x10));
        put_member_data(b, 15, at + 0xa8, m2::min32(at[0x26], kMemberDataSize));
        b.o.wrap(16, 0);
        m2::sub(b.o, 17, b.s1, [](rpcn::PbOut &m) { m.wrap(1, 1); m.wrap(2, 0); m.wrap(3, 0); });   // players link in a mesh
    });
}
void search_rooms(const uint8_t *at) {
    const uint32_t lowest = rt::get_be16(at + 0x1c), highest = rt::get_be16(at + 0x1e);
    rt::log("tlou: search rooms: pool %08x, kind %08x, levels %u-%u", rt::get_be32(at + 0xc), rt::get_be32(at + 0x10), lowest, highest);
    ask_for(rpcn::C_SEARCH_ROOM, kSearch, rt::get_be32(at + 8), 0, [&](m2::Body &b) {
        enum : uint8_t { EQUAL = 1, DIFFERENT = 2, AT_MOST = 4, AT_LEAST = 6 };
        const auto filter = [&](uint8_t op, uint16_t id, uint32_t value) {
            m2::sub(b.o, 8, b.s1, [&](rpcn::PbOut &m) {
                m.wrap(1, op);
                m2::sub(m, 2, b.s2, [&](rpcn::PbOut &a) { a.wrap(1, id); a.u(2, value); });
            });
        };
        b.o.u(1, 3);   // with the owner's name
        b.o.u(2, g_world);
        b.o.u(4, 1);
        b.o.u(5, MAX_FOUND);
        filter(EQUAL, kPoolAttribute, rt::get_be32(at + 0xc));
        filter(EQUAL, kKindAttribute, shared_kind(rt::get_be32(at + 0x10)));
        filter(DIFFERENT, kLevelAttribute, kPrivateLevel);
        if (lowest || highest) {
            filter(AT_LEAST, kLevelAttribute, lowest);
            filter(AT_MOST, kLevelAttribute, highest);
        }
        for (uint32_t id = 0x4c; id <= 0x56; id++) b.o.wrap(10, id);
    });
}
void join_room(const uint8_t *at) {
    const uint64_t id = room_at(at + 0x10);
    rt::log("tlou: join room %08x%08x", high(id), low(id));
    ask_for(rpcn::C_JOIN_ROOM, kJoin, rt::get_be32(at + 8), id, [&](m2::Body &b) {
        static const uint8_t zero[16] = {};
        b.o.u(1, id);
        put_member_data(b, 4, at + 0x18, m2::min32(at[0xc], kMemberDataSize));
        m2::sub(b.o, 5, b.s1, [&](rpcn::PbOut &m) { m.bytes(1, zero, sizeof zero); });
        b.o.wrap(6, 0);
    });
}
void set_member_data(const Room &r, const uint8_t *at) {
    Request *q = remember(kSetMemberData, r.session, r.id);
    if (!q) return;
    q->size = (uint8_t)m2::min32(at[4], kMemberDataSize);
    rt::mem_copy(q->data, at + 0x10, q->size);
    const bool sent = q->size && ask(rpcn::C_SET_ROOM_MEMBER_DATA_INTERNAL, q->cookie, [&](m2::Body &b) {
        b.o.u(1, r.id);
        b.o.wrap(2, r.own_id);
        b.o.wrap(3, 0);
        put_member_data(b, 4, q->data, q->size);
    });
    if (!sent) q->cookie = 0;
}
void handle(const uint8_t *at) {
    const uint32_t number = rt::get_be32(at);
    switch (number) {
    case kHello: g_greeting = true; return;
    case kHelloDone: rt::log("tlou: session server: the game is connected"); return;
    case kPing: return;
    case kCreate: return create_room(at);
    case kSearch: return search_rooms(at);
    case kJoin: return join_room(at);
    default: break;
    }
    Room *r = room_find(room_at(at + 8));
    if (!r) return;
    const uint32_t value = rt::get_be16(at + 4);
    switch (number) {
    case kLeave:
        rt::log("tlou: leave room %08x%08x", high(r->id), low(r->id));
        leave(r->id);
        break;
    case kKick:
        if (owner(*r) == r->own_id || ours(*r))
            send_control(name_of(*r, (uint16_t)value), r->id, kKick, rt::get_be16(at + 6), 0, nullptr);
        break;
    case kSetMemberData: set_member_data(*r, at); break;
    case kPromote: change(*r, kPromote, value, 0, nullptr); break;
    case kSetAttributes: change(*r, kSetAttributes, at[4], at[5], nullptr); break;
    case kSetFlags: change(*r, kSetFlags, value, 0, nullptr); break;
    case kSetName: change(*r, kSetName, 0, 0, (const char *)at + 0x10); break;
    case kHostRank:
        if (ours(*r)) {
            uint16_t order[MAX_MEMBERS];
            const uint32_t n = m2::min32(value, MAX_MEMBERS);
            for (uint32_t i = 0; i < n; i++) order[i] = rt::get_be16(at + 0x10 + 2 * i);
            set_succession(*r, order, n);
        }
        break;
    default: break;
    }
}

// ============================================================================================ answers and news from RPCN
// BinAttr {1 id, 2 data} of the wanted id
void read_bin(const uint8_t *pb, uint32_t n, uint16_t want, const uint8_t **d, uint32_t *size) {
    uint32_t id = 0, k = 0;
    const uint8_t *data = nullptr;
    m2::each(pb, n, [&](uint32_t f, uint64_t, const uint8_t *sp, uint32_t sn) {
        if (f == 1) id = m2::wrapped(sp, sn);
        else if (f == 2 && sp) { data = sp; k = sn; }
    });
    if (id == want && data) { *d = data; *size = k; }
}
void read_member(const uint8_t *pb, uint32_t n, Member *m) {
    rt::mem_set(m, 0, sizeof *m);
    m2::member_ident(pb, n, &m->id, m->npid);
    m2::each(pb, n, [&](uint32_t f, uint64_t, const uint8_t *sp, uint32_t sn) {
        if (f != 8 || !sp) return;
        m2::each(sp, sn, [&](uint32_t g, uint64_t, const uint8_t *q, uint32_t qn) {
            const uint8_t *d = nullptr;
            uint32_t k = 0;
            if (g == 2 && q) read_bin(q, qn, MEMBER_BIN, &d, &k);
            if (!d) return;
            if (k == kPs4MemberData) {
                member_data_to_ps3(d, m->data);
                m->size = kPs3MemberData;
            } else {
                m->size = (uint8_t)m2::min32(k, kMemberDataSize);
                rt::mem_copy(m->data, d, m->size);
            }
        });
    });
}
void read_shared(const uint8_t *pb, uint32_t n, Shared *s) {   // BinAttrInternal {3 BinAttr}
    m2::each(pb, n, [&](uint32_t f, uint64_t, const uint8_t *sp, uint32_t sn) {
        const uint8_t *d = nullptr;
        uint32_t k = 0;
        if (f == 3 && sp) read_bin(sp, sn, kSharedAttribute, &d, &k);
        if (!d || k < kSharedSize) return;
        rt::mem_copy(s->name, d, kNameSize);
        s->name[kNameSize - 1] = 0;
        s->flags = rt::get_be16(d + kSharedFlags);
        s->owner = rt::get_be16(d + kSharedOwner);
        s->attributes = d[kSharedAttributes];
    });
}
// RoomDataInternal into a room (zeroed by the caller)
void read_room(const uint8_t *pb, uint32_t n, Room *r) {
    m2::each(pb, n, [&](uint32_t f, uint64_t v, const uint8_t *sp, uint32_t sn) {
        if (f == 4 && !sp) r->id = v;
        else if (f == 6 && !sp) r->capacity = (uint16_t)v;
        else if (f == 7 && sp && r->count < MAX_MEMBERS) read_member(sp, sn, &r->members[r->count++]);
        else if (f == 8 && sp) r->link_owner = (uint16_t)m2::wrapped(sp, sn);
        else if (f == 11 && sp) read_shared(sp, sn, &r->now);
    });
    for (uint32_t i = 0; i < r->count; i++) if (!rt::str_cmp(r->members[i].npid, me())) r->own_id = r->members[i].id;
}
// The sub-message `field` of a message
bool part(const uint8_t *pb, uint32_t n, uint32_t field, const uint8_t **out, uint32_t *size) {
    *out = nullptr;
    m2::each(pb, n, [&](uint32_t f, uint64_t, const uint8_t *sp, uint32_t sn) { if (f == field && sp) { *out = sp; *size = sn; } });
    return *out != nullptr;
}

// RoomDataInternal of a room we are in: who owns it now, and what the owner wrote.
void room_updated(const uint8_t *pb, uint32_t n) {
    m2::RoomFacts facts;
    Room *r = m2::room_facts(pb, n, me(), &facts) ? room_find(facts.room) : nullptr;
    if (!r) return;
    r->link_owner = facts.owner;
    if (!ours(*r))
        m2::each(pb, n, [&](uint32_t f, uint64_t, const uint8_t *sp, uint32_t sn) { if (f == 11 && sp) read_shared(sp, sn, &r->now); });
    show(*r);
}

// We are in a room: `r` (from rt::alloc) is taken over.
void entered(Room *r, uint32_t session, bool wanted) {
    Room **place = nullptr;
    for (Room *&x : g_rooms) if (!x) place = &x;
    if (!wanted || !g_server || !place || !r->own_id) {   // nobody waits for it any more
        const uint64_t id = r->id;
        rt::release(r);
        leave(id);
        if (wanted) send_not_joined(session);
        return;
    }
    *place = r;
    r->session = session;
    rt::log("tlou: in room %08x%08x: %u of %u players, member %u, owner %u", high(r->id), low(r->id), r->count, r->capacity,
            r->own_id, owner(*r));
    send_joined(*r);
    rt::mem_copy(r->shown.name, r->now.name, kNameSize);
    r->shown_owner = owner(*r);
    show(*r);
}
struct Row { uint64_t id; uint32_t packs; uint16_t members, slots, flags; char npid[17]; };
void read_row(const uint8_t *pb, uint32_t n, Row *row) {
    rt::mem_set(row, 0, sizeof *row);
    m2::each(pb, n, [&](uint32_t f, uint64_t v, const uint8_t *sp, uint32_t sn) {
        if (f == 6 && !sp) row->id = v;
        else if (f == 8 && sp) row->slots = (uint16_t)m2::wrapped(sp, sn);
        else if (f == 10 && sp) row->members = (uint16_t)m2::wrapped(sp, sn);
        else if (f == 12 && sp) m2::user_npid(sp, sn, row->npid);
        else if (f == 15 && sp) {
            uint32_t id = 0, value = 0;
            m2::each(sp, sn, [&](uint32_t g, uint64_t w, const uint8_t *q, uint32_t qn) {
                if (g == 1) id = m2::wrapped(q, qn);
                else if (g == 2) value = (uint32_t)w;
            });
            if (id == kPacksAttribute) row->packs = value;
            if (id == kFlagsAttribute) row->flags = (uint16_t)value;
        }
    });
}
void found_rooms(const uint8_t *pb, uint32_t n, uint32_t session) {
    Out out(kFound, (uint32_t)(0x10 + MAX_FOUND * kRowSize));
    uint32_t all = 0, open = 0;
    m2::each(pb, n, [&](uint32_t f, uint64_t, const uint8_t *sp, uint32_t sn) {
        if (f != 3 || !sp) return;
        Row row;
        read_row(sp, sn, &row);
        all++;
        if (open >= MAX_FOUND || row.members >= row.slots || room_find(row.id) || !rt::str_cmp(row.npid, me())) return;
        const uint32_t at = (uint32_t)(0x10 + open++ * kRowSize);
        out.room(at, row.id).u32(at + 8, row.packs).u16(at + 0xc, row.members).u16(at + 0x10, row.flags).npid(at + 0x14, row.npid);
    });
    rt::log("tlou: rooms found: %u, open to us %u", all, open);
    out.n = (uint32_t)(0x10 + open * kRowSize);
    out.u32(8, session).u32(0xc, open).send();
}

void lost_everything() {
    for (Room *&r : g_rooms) {
        if (!r) continue;
        Out(kDestroyed, 0x10).room(8, r->id).send();
        rt::release(r);
        r = nullptr;
    }
    for (Request &q : g_requests) {
        if (q.cookie) failed(q.what, q.session);
        q.cookie = 0;
    }
    for (Control &c : g_controls) c.left = 0;
    g_world = 0;
    g_asking = false;
}

// The world whose rooms we use: the lowest of the lowest server, the same for every player. `cmd` answers with a count
// and that many ids, servers as u16, worlds as u32.
uint32_t lowest_id(const uint8_t *b, uint32_t n, uint32_t width) {
    const auto get = [&](const uint8_t *p) { return width == 2 ? rt::get_le16(p) : rt::get_le32(p); };
    if (n < width) return 0;
    const uint32_t count = m2::min32(get(b), n / width - 1);
    uint32_t best = 0;
    for (uint32_t i = 0; i < count; i++) {
        const uint32_t id = get(b + width * (1 + i));
        if (!i || id < best) best = id;
    }
    return best;
}
void world_reply(uint16_t cmd, const uint8_t *b, uint32_t n) {
    const uint32_t id = b ? lowest_id(b, n, cmd == rpcn::C_GET_SERVER_LIST ? 2 : 4) : 0;
    if (id && cmd == rpcn::C_GET_SERVER_LIST) {
        uint32_t len = 0;
        uint8_t *body = m2::body_raw(kCommunicationId, id, 2, &len);
        if (body && m2::send_request(rpcn::C_GET_WORLD_LIST, body, len, 0)) return;
    }
    g_asking = false;
    if (cmd == rpcn::C_GET_WORLD_LIST) g_world = id;
    rt::log("tlou: RPCN's rooms: %s", g_world ? "ready" : "no world for this game");
}
}  // namespace

void rooms_reply(uint16_t cmd, uint32_t cookie, const uint8_t *b, uint32_t n) {
    const uint8_t error = b && n ? b[0] : 0xff;
    const uint8_t *body = error ? nullptr : b + 1, *pb = nullptr, *sp = nullptr;
    uint32_t pn = 0, sn = 0;
    if (body) --n;
    rt::Guard l(lock);
    if (cmd == rpcn::C_GET_SERVER_LIST || cmd == rpcn::C_GET_WORLD_LIST) return world_reply(cmd, body, n);
    Request q = {};
    for (Request &x : g_requests)
        if (cookie && x.cookie == cookie) { q = x; x.cookie = 0; }
    if (error) rt::log("tlou: RPCN command %u: error %d", cmd, error);
    switch (cmd) {
    case rpcn::C_CREATE_ROOM:
    case rpcn::C_JOIN_ROOM: {
        Room *r = nullptr;
        if (body && m2::reply_pb(body, n, &pb, &pn) && part(pb, pn, 1, &sp, &sn) && (r = (Room *)rt::alloc_zero(sizeof(Room)))) {
            read_room(sp, sn, r);
            entered(r, q.session, q.what != 0);
        } else {
            failed(q.what, q.session);
        }
        break;
    }
    case rpcn::C_SEARCH_ROOM:
        if (q.what && body && m2::reply_pb(body, n, &pb, &pn)) found_rooms(pb, pn, q.session);
        else failed(q.what, q.session);
        break;
    case rpcn::C_SET_ROOM_MEMBER_DATA_INTERNAL: {   // stored: the server tells its owner too
        Room *r = body && q.what == kSetMemberData ? room_find(q.room) : nullptr;
        Member *m = r ? member(*r, r->own_id) : nullptr;
        if (!m) break;
        m->size = q.size;
        rt::mem_copy(m->data, q.data, q.size);
        send_member_data(*r, *m);
        break;
    }
    case rpcn::C_GET_ROOM_DATA_INTERNAL:
        if (body && m2::reply_pb(body, n, &pb, &pn)) room_updated(pb, pn);
        break;
    default: break;
    }
}

void rooms_news(uint16_t type, const uint8_t *b, uint32_t n) {
    uint64_t id;
    uint16_t from;
    const uint8_t *pb, *sp;
    uint32_t pn, sn;
    if (!m2::notify_split(type, b, n, &id, &from, &pb, &pn)) return;
    rt::Guard l(lock);
    Room *r = room_find(id);
    if (!r) return;
    if (type == rpcn::N_ROOM_DESTROYED) {
        Out(kDestroyed, 0x10).room(8, id).send();
        room_forget(id);
        return;
    }
    if (!part(pb, pn, 1, &sp, &sn)) return;
    Member m;
    Member *known = nullptr;
    if (type != rpcn::N_UPDATED_ROOM_DATA_INTERNAL) {
        read_member(sp, sn, &m);
        known = member(*r, m.id);
        if (m.id == r->own_id) return;
    }
    switch (type) {
    case rpcn::N_USER_JOINED_ROOM:
        if (!known && r->count < MAX_MEMBERS) known = &r->members[r->count++];
        if (!known) break;
        *known = m;
        rt::log("tlou: %s joined room %08x%08x", m.npid, high(id), low(id));
        Out(kMemberJoined, 0x78).room(8, id).member(0x10, m).send();
        break;
    case rpcn::N_USER_LEFT_ROOM: {
        rt::log("tlou: %s left room %08x%08x", m.npid, high(id), low(id));
        for (Control &c : g_controls) if (c.room == id && !rt::str_cmp(c.npid, m.npid)) c.left = 0;
        if (known) *known = r->members[--r->count];
        Out(kMemberLeft, 0x18).room(8, id).u16(0x10, m.id).send();
        if (m.id == r->link_owner)   // RPCN hands the room over without a word: ask who has it now
            ask(rpcn::C_GET_ROOM_DATA_INTERNAL, 0, [&](m2::Body &q) { q.o.u(1, id); });
        if (ours(*r) && r->now.owner && !member(*r, r->now.owner)) {
            r->now.owner = 0;
            publish(*r);
        }
        show(*r);
        break;
    }
    case rpcn::N_UPDATED_ROOM_DATA_INTERNAL: room_updated(sp, sn); break;
    case rpcn::N_UPDATED_ROOM_MEMBER_DATA_INTERNAL:
        if (!known) break;
        known->size = m.size;
        rt::mem_copy(known->data, m.data, sizeof m.data);
        send_member_data(*r, *known);
        break;
    default: break;
    }
}

void rooms_control(const uint8_t *d, uint32_t n, uint32_t ip, uint16_t port) {
    char from[17];
    if (n != kControlSize || rt::mem_cmp(d, kControlMark, 4) || !sig::peer_at(ip, port, from)) return;
    rt::Guard l(lock);
    if (!is_news(from, d[4], rt::get_be32(d + 8))) return;
    Room *r = room_find(room_at(d + 0x10));
    if (!r || (rt::str_cmp(name_of(*r, owner(*r)), from) && rt::str_cmp(name_of(*r, r->link_owner), from))) return;   // only its owner may
    const Message what = (Message)(kHello + d[4]);
    if (what == kKick) {
        rt::log("tlou: room %08x%08x: removed by its owner", high(r->id), low(r->id));
        Out(kKicked, 0x10).room(8, r->id).send();
        leave(r->id);
    } else if (ours(*r)) {
        change(*r, what, rt::get_be16(d + 6), d[5], (const char *)d + 0x18);
    }
}

void rooms_tick(uint64_t now) {
    rt::Guard l(lock);
    const bool online = m2::online();
    if (g_online && !online) lost_everything();
    g_online = online;
    if (!online) return;
    if (!g_world && !g_asking && now >= g_next_ask) {
        g_next_ask = now + 5000000;
        uint32_t len = 0;
        uint8_t *body = m2::body_raw(kCommunicationId, 0, 0, &len);
        g_asking = body && m2::send_request(rpcn::C_GET_SERVER_LIST, body, len, 0);
    }
    send_controls(now);
    if (g_greeting && g_world) {   // only when the rooms can be used: the game waits for it
        g_greeting = false;
        Out(kHelloAnswer, 0x10).u32(8, 0x5543).u32(0xc, 0x4d52).send();
    }
}

void rooms_input(Connection &c) {
    if (g_server && g_server != &c) rooms_closed(*g_server);
    g_server = &c;
    for (;;) {
        const int size = message_size(c.in.data, c.in.size);
        if (size < 0) {
            rt::log("tlou: session server: unknown message %08x", rt::get_be32(c.in.data));
            c.ended = true;
        }
        if (size <= 0 || c.in.size < (uint32_t)size) return;
        handle(c.in.data);
        c.in.drop((uint32_t)size);
    }
}
void rooms_closed(Connection &c) {
    if (g_server != &c) return;
    g_server = nullptr;
    g_greeting = false;
    for (Room *r : g_rooms) if (r) leave(r->id);
    for (Request &q : g_requests) q.cookie = 0;
    for (Control &x : g_controls) x.left = 0;
    rt::log("tlou: session server: closed by the game");
}

}  // namespace tlou
