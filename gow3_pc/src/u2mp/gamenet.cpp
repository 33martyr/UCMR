// u2mp game transport bridge (see gamenet.h). Addresses: Uncharted 2 PS4 1.02 image offsets; PS3
// 1.10 originals in the comments. Field map: u2mp/docs/TRANSPORT-INTERFACE.md sections 1.4 and 2.
#include "gamenet.h"

#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <vector>

#include "bitstream.h"
#include "gamenet_rules.h"
#include "ps3_events.h"
#include "ps3_form.h"
#include "ps3_link.h"
#include "u2mp_internal.h"

namespace u2mp::gamenet {
namespace {

namespace rules = gamenet_rules;

// ---- guest addresses ------------------------------------------------------------------------
constexpr uint64_t kRecords = 0x1152a18;     // 32 connection records, 0x220 bytes each
constexpr uint64_t kRecordSize = 0x220;
constexpr int kRecordCount = 32;
constexpr uint64_t kTalkLevel = 0x1c8;        // float, PS3 voice record talking level (no PS4 code writes it)
constexpr uint64_t kMessageVtable = 0x103fc80;
constexpr uint64_t kFrameClock = 0x1116180 + 0x204;  // game frame counter (300 per second)
constexpr uint64_t kNoopHook = 0x5e9d80;             // M+0x150 receive hook the game installs
constexpr uint64_t kNeverExpires = 0x619da0;         // the events' shared "expired?" method (vtable +0x30)

// Message layer (M = record + 0x40) fields
constexpr uint64_t M_NEXT_SEQ = 0x08, M_RECV_SEQ = 0x0c, M_RECV_BITS = 0x14, M_ACKED_SEQ = 0x18;
constexpr uint64_t M_LAST_SEND = 0xa4, M_LAST_RECV = 0xa8;
constexpr uint64_t M_INFLIGHT_HEAD = 0x100, M_INFLIGHT_TAIL = 0x108;
constexpr uint64_t M_RELIABLE_HEAD = 0x110, M_UNRELIABLE_HEAD = 0x120, M_HOOK = 0x150;
// The sender id the message Apply (0x62dc50) files a type 46 under: "connection +0x160" (SESSION-INTERFACE 1.5); the
// connection an Apply gets is M (gameplay2.cpp). Ours on PS3 records only: the record key.
constexpr uint64_t M_SENDER = 0x160;
// Packet record (ours, 0x18 bytes as the game's AllocPacketRecord): +0 seq, +8 next, +0x10 messages
constexpr uint64_t R_SEQ = 0x00, R_NEXT = 0x08, R_MESSAGES = 0x10;

constexpr uint32_t kMaxBits = 1200 * 8;   // the message layer's packet budget

using ReadMessagesFn = void(U2MP_GUEST *)(void *M, void *bitstream);
using WriteMessagesFn = void(U2MP_GUEST *)(void *M, void *bitstream, void *record);
using PacketFn = void(U2MP_GUEST *)(void *M, void *record);
using ResetFn = void(U2MP_GUEST *)(void *M);

struct Fns {
    ReadMessagesFn read;
    WriteMessagesFn write;
    PacketFn delivered, lost;
    ResetFn reset;
} fn{};

template <typename T> T &field(uint64_t object, uint64_t offset) { return *reinterpret_cast<T *>(object + offset); }

// The game's BitStream and its bit functions: bitstream.h.

// ---- peers ----------------------------------------------------------------------------------
struct Peer {
    bool used = false;
    int record = -1;
    bool direct = true;
    rules::Cadence cadence{};
    bool window_full = false;   // logged once per stall
};
Peer peers[net::kMaxPeers + 1];
net::Transport *transport = nullptr;

uint64_t record_address(int index) { return uint64_t(uintptr_t(image.base)) + kRecords + uint64_t(index) * kRecordSize; }
uint64_t layer_of(int index) { return record_address(index) + 0x40; }

double game_time() { return double(field<uint32_t>(uint64_t(uintptr_t(image.base)), kFrameClock)) / 300.0; }

// The packet records' message lists are walked (I2) and handed back (I3) only once a packed record
// showed the layout TRANSPORT-INTERFACE 1.3 gives (event at node +0, next at +0x20): 0 not seen yet,
// 1 confirmed, -1 differs (I2 then counts any in-flight packet, I3 stays off).
int lists_ok = 0;
void check_record_list(uint64_t record) {
    const uint64_t list = field<uint64_t>(record, R_MESSAGES);
    if (lists_ok || !list) return;
    const uint64_t base = uint64_t(uintptr_t(image.base));
    lists_ok = rules::plausible_messages(list, base, base + image.size) ? 1 : -1;
    log("game transport: packet record message list %s", lists_ok > 0 ? "layout confirmed"
                                                                    : "layout differs: in-flight scan and snapshot expiry off");
}

// I3: the type-12 time stamp (the first payload word, f32 net clock seconds) is used only once 8
// queued snapshots carried a value within 0.5 s of the net clock; one outside [now - 60 s, now + 0.1 s]
// (or not a number) turns expiry off. 0 checking, 1 confirmed, -1 off.
int stamps_ok = 0, stamps_seen = 0;
void check_stamp(uint64_t ev, double now) {
    if (stamps_ok) return;
    if (stamps_seen == 0) {
        const uint64_t base = uint64_t(uintptr_t(image.base));
        const uint64_t expiry = field<uint64_t>(field<uint64_t>(ev, 0), 0x30);
        if (expiry == base + kNeverExpires) log("snapshot expiry: type 12 uses the shared \"never expires\" method");
        else log("snapshot expiry: type 12 has its own expiry method at %#llx", (unsigned long long)(expiry - base));
    }
    const double age = now - double(field<float>(ev, rules::kEventStamp));
    if (!(age >= -0.1 && age <= 60.0)) {
        stamps_ok = -1;
        log("snapshot expiry off: type 12 first payload word %#x is no net clock time (now %.3f)",
            field<uint32_t>(ev, rules::kEventStamp), now);
    } else if (age <= 0.5 && ++stamps_seen == 8) {
        stamps_ok = 1;
        log("snapshot expiry on: type 12 time stamps follow the net clock (last %.3f s old)", age);
    }
}

// I3 (PS3 0x467d20): before the send decision, every expired message leaves the unreliable queue.
// Only mode-2 snapshots expire, so they are handed back as a lost packet's messages: the game's own
// loss handling releases mode 2 (event reference, relay list, node) the way its reset does.
void expire_peer(const char *what, unsigned id, Peer &peer, double now) {
    const uint64_t M = layer_of(peer.record);
    if (lists_ok < 0 || stamps_ok < 0) return;
    if (stamps_ok == 0) {
        for (uint64_t n = field<uint64_t>(M, M_UNRELIABLE_HEAD); n && stamps_ok == 0; n = field<uint64_t>(n, rules::kNodeNext)) {
            const uint64_t ev = field<uint64_t>(n, rules::kNodeEvent);
            if (field<uint8_t>(ev, rules::kEventType) == rules::kCharacterMove) check_stamp(ev, now);
        }
        if (stamps_ok <= 0) return;
    }
    if (lists_ok == 0) return;
    const uint64_t gone = rules::unlink_expired(M, now);
    if (!gone) return;
    int count = 0;
    for (uint64_t n = gone; n; n = field<uint64_t>(n, rules::kNodeNext)) ++count;
    log("Message type %i has expired (%d, %s %u)", int(rules::kCharacterMove), count, what, id);
    alignas(16) uint8_t record[0x18] = {};
    *reinterpret_cast<uint32_t *>(record + R_SEQ) = field<uint32_t>(M, M_ACKED_SEQ);
    *reinterpret_cast<uint64_t *>(record + R_MESSAGES) = gone;
    fn.lost(reinterpret_cast<void *>(M), record);
}

// On a cadence tick: something is pending (queued messages, or an in-flight packet that holds a mode 0 / 1 message).
// `queued` tells whether a queue has messages.
bool pending_messages(uint64_t M, bool &queued) {
    queued = field<uint64_t>(M, M_RELIABLE_HEAD) || field<uint64_t>(M, M_UNRELIABLE_HEAD);
    return queued || (lists_ok > 0 ? rules::inflight_needs_ack(M) : field<uint64_t>(M, M_INFLIGHT_HEAD) != 0);
}

// The PS3 header writer (0x4652cc / 0x465138): kind byte 0, hasMessages 1, seq 11, ack 10, bits 32, then the game's
// pack into `words` (zeroed: the game's writes OR into them). With more than 30 unacknowledged packets (`full`) an
// ack-only header, sequence not advanced. Returns the stream's bit count. `ps3`: the pack runs for a PS3 peer's
// record (ps3_form.h).
uint32_t write_packet(uint64_t M, std::vector<uint32_t> &words, bool ps3, bool &full) {
    words.assign(kMaxBits / 32 + 64, 0);
    BitStream bs{words.data(), 0, kMaxBits + 32 * 32, 0};
    const uint32_t next = field<uint32_t>(M, M_NEXT_SEQ), acked = field<uint32_t>(M, M_ACKED_SEQ);
    full = rules::window_full(next, acked);
    if (full) {   // more than 30 unacknowledged: an ack-only packet
        ps3_link::write_header(bs, {0, next, field<uint32_t>(M, M_RECV_SEQ), field<uint32_t>(M, M_RECV_BITS)});
        return bs.bits;
    }
    const uint32_t seq = next + 1;
    field<uint32_t>(M, M_NEXT_SEQ) = seq;
    auto *record = static_cast<uint8_t *>(std::calloc(1, 0x18));
    *reinterpret_cast<uint32_t *>(record + R_SEQ) = seq;
    const uint64_t r = uint64_t(uintptr_t(record));
    if (uint64_t tail = field<uint64_t>(M, M_INFLIGHT_TAIL)) field<uint64_t>(tail, R_NEXT) = r;
    else field<uint64_t>(M, M_INFLIGHT_HEAD) = r;
    field<uint64_t>(M, M_INFLIGHT_TAIL) = r;
    ps3_link::write_header(bs, {1, seq, field<uint32_t>(M, M_RECV_SEQ), field<uint32_t>(M, M_RECV_BITS)});
    // The pack's own soft limit is kMaxBits; the message it starts just under it still has to fit,
    // or the game's inline writes assert: room for 1024 more bits (still within kMaxPacket).
    bs.max_bits = kMaxBits + 1024;
    {
        ps3_form::Scope scope(ps3);
        fn.write(reinterpret_cast<void *>(M), &bs, record);
    }
    check_record_list(r);
    return bs.bits;
}

void send_peer(uint8_t slot, Peer &peer, double now) {
    const uint64_t M = layer_of(peer.record);
    if (!rules::tick(peer.cadence, now)) return;
    bool queued = false;
    const bool pending = pending_messages(M, queued);
    if (!rules::send(peer.cadence, now, pending)) return;
    static bool logged_queued = false;
    if (queued && !logged_queued) {
        logged_queued = true;
        log("game transport: first packet with queued events, slot %u reliable %s unreliable %s", unsigned(slot),
            field<uint64_t>(M, M_RELIABLE_HEAD) ? "yes" : "no", field<uint64_t>(M, M_UNRELIABLE_HEAD) ? "yes" : "no");
    }
    std::vector<uint32_t> words;
    bool full = false;
    const uint32_t bits = write_packet(M, words, false, full);
    if (full && !peer.window_full) log("game transport: slot %u window full", unsigned(slot));
    peer.window_full = full;
    field<float>(M, M_LAST_SEND) = float(now);
    const size_t bytes = (size_t(bits) + 31) / 32 * 4;
    std::vector<uint8_t> message(1 + bytes);
    message[0] = kGamePacket;   // the session layer's channel tag
    std::memcpy(message.data() + 1, words.data(), bytes);
    transport->send(slot, false, message.data(), message.size());
}

// The PS3 header reader and ack processing (0x465218 / 0x464cb8), then unpack (M vtable[1]).
void receive_peer(Peer &peer, const uint8_t *data, size_t size, double now) {
    const uint64_t M = layer_of(peer.record);
    field<float>(M, M_LAST_RECV) = float(now);   // PS3: stamped first, for every datagram
    if (size < 8 || size > (kMaxBits + 1024) / 8 + 64 || size % 4) return;
    std::vector<uint32_t> words(size / 4 + 2, 0);   // one spare word: the game reads ahead
    std::memcpy(words.data(), data, size);
    BitStream bs{words.data(), 0, uint32_t(size * 8), 0};
    uint32_t kind, has_messages, seq, ack, ack_bits;
    if (!read_bits(bs, kind, 8) || kind != 0 || !read_bits(bs, has_messages, 1) || !read_bits(bs, seq, 11) ||
        !read_bits(bs, ack, 10) || !read_bits(bs, ack_bits, 32))
        return;
    uint32_t &recv_seq = field<uint32_t>(M, M_RECV_SEQ);
    uint32_t &recv_bits = field<uint32_t>(M, M_RECV_BITS);
    uint32_t &acked_seq = field<uint32_t>(M, M_ACKED_SEQ);
    const uint32_t next_seq = field<uint32_t>(M, M_NEXT_SEQ);
    // Extend the 11-bit sequence and the 10-bit ack with the high bits we know.
    uint32_t full_seq = (recv_seq & ~0x7ffu) | seq;
    if (int32_t(full_seq - recv_seq) < -1024) full_seq += 0x800;
    else if (int32_t(full_seq - recv_seq) > 1024) full_seq -= 0x800;
    uint32_t full_ack = (next_seq & ~0x3ffu) | ack;
    if (int32_t(full_ack - next_seq) > 0) full_ack -= 0x400;
    if (int32_t(full_seq - recv_seq) > 31 || int32_t(full_ack - next_seq) > 0) {
        static bool logged_refused = false;
        if (!logged_refused) {
            logged_refused = true;
            log("game transport: ignoring a packet, seq %u (have %u) ack %u (next %u)", seq, recv_seq, ack, next_seq);
        }
        return;   // "Ignoring Packet"
    }
    const bool fresh = int32_t(full_seq - recv_seq) > 0;
    if (fresh) {
        const uint32_t shift = full_seq - recv_seq;
        recv_bits = (shift >= 32 ? 0 : recv_bits << shift) | has_messages;
        recv_seq = full_seq;
    }
    // Every in-flight record up to the ack: delivered if its bit is set, else lost.
    if (int32_t(full_ack - acked_seq) > 0) {
        while (uint64_t r = field<uint64_t>(M, M_INFLIGHT_HEAD)) {
            const uint32_t rseq = field<uint32_t>(r, R_SEQ);
            if (int32_t(rseq - full_ack) > 0) break;
            const uint32_t back = full_ack - rseq;
            field<uint64_t>(M, M_INFLIGHT_HEAD) = field<uint64_t>(r, R_NEXT);
            if (!field<uint64_t>(M, M_INFLIGHT_HEAD)) field<uint64_t>(M, M_INFLIGHT_TAIL) = 0;
            field<uint64_t>(r, R_NEXT) = 0;
            if (back < 32 && (ack_bits >> back & 1)) fn.delivered(reinterpret_cast<void *>(M), reinterpret_cast<void *>(r));
            else fn.lost(reinterpret_cast<void *>(M), reinterpret_cast<void *>(r));
            std::free(reinterpret_cast<void *>(r));
        }
        acked_seq = full_ack;
    }
    static bool logged_recv = false, logged_messages = false;
    if (!logged_recv) {
        logged_recv = true;
        log("game transport: first packet accepted, record %d, seq %u, messages %u", peer.record, full_seq, has_messages);
    }
    if (fresh && has_messages) {
        if (!logged_messages) {
            logged_messages = true;
            log("game transport: first message packet unpacked, seq %u, %u bytes", full_seq, unsigned(size));
        }
        fn.read(reinterpret_cast<void *>(M), &bs);
    }
}

// ---- connection records ---------------------------------------------------------------------------------------
// A free record whose message layer is constructed, taken for `key`: -1 none free, -2 record `index` has no layer.
int claim_record(uint32_t key, bool direct, int &index) {
    for (int i = 0; i < kRecordCount; ++i) {
        const uint64_t rec = record_address(i);
        if (field<uint8_t>(rec, 0x04)) continue;
        index = i;
        if (field<uint64_t>(layer_of(i), 0) != uint64_t(uintptr_t(image.base)) + kMessageVtable) return -2;
        field<uint32_t>(rec, 0x00) = key;
        field<uint8_t>(rec, 0x04) = 1;
        // +0x0e is "relayed", not "direct": SendEvent 0x644ab0 queues to a record only when it is 0,
        // else the player goes on the relay list that only the host's slot sends.
        field<uint8_t>(rec, 0x06) = direct ? 0 : 1;
        field<uint32_t>(rec, 0x2c) = 0x0100007f;   // any non-zero address and port: the lag check needs them
        field<uint16_t>(rec, 0x30) = 1;
        field<int32_t>(rec, 0x34) = int32_t(key);
        field<int32_t>(rec, 0x38) = 1;
        fn.reset(reinterpret_cast<void *>(layer_of(i)));
        field<uint64_t>(layer_of(i), M_HOOK) = uint64_t(uintptr_t(image.base)) + kNoopHook;
        return i;
    }
    return -1;
}

void release_record(int i) {
    const uint64_t M = layer_of(i);
    // The in-flight packet records are ours (calloc): hand their messages back as lost and free
    // them here, so the game's reset (which frees records with its own allocator) finds none.
    while (uint64_t r = field<uint64_t>(M, M_INFLIGHT_HEAD)) {
        field<uint64_t>(M, M_INFLIGHT_HEAD) = field<uint64_t>(r, R_NEXT);
        field<uint64_t>(r, R_NEXT) = 0;
        fn.lost(reinterpret_cast<void *>(M), reinterpret_cast<void *>(r));
        std::free(reinterpret_cast<void *>(r));
    }
    field<uint64_t>(M, M_INFLIGHT_TAIL) = 0;
    fn.reset(reinterpret_cast<void *>(M));   // frees the queues, resets the sequence counters
    const uint64_t rec = record_address(i);
    field<uint8_t>(rec, 0x04) = 0;
    field<uint8_t>(rec, 0x06) = 1;
    field<int32_t>(rec, 0x38) = 0;
    field<uint32_t>(rec, 0x00) = 0;
}

// Another record in use holds `key`.
bool key_taken(uint32_t key, int except) {
    for (int i = 0; i < kRecordCount; ++i)
        if (i != except && field<uint8_t>(record_address(i), 0x04) && field<uint32_t>(record_address(i), 0x00) == key)
            return true;
    return false;
}

// ---- PS3 peers (crossplay-ps3.md section 9) ------------------------------------------------
namespace pl = ps3_link;

struct Ps3Peer {
    uint32_t handle = 0;     // the caller's name of the peer; 0 = unused
    Peer peer;               // its record, the data cadence (on the link clock), the window-full flag
    double next_ping = 0;    // link clock
    double last_data = 0;    // link clock of its last kind-0 packet, or of the attach (the silence rule)
    int32_t latency = -1;    // the last pong: ms, half the round trip
    bool relayed = false;    // the silence rule relayed it (client, matchmaking)
    bool kicked = false;     // the silence rule asked to kick it (host, matchmaking)
    bool attach_failed = false, sent = false, received = false, unpacked = false;
    bool stale_logged = false, ack_logged = false, bad_logged = false, pong_logged = false;
};
Ps3Peer ps3_peers[net::kMaxPeers];
int ps3_count = 0;   // records attached
Ps3Io ps3_io{};
void (*ps3_after_unpack)() = nullptr;
uint32_t ps3_host = 0;   // the peer hosting our game session when it is a PS3
bool ps3_matchmaking = false, ps3_hosting = false;
pl::ClockSync ps3_clock;
uint32_t ps3_rng = 0x6a09e667u;

// The link clock (crossplay-ps3.md section 9): seconds since the first use, never moved by the net clock sync (a PS3 runs its link
// timers on the frame counter for the same reason).
double link_time() {
    static const auto start = std::chrono::steady_clock::now();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

Ps3Peer *ps3_find(uint32_t handle) {
    if (!handle) return nullptr;
    for (Ps3Peer &p : ps3_peers)
        if (p.handle == handle) return &p;
    return nullptr;
}

void ps3_send(const Ps3Peer &p, const std::vector<uint8_t> &bytes) {
    if (ps3_io.send && !bytes.empty() && bytes.size() <= pl::kMaxDatagram) ps3_io.send(p.handle, bytes.data(), bytes.size());
}

void ps3_send_small(const Ps3Peer &p, uint8_t kind, std::initializer_list<uint32_t> fields) {
    std::vector<uint8_t> out;
    if (pl::encode(kind, fields, out)) ps3_send(p, out);
}

// F10 for one PS3 record: expiry, the 10 s ping, then on the 50 ms tick a kind-0 packet when something is pending or
// the 2 s keep-alive is due: the header, the game's pack (in the PS3 form), the voice bit 0, big-endian bytes, cut to
// ceil(bits / 8).
void ps3_send_peer(Ps3Peer &p, double link_now, double net_now) {
    const uint64_t M = layer_of(p.peer.record);
    expire_peer("PS3 peer", p.handle, p.peer, net_now);
    if (pl::ping_due(p.next_ping, link_now)) ps3_send_small(p, pl::kPing, {pl::f32_bits(float(link_now))});
    if (!rules::tick(p.peer.cadence, link_now)) return;
    bool queued = false;
    const bool pending = pending_messages(M, queued);
    if (!rules::send(p.peer.cadence, link_now, pending)) return;
    std::vector<uint32_t> words;
    bool full = false;
    uint32_t bits = write_packet(M, words, true, full);
    if (full && !p.peer.window_full) log("ps3 link: peer %u window full", p.handle);
    p.peer.window_full = full;
    field<float>(M, M_LAST_SEND) = float(net_now);
    const uint32_t capacity = uint32_t(words.size() * 32);
    if (bits >= capacity) bits = capacity - 1;   // a pack past its limit (the game would have asserted)
    BitStream bs{words.data(), bits, capacity, 0};
    pl::write_no_voice(bs);
    std::vector<uint8_t> bytes;
    pl::to_bytes(words.data(), bs.bits, bytes);
    if (!p.sent) {
        p.sent = true;
        log("ps3 link: first data packet to peer %u (record %d): %zu bytes, %u bits%s: %s", p.handle, p.peer.record,
            bytes.size(), bs.bits, queued ? ", events queued" : "", pl::hex(bytes.data(), bytes.size()).c_str());
    }
    ps3_send(p, bytes);
}

// F12 for one PS3 record (R3, R5): last receive first, the header, the upward sequence and ack rules, the fresh bits,
// the acknowledged packets delivered / lost, then the game's unpack (in the PS3 form) for a fresh packet with
// messages. The unpack stops at the reliable section's end bit: the voice block after it is never read. The words
// after the packet are zero (ps3_events::kUnpackSpareBits): the unpack has no end-of-stream test, so an event cut by
// the end, or one a guard refused (crossplay-ps3-events.md section 5), reads zeros there and the lists end.
void ps3_receive_data(Ps3Peer &p, const uint8_t *data, size_t size, double link_now, double net_now) {
    const uint64_t M = layer_of(p.peer.record);
    p.last_data = link_now;
    field<float>(M, M_LAST_RECV) = float(net_now);
    std::vector<uint32_t> words;
    BitStream bs{nullptr, 0, pl::to_words(data, size, words), 0};
    words.resize(words.size() + ps3_events::kUnpackSpareBits / 32, 0);
    bs.data = words.data();
    pl::Header h;
    if (!pl::read_header(bs, h)) return;   // (acceptable() let only 8 bytes and more through)
    pl::Counters c{field<uint32_t>(M, M_NEXT_SEQ), field<uint32_t>(M, M_RECV_SEQ), field<uint32_t>(M, M_RECV_BITS),
                     field<uint32_t>(M, M_ACKED_SEQ)};
    pl::Taken t;
    switch (pl::accept(c, h, t)) {
    case pl::Take::Stale:
        if (!p.stale_logged) {
            p.stale_logged = true;
            log("ps3 link: peer %u: a packet with sequence %u dropped (highest %u: older or more than 31 ahead; once)",
                p.handle, h.seq, c.recv_seq);
        }
        return;
    case pl::Take::AckAhead:
        if (!p.ack_logged) {
            p.ack_logged = true;
            log("ps3 link: peer %u Ignoring Packet: ack %u > %u (once)", p.handle, h.ack, c.next_seq);
        }
        return;
    case pl::Take::Accept: break;
    }
    while (uint64_t r = field<uint64_t>(M, M_INFLIGHT_HEAD)) {
        const uint32_t rseq = field<uint32_t>(r, R_SEQ);
        if (int32_t(rseq - t.ack) > 0) break;
        field<uint64_t>(M, M_INFLIGHT_HEAD) = field<uint64_t>(r, R_NEXT);
        if (!field<uint64_t>(M, M_INFLIGHT_HEAD)) field<uint64_t>(M, M_INFLIGHT_TAIL) = 0;
        field<uint64_t>(r, R_NEXT) = 0;
        if (pl::delivered(t.ack, h.ack_bits, rseq)) fn.delivered(reinterpret_cast<void *>(M), reinterpret_cast<void *>(r));
        else fn.lost(reinterpret_cast<void *>(M), reinterpret_cast<void *>(r));
        std::free(reinterpret_cast<void *>(r));
    }
    pl::take(c, t, h.has_messages);
    field<uint32_t>(M, M_RECV_SEQ) = c.recv_seq;
    field<uint32_t>(M, M_RECV_BITS) = c.recv_bits;
    field<uint32_t>(M, M_ACKED_SEQ) = c.acked_seq;
    if (!p.received) {
        p.received = true;
        log("ps3 link: first data packet from peer %u accepted (record %d): seq %u, ack %u, messages %u, %zu bytes",
            p.handle, p.peer.record, t.seq, t.ack, h.has_messages, size);
    }
    if (!t.fresh || !h.has_messages) return;
    if (!p.unpacked) {
        p.unpacked = true;
        log("ps3 link: first message packet from peer %u unpacked, seq %u, %zu bytes", p.handle, t.seq, size);
    }
    // A type 46 in this packet goes to the mailbox under the record key (crossplay-ps3.md 10.2); the session takes it out
    // right after the unpack, before a game reader can see its big-endian payload.
    field<uint32_t>(M, M_SENDER) = field<uint32_t>(record_address(p.peer.record), 0x00);
    {
        ps3_form::Scope scope(true);
        fn.read(reinterpret_cast<void *>(M), &bs);
    }
    if (ps3_after_unpack) ps3_after_unpack();
}

void ps3_frame() {
    const double link_now = link_time(), net_now = game_time();
    for (Ps3Peer &p : ps3_peers) {
        if (!p.handle) continue;
        // The silence rule (F18, R13): matchmaking only; a client relays through the host, the host kicks.
        switch (pl::silence(ps3_matchmaking, ps3_hosting, p.relayed || p.kicked, p.last_data, link_now)) {
        case pl::Silence::Relay:
            p.relayed = true;
            field<uint8_t>(record_address(p.peer.record), 0x06) = 1;
            log("*************** PS3 peer %u has left : timed out (no data packet for %.0f s: relayed through the host)",
                p.handle, pl::kSilenceSeconds);
            break;
        case pl::Silence::Kick:
            p.kicked = true;
            log("*************** PS3 peer %u has left : timed out (no data packet for %.0f s: kicked)", p.handle,
                pl::kSilenceSeconds);
            if (ps3_io.silent) ps3_io.silent(p.handle);
            break;
        case pl::Silence::None: break;
        }
        if (!p.handle) continue;   // the kick detached it
        ps3_send_peer(p, link_now, net_now);
    }
    // F7 (R8): a client asks its PS3 host for the net clock until 8 answers came (only the host's answers count).
    Ps3Peer *host = ps3_find(ps3_host);
    if (!host || !ps3_io.net_clock) return;
    ps3_rng = ps3_rng * 1664525u + 1013904223u;
    if (!ps3_clock.request_due(link_now, double(ps3_rng >> 8) / double(1u << 24))) return;
    const uint32_t asked = ps3_io.net_clock();
    ps3_clock.sent(int32_t(asked));
    ps3_send_small(*host, pl::kClockRequest, {asked});
    if (ps3_clock.count() == 0) {
        static uint32_t logged_host = 0;
        if (logged_host != ps3_host) log("ps3 link: net clock: asking the PS3 host (peer %u) for its clock", ps3_host);
        logged_host = ps3_host;
    }
}

}  // namespace

void set_transport(net::Transport *t) { transport = t; }

void frame(double now) {
    if (!fn.write) return;
    if (transport) {
        for (uint8_t slot = 0; slot <= net::kMaxPeers; ++slot) {
            if (!peers[slot].used) continue;
            expire_peer("slot", slot, peers[slot], now);
            if (peers[slot].direct) send_peer(slot, peers[slot], now);
        }
    }
    if (ps3_count > 0) ps3_frame();   // nothing to do (and no clock read) without a PS3 record
}

double clock() { return fn.write ? game_time() : 0; }

int attach(uint8_t slot, uint32_t key, bool direct) {
    if (slot > net::kMaxPeers || !key) return -1;
    detach(slot);
    int i = -1;
    const int r = claim_record(key, direct, i);
    if (r == -2) log("connection record %d has no message layer yet, slot %u not attached", i, slot);
    if (r == -1) log("no free connection record for slot %u", slot);
    if (r < 0) return -1;
    peers[slot] = Peer{true, r, direct, {}, false};
    return r;
}

void detach(uint8_t slot) {
    if (slot > net::kMaxPeers || !peers[slot].used) return;
    release_record(peers[slot].record);
    peers[slot] = Peer{};
}

// ---- PS3 peers ---------------------------------------------------------------------------------------------------
void set_ps3_io(const Ps3Io &io) { ps3_io = io; }

bool ps3_attached(uint32_t peer) { return ps3_find(peer) != nullptr; }

int attach_ps3(uint32_t peer, uint32_t key) {
    if (!peer || !key || !fn.write) return -1;
    if (Ps3Peer *p = ps3_find(peer)) {
        set_ps3_key(peer, key);
        return p->peer.record;
    }
    Ps3Peer *slot = nullptr;
    for (Ps3Peer &p : ps3_peers)
        if (!p.handle && !slot) slot = &p;
    static uint32_t failed_for = 0;   // the last peer whose attach failed: logged once until it works
    if (!slot) {
        if (failed_for != peer) log("ps3 link: peer %u: all %zu PS3 records in use: not attached", peer, std::size(ps3_peers));
        failed_for = peer;
        return -1;
    }
    if (key_taken(key, -1)) {
        if (failed_for != peer) log("ps3 link: peer %u: record key %u is taken by another record: not attached", peer, key);
        failed_for = peer;
        return -1;
    }
    int i = -1;
    const int r = claim_record(key, true, i);
    if (r < 0) {
        if (failed_for != peer)
            log("ps3 link: peer %u: %s: not attached", peer, r == -2 ? "the free record has no message layer yet" : "no free connection record");
        failed_for = peer;
        return -1;
    }
    if (failed_for == peer) failed_for = 0;
    *slot = Ps3Peer{};
    ++ps3_count;
    slot->handle = peer;
    slot->peer = Peer{true, r, true, {}, false};
    slot->last_data = link_time();
    field<uint32_t>(layer_of(r), M_SENDER) = key;
    log("ps3 link: peer %u: game record %d attached, key %u, direct (PS3 packet form)", peer, r, key);
    if (peer == ps3_host) {
        ps3_clock.restart();
        log("ps3 link: net clock: sampling the PS3 host again (its record is new)");
    }
    return r;
}

void set_ps3_key(uint32_t peer, uint32_t key) {
    Ps3Peer *p = ps3_find(peer);
    if (!p || !key) return;
    const uint64_t rec = record_address(p->peer.record);
    if (field<uint32_t>(rec, 0x00) == key) return;
    if (key_taken(key, p->peer.record)) {
        static uint32_t logged = 0;
        if (logged != key) log("ps3 link: peer %u: record key %u is taken by another record: key stays %u", peer, key,
                               field<uint32_t>(rec, 0x00));
        logged = key;
        return;
    }
    log("ps3 link: peer %u: record %d key %u -> %u", peer, p->peer.record, field<uint32_t>(rec, 0x00), key);
    field<uint32_t>(rec, 0x00) = key;
    field<int32_t>(rec, 0x34) = int32_t(key);
    field<uint32_t>(layer_of(p->peer.record), M_SENDER) = key;
}

void detach_ps3(uint32_t peer) {
    Ps3Peer *p = ps3_find(peer);
    if (!p) return;
    log("ps3 link: peer %u: game record %d removed", peer, p->peer.record);
    field<uint32_t>(layer_of(p->peer.record), M_SENDER) = 0;
    release_record(p->peer.record);
    *p = Ps3Peer{};
    --ps3_count;
}

void detach_all_ps3() {
    for (Ps3Peer &p : ps3_peers)
        if (p.handle) detach_ps3(p.handle);
}

bool any_ps3() { return ps3_count > 0; }

void set_ps3_unpacked(void (*after_unpack)()) { ps3_after_unpack = after_unpack; }

bool receive_ps3(uint32_t peer, const uint8_t *data, size_t size) {
    Ps3Peer *p = ps3_find(peer);
    if (!p || !fn.write) return false;
    if (!data || !pl::acceptable(data, size)) {
        if (!p->bad_logged) {
            p->bad_logged = true;
            log("ps3 link: peer %u: a datagram of kind %d, %zu bytes, is no PS3 packet: dropped (once)", peer,
                size ? int(data[0]) : -1, size);
        }
        return true;
    }
    const double link_now = link_time();
    if (data[0] == pl::kData) {
        ps3_receive_data(*p, data, size, link_now, game_time());
        return true;
    }
    pl::Small s;
    if (!pl::decode(data, size, s)) return true;
    switch (s.kind) {
    case pl::kClockRequest: {   // F8 / R7: answered at once, host and client alike
        if (!ps3_io.net_clock) break;
        const uint32_t clock = ps3_io.net_clock();
        ps3_send_small(*p, pl::kClockAnswer, {s.a, clock});
        static bool logged = false;
        if (!logged) log("ps3 link: net clock: answered the first clock request of peer %u (our clock %u)", peer, clock);
        logged = true;
        break;
    }
    case pl::kClockAnswer: {   // F8 / R8: a sample while we sample a PS3 host, only from that host
        if (!ps3_host || !ps3_io.net_clock || !ps3_io.step_net_clock || ps3_clock.done()) break;
        if (peer != ps3_host || !ps3_clock.echo_ours(int32_t(s.a))) {
            static bool logged = false;
            if (!logged)
                log("ps3 link: net clock: an answer from peer %u (sampling the host, peer %u) %s: not a sample (once)",
                    peer, ps3_host, peer != ps3_host ? "is not from the host" : "echoes no request of ours");
            logged = true;
            break;
        }
        const int32_t now = int32_t(ps3_io.net_clock());
        int32_t clock = 0;
        if (!ps3_clock.answer(now, int32_t(s.a), int32_t(s.b), clock)) break;
        const int32_t step = int32_t(uint32_t(clock) - uint32_t(now));
        ps3_io.step_net_clock(step);
        log("ps3 link: net clock: 8 samples from the PS3 host: clock moved by %+d ticks (%d -> %d)", int(step), int(now),
            int(clock));
        break;
    }
    case pl::kPing: ps3_send_small(*p, pl::kPong, {s.a}); break;   // F9 / R9: the f32 back bit for bit
    case pl::kPong: {
        const int32_t ms = pl::latency_ms(link_now, s.a);
        if (ms < 0) break;   // no sample (not a number, negative, absurd): the last latency stays
        p->latency = ms;
        if (!p->pong_logged) {
            p->pong_logged = true;
            log("ps3 link: peer %u: first pong, latency %d ms (half the round trip)", peer, int(p->latency));
        }
        break;
    }
    default: break;
    }
    return true;
}

void set_ps3_context(uint32_t host_peer, bool matchmaking, bool hosting) {
    ps3_matchmaking = matchmaking;
    ps3_hosting = hosting;
    if (host_peer == ps3_host) return;
    ps3_host = host_peer;
    ps3_clock.restart();
    if (host_peer) log("ps3 link: the game session's host is PS3 peer %u: net clock sampling starts", host_peer);
}

void restart_ps3_clock_sync(const char *why) {
    if (!ps3_host) return;
    ps3_clock.restart();
    log("ps3 link: net clock: sampling the PS3 host again (%s)", why ? why : "-");
}

int ps3_latency_ms(uint32_t peer) {
    const Ps3Peer *p = ps3_find(peer);
    return p ? int(p->latency) : -1;
}

// crossplay-ps3.md section 10: one reliable NetEventMessage to one record, no relay list. The event is the game's (factory
// 0x6180f0, type 46: +0xc code, +0x10 payload, +0x18 size); its payload comes from the Network heap, as the message
// Read takes it (events.cpp message_buffer), so the event's own destructor frees it when the record let go of it.
// QueueEvent 0x609fc0 (TRANSPORT-INTERFACE 1.2) takes its own reference in the queue node.
bool send_ps3_message(uint32_t peer, uint32_t code, const uint8_t *data, size_t size) {
    constexpr uint64_t kCreateEvent = 0x6180f0, kQueueEvent = 0x609fc0, kNetworkAlloc = 0xb332a0;
    constexpr size_t kMaxPayload = 0x1fb;   // a PS3 mailbox refuses size + 4 >= 0x200
    Ps3Peer *p = ps3_find(peer);
    if (!p || !fn.write || size > kMaxPayload || (size && !data)) return false;
    using CreateFn = uint64_t(U2MP_GUEST *)(int32_t);
    using AllocFn = uint64_t(U2MP_GUEST *)(uint64_t, const uint32_t *, uint64_t);
    using QueueFn = void(U2MP_GUEST *)(void *, void *, uint32_t, uint16_t *, bool);
    using DtorFn = void(U2MP_GUEST *)(void *);
    const uint64_t base = uint64_t(uintptr_t(image.base));
    const uint64_t ev = reinterpret_cast<CreateFn>(base + kCreateEvent)(46);
    if (!ev) return false;
    auto release = [&] {
        if (--field<uint8_t>(ev, 0x0a) == 0) reinterpret_cast<DtorFn>(field<uint64_t>(field<uint64_t>(ev, 0), 0x08))(
            reinterpret_cast<void *>(ev));
    };
    uint64_t buffer = 0;
    if (size) {
        static const uint32_t context[4] = {0x14};
        buffer = reinterpret_cast<AllocFn>(base + kNetworkAlloc)(size, context, 0x10);
        if (!buffer) {
            release();
            log("ps3 session: peer %u: no Network heap for a %zu-byte message 0x%x: not sent", peer, size, code);
            return false;
        }
        std::memcpy(reinterpret_cast<void *>(buffer), data, size);
    }
    field<uint32_t>(ev, 0x0c) = code;
    field<uint64_t>(ev, 0x10) = buffer;
    field<uint32_t>(ev, 0x18) = uint32_t(size);
    const uint8_t before = field<uint8_t>(ev, 0x0a);
    reinterpret_cast<QueueFn>(base + kQueueEvent)(reinterpret_cast<void *>(layer_of(p->peer.record)),
                                                  reinterpret_cast<void *>(ev), 0, nullptr, false);
    static bool logged = false;
    if (!logged) {
        logged = true;
        log("ps3 session: first message 0x%x to peer %u queued on record %d (%zu bytes, event references %u -> %u)",
            code, peer, p->peer.record, size, unsigned(before), unsigned(field<uint8_t>(ev, 0x0a)));
    }
    release();
    return true;
}

uint64_t message_layer(uint8_t slot) {
    return slot <= net::kMaxPeers && peers[slot].used ? layer_of(peers[slot].record) : 0;
}

void set_talk_levels(float (*level)(uint32_t key)) {
    if (!image.base) return;
    for (int i = 0; i < kRecordCount; ++i) {
        const uint64_t rec = record_address(i);
        field<float>(rec, kTalkLevel) = field<uint8_t>(rec, 0x04) ? level(field<uint32_t>(rec, 0x00)) : 0.0f;
    }
}

void receive(uint8_t slot, const uint8_t *data, size_t size) {
    if (slot > net::kMaxPeers || !peers[slot].used) return;
    receive_peer(peers[slot], data, size, game_time());
}

bool install() {
    const uint64_t base = uint64_t(uintptr_t(image.base));
    // (The records' message layers get their vtable from a static constructor (0x675570), which runs
    // after this install: attach() checks it when a peer connects.)
    const uint64_t vt = base + kMessageVtable;
    fn.read = reinterpret_cast<ReadMessagesFn>(field<uint64_t>(vt, 0x08));
    fn.write = reinterpret_cast<WriteMessagesFn>(field<uint64_t>(vt, 0x10));
    fn.delivered = reinterpret_cast<PacketFn>(field<uint64_t>(vt, 0x18));
    fn.lost = reinterpret_cast<PacketFn>(field<uint64_t>(vt, 0x20));
    fn.reset = reinterpret_cast<ResetFn>(base + 0x60ba10);
    if (uint64_t(uintptr_t(fn.read)) != base + 0x60a110 || uint64_t(uintptr_t(fn.write)) != base + 0x60ac70 ||
        uint64_t(uintptr_t(fn.delivered)) != base + 0x60b780 || uint64_t(uintptr_t(fn.lost)) != base + 0x60b8f0) {
        log("game transport: message layer vtable differs, not installed");
        return false;
    }
    log("game transport: packet layer ready");
    return true;
}

}  // namespace u2mp::gamenet
