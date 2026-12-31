/* The Last of Us Remastered online: its matchmaking server and its links to other players, answered over RPCN. The game
 * sends its session messages to a server through a connection that ends in this process; each becomes a request to RPCN's
 * rooms, and RPCN's answers and news become the server's messages. Ids of rooms and members are RPCN's own. */
#include "runtime.h"
#include "tlou/online.h"
#include "tlou/session.h"
#include "u2mp/online_link.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <thread>
#include <vector>

namespace tlou {
std::mutex online_lock;
std::condition_variable online_changed;
bool crossplay;

namespace {
namespace link = u2mp::online_link;
using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;

/* A kind both 1.11 versions of the game give the same room, once this one speaks PS3's message numbers. */
uint32_t kind(uint32_t own) { return crossplay ? shared_kind(own) : own; }

/* A message to the game: a number and zeros, then its fields. */
struct Out {
    std::vector<uint8_t> bytes;
    Out(Message number, size_t size) : bytes(size) { put(0, number, 4); }
    Out &put(size_t at, uint32_t value, int count) { put_be(&bytes[at], value, count); return *this; }
    Out &raw(size_t at, const void *data, size_t size) { std::memcpy(&bytes[at], data, size); return *this; }
    Out &room(size_t at, uint64_t id) { return raw(at, &id, 8); }
};

/* What every member sees besides the members themselves. */
struct Shared {
    std::array<char, kNameSize> name{};
    uint16_t flags = 0, owner = 0; /* owner: 0 the RPCN room's, else the member it was handed to */
    uint8_t attributes = 0;

    std::array<uint8_t, kSharedSize> pack() const {
        std::array<uint8_t, kSharedSize> out{};
        std::memcpy(out.data(), name.data(), kNameSize);
        put_be(&out[kSharedFlags], flags, 2);
        put_be(&out[kSharedOwner], owner, 2);
        out[kSharedAttributes] = attributes;
        return out;
    }
    void unpack(const uint8_t *in, uint32_t size) {
        if (size < kSharedSize) return;
        std::memcpy(name.data(), in, kNameSize);
        name.back() = 0;
        flags = static_cast<uint16_t>(be(in + kSharedFlags, 2));
        owner = static_cast<uint16_t>(be(in + kSharedOwner, 2));
        attributes = in[kSharedAttributes];
    }
};
struct Room {
    uint32_t session = 0;  /* the game's number for it */
    uint16_t own_id = 0, link_owner = 0, capacity = 0, shown_owner = 0;
    std::map<uint16_t, U2oMember> members;
    Shared now, shown;

    uint16_t owner() const { return members.count(now.owner) ? now.owner : link_owner; }
    bool ours() const { return own_id == link_owner; }
    std::string name_of(uint16_t id) const {
        const auto found = members.find(id);
        return found == members.end() ? std::string() : found->second.npid;
    }
};
struct Request { Message what; uint32_t session; uint64_t room; std::string message; };

std::map<uint64_t, Room> rooms;
std::map<uint64_t, Request> requests;
Connection *server; /* the game's connection to the session server */
bool greeting;      /* it said hello and has no answer yet */
uint32_t world;
int link_state;

/* ---- other players ---- */
struct Peer {
    uint32_t address = 0;  /* the private one */
    uint8_t ip[4] = {};    /* the real one, for the online library */
    uint16_t port = 0;
    int32_t connection = 0;
    bool wanted = false, asked = false;
    int state = U2O_PEER_INACTIVE;
    uint32_t rtt_us = 0;
};
std::map<std::string, Peer> peers;
std::deque<SignalEvent> signals;
int32_t last_connection;
enum : int32_t { kDead = 0, kEstablished = 1, kPeerActivated = 10, kMutualActivated = 12 };
constexpr auto kEndedByPeer = static_cast<int32_t>(0x8055270fu), kEndedByUs = static_cast<int32_t>(0x80552710u);

Peer &peer(const std::string &npid) {
    Peer &p = peers[npid];
    if (!p.address) p.address = (10u << 24 | 77u << 16) + static_cast<uint32_t>(peers.size()) + 1; /* .1 is this PC */
    return p;
}
void note_address(const std::string &npid, const uint8_t *ip, uint16_t port) {
    if (npid.empty() || !port || !(ip[0] | ip[1] | ip[2] | ip[3])) return;
    Peer &p = peer(npid);
    std::memcpy(p.ip, ip, 4);
    p.port = port;
}
void connect_peer(const std::string &npid, Peer &p) {
    if (p.port) link::peer_connect(npid.c_str(), p.ip, p.port);
    else if (!p.asked) p.asked = link::peer_address(npid.c_str()) != 0;
}
void peer_changed(const std::string &npid, int state, uint32_t rtt_us) {
    Peer &p = peer(npid);
    p.state = state;
    p.rtt_us = rtt_us;
    if (state == U2O_PEER_PENDING && !p.connection) {
        p.connection = ++last_connection;
        signals.push_back({p.connection, kPeerActivated, 0});
    } else if (state == U2O_PEER_ACTIVE && p.connection) {
        signals.push_back({p.connection, kEstablished, 0});
        signals.push_back({p.connection, kMutualActivated, 0});
    } else if ((state == U2O_PEER_INACTIVE || state == U2O_PEER_DEAD) && p.connection) {
        signals.push_back({p.connection, kDead, kEndedByPeer});
        p.connection = 0;
        p.wanted = p.asked = false;
        link::peer_disconnect(npid.c_str());
    }
    online_log("player %s: link %d", npid.c_str(), state);
}

/* ---- messages to the game ---- */
void send(const Out &out) {
    if (!server) return;
    server->to_game.append(reinterpret_cast<const char *>(out.bytes.data()), out.bytes.size());
}
void put_member(Out &out, size_t at, const U2oMember &member) {
    const size_t size = std::min<size_t>(member.bin_len, kMemberDataSize);
    out.raw(at, member.npid, strnlen(member.npid, 16)).put(at + 0x24, member.id, 2);
    out.put(at + 0x27, static_cast<uint32_t>(size), 1).raw(at + 0x28, member.bin, size);
}
void send_joined(uint64_t id, const Room &room) {
    Out out(kJoined, 0xa0 + room.members.size() * kMemberSize);
    out.put(8, room.session, 4).put(0xc, room.owner(), 2).put(0xe, room.own_id, 2).room(0x10, id);
    out.put(0x18, room.capacity, 2).put(0x1a, static_cast<uint32_t>(room.members.size()), 2);
    out.raw(0x20, room.now.name.data(), kNameSize);
    size_t at = 0xa0;
    for (const auto &[member_id, member] : room.members) put_member(out, at, member), at += kMemberSize;
    send(out);
}
void send_not_joined(uint32_t session) { send(Out(kJoined, 0xa0).put(8, session, 4)); } /* room 0: it failed */

/* Tells the game what changed in a room since the last time. */
void show(uint64_t id, Room &room) {
    if (room.now.name != room.shown.name) send(Out(kName, 0x90).room(8, id).raw(0x10, room.now.name.data(), kNameSize));
    if (room.now.flags != room.shown.flags) send(Out(kFlags, 0x10).put(4, room.now.flags, 2).room(8, id));
    if (room.now.attributes != room.shown.attributes) send(Out(kAttributes, 0x10).put(4, room.now.attributes, 1).room(8, id));
    if (const uint16_t owner = room.owner(); owner != room.shown_owner) {
        send(Out(kOwner, 0x10).put(4, owner, 2).room(8, id));
        room.shown_owner = owner;
    }
    room.shown = room.now;
}

/* ---- the room's owner at RPCN writes what all members see ---- */
void publish(uint64_t id, const Room &room) {
    const auto block = room.now.pack();
    const U2oAttr shared{kSharedAttribute, static_cast<uint16_t>(block.size()), 0, block.data()};
    const U2oAttr flags{kFlagsAttribute, 0, room.now.flags, nullptr};
    link::set_room_internal(id, 0, 0, &shared, 1);
    link::set_room_external(id, &flags, 1);
}
/* RPCN hands the room to the first of these when its owner leaves. */
void set_succession(uint64_t id, Room &room, std::vector<uint16_t> order) {
    for (const auto &[member, unused] : room.members)
        if (member != room.own_id && std::find(order.begin(), order.end(), member) == order.end()) order.push_back(member);
    order.erase(std::remove_if(order.begin(), order.end(), [&](uint16_t m) { return !room.members.count(m) || m == room.own_id; }),
                order.end());
    if (!order.empty()) link::set_owner_rank(id, order.data(), static_cast<uint32_t>(std::min<size_t>(order.size(), 16)));
}

/* ---- what RPCN has no request for goes from player to player: "leave the room", and changes by an owner that the RPCN
 * room does not belong to. Sent a few times (datagrams get lost); each carries a number, so an old one changes nothing. */
struct Control {
    std::string npid;
    uint64_t room;
    uint8_t what;
    std::array<uint8_t, kControlSize> bytes;
    int left = kControlSends;
    Clock::time_point next{};
};
std::vector<Control> controls;
std::map<std::string, uint32_t> last_control; /* by sender and kind */
uint32_t control_number;

void send_control(const std::string &npid, uint64_t room, Message what, uint32_t value, uint32_t mask, const char *name) {
    if (npid.empty()) return;
    Control control{npid, room, static_cast<uint8_t>(what - kHello), {}};
    uint8_t *at = control.bytes.data();
    std::memcpy(at, kControlMark, 4);
    at[4] = control.what;
    at[5] = static_cast<uint8_t>(mask);
    put_be(at + 6, value, 2);
    put_be(at + 8, ++control_number, 4);
    std::memcpy(at + 0x10, &room, 8);
    if (name) std::memcpy(at + 0x18, name, kNameSize);
    controls.erase(std::remove_if(controls.begin(), controls.end(), [&](const Control &c) {
        return c.npid == npid && c.room == room && c.what == control.what && c.what != kSetAttributes - kHello;
    }), controls.end());
    controls.push_back(control);
}
void send_controls() {
    const auto now = Clock::now();
    for (Control &control : controls) {
        if (now < control.next) continue;
        control.next = now + milliseconds(kControlEveryMs);
        --control.left;
        link::send(control.npid.c_str(), kControlPort, kControlPort, control.bytes.data(), kControlSize);
    }
    controls.erase(std::remove_if(controls.begin(), controls.end(), [](const Control &c) { return c.left <= 0; }), controls.end());
}

/* A change to a room by its owner: here when the RPCN room is ours, else through the player it belongs to. */
void change(uint64_t id, Room &room, Message what, uint32_t value, uint32_t mask, const char *name) {
    if (!room.ours()) {
        if (room.owner() == room.own_id) send_control(room.name_of(room.link_owner), id, what, value, mask, name);
        return;
    }
    if (what == kSetFlags) room.now.flags = static_cast<uint16_t>(value);
    if (what == kSetAttributes) room.now.attributes = static_cast<uint8_t>((room.now.attributes & ~mask) | (value & mask));
    if (what == kSetName) std::memcpy(room.now.name.data(), name, kNameSize - 1);
    if (what == kPromote) {
        if (!room.members.count(static_cast<uint16_t>(value))) return;
        room.now.owner = static_cast<uint16_t>(value);
        set_succession(id, room, {room.now.owner});
    }
    publish(id, room);
    show(id, room);
}
void leave(uint64_t id) {
    link::leave_room(id);
    rooms.erase(id);
}
void receive_controls() {
    std::array<uint8_t, 1500> bytes;
    char from[20];
    for (int size; (size = link::recv(kControlPort, bytes.data(), bytes.size(), from)) != 0;) {
        if (size != static_cast<int>(kControlSize) || std::memcmp(bytes.data(), kControlMark, 4)) {
            if (size < 0) return;
            continue;
        }
        const auto what = static_cast<Message>(kHello + bytes[4]);
        const uint32_t number = be(&bytes[8], 4);
        uint32_t &last = last_control[std::string(from) + '/' + std::to_string(what)];
        if (static_cast<int32_t>(number - last) <= 0 && last) continue;
        last = number;
        uint64_t id;
        std::memcpy(&id, &bytes[0x10], 8);
        const auto found = rooms.find(id);
        if (found == rooms.end()) continue;
        Room &room = found->second;
        if (room.name_of(room.owner()) != from && room.name_of(room.link_owner) != from) continue; /* only its owner may */
        bytes[kControlSize - 1] = 0;
        if (what == kKick) {
            online_log("room %016llx: removed by its owner", static_cast<unsigned long long>(id));
            send(Out(kKicked, 0x10).room(8, id));
            leave(id);
        } else if (room.ours()) {
            change(id, room, what, be(&bytes[6], 2), bytes[5], reinterpret_cast<const char *>(&bytes[0x18]));
        }
    }
}

/* ---- requests of the game ---- */
void remember(uint64_t request, Message what, uint32_t session, uint64_t room, std::string message = {}) {
    if (request) requests[request] = {what, session, room, std::move(message)};
    else if (what == kCreate || what == kJoin) send_not_joined(session);
    else if (what == kSearch) send(Out(kFound, 0x10).put(8, session, 4));
}

void create_room(const std::string &message) {
    const auto *at = reinterpret_cast<const uint8_t *>(message.data());
    const uint32_t session = be(at + 8, 4);
    Shared shared;
    std::memcpy(shared.name.data(), at + 0x28, kNameSize - 1);
    shared.attributes = at[0x27];
    const auto block = shared.pack();
    const U2oAttr attributes[] = {
        {kPoolAttribute, 0, be(at + 0xc, 4), nullptr}, {kKindAttribute, 0, kind(be(at + 0x14, 4)), nullptr},
        {kLevelAttribute, 0, be(at + 0x1c, 2), nullptr}, {kFlagsAttribute, 0, 0, nullptr},
        {kPacksAttribute, 0, be(at + 0x10, 4), nullptr},
        {kSharedAttribute, static_cast<uint16_t>(block.size()), 0, block.data()},
    };
    U2oCreate create{};
    create.max_slot = std::clamp<uint32_t>(be(at + 0x24, 2), 1, U2O_MAX_MEMBERS);
    create.attrs = attributes;
    create.attr_count = std::size(attributes);
    create.member_bin = at + 0xa8;
    create.member_bin_len = std::min<uint32_t>(at[0x26], kMemberDataSize);
    create.signaling = 1;
    online_log("create a room: session %u, pool %08x, kind %08x, level %u, %u players", session, be(at + 0xc, 4),
               be(at + 0x14, 4), be(at + 0x1c, 2), create.max_slot);
    remember(link::create_room(world, &create), kCreate, session, 0);
}

void search_rooms(const std::string &message) {
    const auto *at = reinterpret_cast<const uint8_t *>(message.data());
    const uint32_t lowest = be(at + 0x1c, 2), highest = be(at + 0x1e, 2);
    U2oSearch search{};
    const auto filter = [&search](uint8_t op, uint16_t id, uint32_t value) { search.ints[search.int_count++] = {op, 0, id, value}; };
    enum : uint8_t { kEqual = 1, kDifferent = 2, kAtMost = 4, kAtLeast = 6 };
    filter(kEqual, kPoolAttribute, be(at + 0xc, 4));
    filter(kEqual, kKindAttribute, kind(be(at + 0x10, 4)));
    filter(kDifferent, kLevelAttribute, kPrivateLevel);
    if (lowest || highest) {
        filter(kAtLeast, kLevelAttribute, lowest);
        filter(kAtMost, kLevelAttribute, highest);
    }
    search.start = 1;
    search.max = U2O_MAX_ROOMS;
    online_log("search rooms: pool %08x, kind %08x, levels %u-%u", be(at + 0xc, 4), be(at + 0x10, 4), lowest, highest);
    remember(link::search_rooms(world, &search), kSearch, be(at + 8, 4), 0);
}

void handle(const std::string &message) {
    const auto *at = reinterpret_cast<const uint8_t *>(message.data());
    const auto number = static_cast<Message>(be(at, 4));
    const auto room_id = [&](size_t offset) { uint64_t id; std::memcpy(&id, at + offset, 8); return id; };
    if (number == kHello) { greeting = true; return; }
    if (number == kHelloDone) { online_log("session server: the game is connected"); return; }
    if (number == kPing) return;
    if (number == kCreate) { create_room(message); return; }
    if (number == kSearch) { search_rooms(message); return; }
    if (number == kJoin) {
        const uint64_t id = room_id(0x10);
        online_log("join room %016llx", static_cast<unsigned long long>(id));
        remember(link::join_room(id, at + 0x18, std::min<uint32_t>(at[0xc], kMemberDataSize), 0), kJoin, be(at + 8, 4), id);
        return;
    }
    const uint64_t id = room_id(8);
    const auto found = rooms.find(id);
    if (found == rooms.end()) return;
    Room &room = found->second;
    switch (number) {
    case kLeave:
        online_log("leave room %016llx", static_cast<unsigned long long>(id));
        leave(id);
        break;
    case kKick:
        if (room.owner() == room.own_id || room.ours()) send_control(room.name_of(static_cast<uint16_t>(be(at + 4, 2))), id, kKick, be(at + 6, 2), 0, nullptr);
        break;
    case kSetMemberData:
        remember(link::set_member_internal(id, room.own_id, 0, at + 0x10, std::min<uint32_t>(at[4], kMemberDataSize)), kSetMemberData, room.session, id, message);
        break;
    case kPromote: change(id, room, number, be(at + 4, 2), 0, nullptr); break;
    case kSetAttributes: change(id, room, number, at[4], at[5], nullptr); break;
    case kSetFlags: change(id, room, number, be(at + 4, 2), 0, nullptr); break;
    case kSetName: change(id, room, number, 0, 0, message.data() + 0x10); break;
    case kHostRank:
        if (room.ours()) {
            std::vector<uint16_t> order;
            for (uint32_t i = 0; i < be(at + 4, 2); ++i) order.push_back(static_cast<uint16_t>(be(at + 0x10 + 2 * i, 2)));
            set_succession(id, room, std::move(order));
        }
        break;
    default: break;
    }
}

/* ---- answers and news from RPCN ---- */
void entered(const U2oRoom &from, uint32_t session) {
    if (!server) { link::leave_room(from.room_id); return; }
    Room &room = rooms[from.room_id] = {};
    room.session = session;
    room.own_id = from.my_id;
    room.link_owner = from.owner_id;
    room.capacity = from.max_slot;
    for (uint32_t i = 0; i < from.member_count; ++i) {
        const U2oMember &member = from.members[i];
        room.members[member.id] = member;
        note_address(member.npid, member.ip, member.port);
    }
    room.now.unpack(from.bin_internal[0], from.bin_internal_len[0]);
    online_log("in room %016llx: %u of %u players, member %u, owner %u", static_cast<unsigned long long>(from.room_id),
               from.member_count, from.max_slot, room.own_id, room.owner());
    send_joined(from.room_id, room);
    room.shown.name = room.now.name;
    room.shown_owner = room.owner();
    show(from.room_id, room);
}
void found_rooms(const U2oEvent &event, uint32_t session) {
    std::vector<const U2oRoomExt *> open;
    for (uint32_t i = 0; !event.error && i < event.count; ++i) {
        const U2oRoomExt &room = event.rooms[i];
        if (room.cur_members < room.max_slot && !rooms.count(room.room_id) && own_npid() != room.owner_npid) open.push_back(&room);
    }
    online_log("rooms found: %u, open to us %zu (error %d)", event.count, open.size(), event.error);
    Out out(kFound, 0x10 + open.size() * kRowSize);
    out.put(8, session, 4).put(0xc, static_cast<uint32_t>(open.size()), 4);
    size_t at = 0x10;
    for (const U2oRoomExt *room : open) {
        out.room(at, room->room_id).put(at + 8, room->int_attr[kPacksAttribute - kPoolAttribute], 4);
        out.put(at + 0xc, room->cur_members, 2).put(at + 0x10, room->int_attr[kFlagsAttribute - kPoolAttribute], 2);
        out.raw(at + 0x14, room->owner_npid, strnlen(room->owner_npid, 16));
        at += kRowSize;
    }
    send(out);
}
void send_member_data(uint64_t id, const U2oMember &member) {
    const size_t size = std::min<size_t>(member.bin_len, kMemberDataSize);
    send(Out(kMemberData, 0x50).put(4, member.id, 2).put(6, static_cast<uint32_t>(size), 1).room(8, id).raw(0x10, member.bin, size));
}
void lost_everything() {
    for (const auto &[id, room] : rooms) send(Out(kDestroyed, 0x10).room(8, id));
    rooms.clear();
    for (const auto &[number, request] : requests)
        if (request.what == kCreate || request.what == kJoin) send_not_joined(request.session);
        else if (request.what == kSearch) send(Out(kFound, 0x10).put(8, request.session, 4));
    requests.clear();
    controls.clear();
    world = 0;
}
void take(const U2oEvent &event) {
    Request request{};
    if (const auto asked = requests.find(event.request); event.request && asked != requests.end()) {
        request = std::move(asked->second);
        requests.erase(asked);
    }
    const auto found = rooms.find(event.room_id);
    Room *room = found == rooms.end() ? nullptr : &found->second;
    switch (event.kind) {
    case U2O_EV_LINK_LOST:
        online_log("the link to RPCN is lost: %s", event.text ? event.text : "");
        lost_everything();
        break;
    case U2O_EV_WORLD:
        world = event.error ? 0 : event.world;
        online_log("signed in to RPCN as %s (error %d)", own_npid().c_str(), event.error);
        break;
    case U2O_EV_ROOM_CREATED:
    case U2O_EV_ROOM_JOINED:
        if (event.error || !event.room) {
            online_log("no room: error %d", event.error);
            if (request.what) send_not_joined(request.session);
        } else if (request.what) {
            entered(*event.room, request.session);
        }
        break;
    case U2O_EV_SEARCH:
        if (request.what) found_rooms(event, request.session);
        break;
    case U2O_EV_DONE: /* our member data is stored: the server tells its owner too */
        if (const auto own = rooms.find(request.room); request.what == kSetMemberData && !event.error && own != rooms.end()) {
            U2oMember &member = own->second.members[own->second.own_id];
            member.bin_len = std::min<uint32_t>(static_cast<uint8_t>(request.message[4]), kMemberDataSize);
            std::memcpy(member.bin, request.message.data() + 0x10, member.bin_len);
            send_member_data(request.room, member);
        }
        break;
    case U2O_EV_MEMBER_JOINED:
        if (!room || !event.member || event.member->id == room->own_id) break;
        room->members[event.member->id] = *event.member;
        note_address(event.member->npid, event.member->ip, event.member->port);
        online_log("%s joined room %016llx", event.member->npid, static_cast<unsigned long long>(event.room_id));
        {
            Out out(kMemberJoined, 0x78);
            put_member(out.room(8, event.room_id), 0x10, *event.member);
            send(out);
        }
        break;
    case U2O_EV_MEMBER_LEFT:
        if (!room || !event.member) break;
        online_log("%s left room %016llx", event.member->npid, static_cast<unsigned long long>(event.room_id));
        controls.erase(std::remove_if(controls.begin(), controls.end(), [&](const Control &c) {
            return c.room == event.room_id && c.npid == event.member->npid;
        }), controls.end());
        room->members.erase(event.member->id);
        if (event.state) room->link_owner = static_cast<uint16_t>(event.state);
        send(Out(kMemberLeft, 0x18).room(8, event.room_id).put(0x10, event.member->id, 2));
        if (room->ours() && room->now.owner && !room->members.count(room->now.owner)) {
            room->now.owner = 0;
            publish(event.room_id, *room);
        }
        show(event.room_id, *room);
        break;
    case U2O_EV_ROOM_UPDATED:
        if (!room || !event.room) break;
        room->link_owner = event.room->owner_id;
        if (!room->ours()) room->now.unpack(event.room->bin_internal[0], event.room->bin_internal_len[0]);
        show(event.room_id, *room);
        break;
    case U2O_EV_MEMBER_UPDATED:
        if (!room || !event.member || event.member->id == room->own_id || !room->members.count(event.member->id)) break;
        {
            U2oMember &member = room->members[event.member->id];
            member.bin_len = event.member->bin_len;
            std::memcpy(member.bin, event.member->bin, sizeof member.bin);
            send_member_data(event.room_id, member);
        }
        break;
    case U2O_EV_PEER_ADDRESS: {
        note_address(event.npid, event.ip, event.port);
        Peer &p = peer(event.npid);
        p.asked = false;
        if (!event.error && p.port && p.wanted) connect_peer(event.npid, p);
        else if (event.error) peer_changed(event.npid, U2O_PEER_DEAD, 0);
        break;
    }
    case U2O_EV_PEER_STATE:
        note_address(event.npid, event.ip, event.port);
        peer_changed(event.npid, static_cast<int>(event.state), event.rtt_us);
        break;
    default: break;
    }
}

/* ---- the link's thread ---- */
void answer_hello() { /* only when the rooms can be used: the game waits for it */
    if (!greeting || !world) return;
    greeting = false;
    send(Out(kHelloAnswer, 0x10).put(8, 0x5543u, 4).put(0xc, 0x4d52u, 4));
}
void serve_link() {
    auto next_open = Clock::now();
    for (int last = -2;;) {
        {
            const std::lock_guard<std::mutex> guard(online_lock);
            char text[160] = "";
            link_state = link::state(text, sizeof text);
            if (link_state != last) online_log("link to RPCN: %d%s%s", link_state, *text ? ": " : "", text);
            if (link_state == U2O_READY && last != U2O_READY) link::find_world();
            last = link_state;
            U2oEvent event;
            for (int i = 0; i < 64 && link::poll(&event); ++i) take(event);
            if (link_state != U2O_READY && link_state != U2O_CONNECTING && Clock::now() >= next_open) {
                next_open = Clock::now() + std::chrono::seconds(10);
                link::close();
                const char *relay = std::getenv("UNCHARTED_TLOU_RELAY"); /* never logged */
                link::open(relay ? relay : "", kCommunicationId);
            }
            receive_controls();
            send_controls();
            answer_hello();
        }
        online_changed.notify_all();
        std::this_thread::sleep_for(milliseconds(4));
    }
}

}  // namespace

bool online_enabled() {
    static const bool enabled = [] {
        const char *relay = std::getenv("UNCHARTED_TLOU_RELAY");
        link::Path library;
        if (!runtime_is_tlou() || !relay || !*relay || !link::env_path("UNCHARTED_TLOU_ONLINE_LIB", library)) return false;
        std::string why;
        if (link::start(library, why)) return true;
        online_log("off: %s", why.c_str());
        return false;
    }();
    return enabled;
}
void online_log(const char *format, ...) {
    char line[512];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(line, sizeof line, format, arguments);
    va_end(arguments);
    std::printf("The Last of Us online: %s\n", line);
    std::fflush(stdout);
}
void online_start() {
    static std::once_flag once;
    std::call_once(once, [] { std::thread(serve_link).detach(); });
}
bool signed_in() { return link_state == U2O_READY && world; }
const std::string &own_npid() {
    static const std::string npid = [] {
        const char *name = std::getenv("UNCHARTED_U2MP_NPID");
        return std::string(name ? name : "").substr(0, 16);
    }();
    return npid;
}

void rooms_input(Connection &connection) {
    if (server && server != &connection) rooms_closed(*server);
    server = &connection;
    for (;;) {
        const int size = message_size(reinterpret_cast<const uint8_t *>(connection.from_game.data()), connection.from_game.size());
        if (size < 0) {
            online_log("session server: unknown message %02x%02x%02x%02x", static_cast<uint8_t>(connection.from_game[0]),
                       static_cast<uint8_t>(connection.from_game[1]), static_cast<uint8_t>(connection.from_game[2]),
                       static_cast<uint8_t>(connection.from_game[3]));
            connection.ended = true;
        }
        if (size <= 0 || connection.from_game.size() < static_cast<size_t>(size)) return;
        const std::string message = connection.from_game.substr(0, static_cast<size_t>(size));
        connection.from_game.erase(0, message.size());
        handle(message);
    }
}
void rooms_closed(Connection &connection) {
    if (server != &connection) return;
    server = nullptr;
    greeting = false;
    while (!rooms.empty()) leave(rooms.begin()->first);
    requests.clear();
    controls.clear();
    online_log("session server: closed by the game");
}

int32_t peer_connection(const std::string &npid) {
    const auto found = peers.find(npid);
    return found == peers.end() ? 0 : found->second.connection;
}
int32_t peer_activate(const std::string &npid) {
    Peer &p = peer(npid);
    if (!p.connection) p.connection = ++last_connection;
    p.wanted = true;
    if (npid == own_npid()) return p.connection;
    p.state = link::peer_state(npid.c_str(), &p.rtt_us);
    if (p.state == U2O_PEER_ACTIVE) peer_changed(npid, p.state, p.rtt_us);
    else connect_peer(npid, p);
    return p.connection;
}
bool peer_terminate(int32_t connection) {
    for (auto &[npid, p] : peers) {
        if (!connection || p.connection != connection) continue;
        link::peer_disconnect(npid.c_str());
        p.connection = 0;
        p.wanted = p.asked = false;
        p.state = U2O_PEER_INACTIVE;
        signals.push_back({connection, kDead, kEndedByUs});
        return true;
    }
    return false;
}
bool peer_status(int32_t connection, std::string &npid, int32_t &status, uint32_t &address, uint32_t &rtt_us) {
    for (auto &[name, p] : peers) {
        if (!connection || p.connection != connection) continue;
        npid = name;
        uint32_t fresh = 0;
        if (link::peer_state(name.c_str(), &fresh) == U2O_PEER_ACTIVE && fresh) p.rtt_us = fresh;
        status = p.state == U2O_PEER_ACTIVE ? 2 : p.state == U2O_PEER_PENDING || p.wanted ? 1 : 0;
        address = p.address;
        rtt_us = p.rtt_us;
        return true;
    }
    return false;
}
bool peers_linked() {
    return std::any_of(peers.begin(), peers.end(), [](const auto &peer) { return peer.second.state == U2O_PEER_ACTIVE; });
}
bool next_signal(SignalEvent &event) {
    if (signals.empty()) return false;
    event = signals.front();
    signals.pop_front();
    return true;
}
uint32_t peer_address(const std::string &npid) { return peer(npid).address; }
std::string peer_at(uint32_t address) {
    for (const auto &[npid, p] : peers) if (p.address == address) return npid;
    return {};
}

}  // namespace tlou
