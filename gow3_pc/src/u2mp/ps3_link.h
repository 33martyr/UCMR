// u2mp PS3 link: datagrams of a PS3 peer (U2 1.10 on RPCS3), which carry the game's bit stream itself instead of the
// PC transport (net.h). Spec: u2mp/docs/spec/crossplay-ps3.md L1, u2mp/docs/TRANSPORT-INTERFACE.md section 2.
//
// The stream is written MSB first into 32-bit words and a PS3 stores its words big-endian, so the first byte of
// the datagram is the packet kind: 0 data, 2 clock request {s32 the sender's net clock}, 3 clock answer {s32 that
// value echoed, s32 the answerer's net clock} (net clock: 300 ticks per second), 4 ping {f32 frame time}, 5 pong {f32
// echo}. Game-free and header-only, so tests/test_u2mp_peer_rules.cpp and
// tests/test_u2mp_ps3_link.cpp check it.
//
// The rules of the PS3 game link itself (crossplay-ps3.md section 9) are below the
// trace: the datagram form (big-endian words, ceil(bits / 8) bytes), the kind-0 header and its receive rules, the
// kinds 2..5, the clock sampling, the ping and silence rules. gamenet.cpp applies them to the PS4 message layers.
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <map>
#include <string>
#include <vector>

#include "bitstream.h"

namespace u2mp::ps3_link {

enum : uint8_t { kData = 0, kClockRequest = 2, kClockAnswer = 3, kPing = 4, kPong = 5 };
constexpr size_t kPingBytes = 5;   // the kind byte and the f32 (40 bits)

inline const char *kind_name(uint8_t k) {
    switch (k) {
    case kData: return "data";
    case kClockRequest: return "clock request";
    case kClockAnswer: return "clock answer";
    case kPing: return "ping";
    case kPong: return "pong";
    default: return "unknown";
    }
}

// The answer to a PS3 ping: kind 5 and the ping's f32 sent back bit for bit. The rest of the datagram (word padding,
// if the PS3 sends whole words) is echoed as it came. False for anything but a ping.
inline bool pong_for(const uint8_t *d, size_t n, std::vector<uint8_t> &out) {
    if (n < kPingBytes || d[0] != kPing) return false;
    out.assign(d, d + n);
    out[0] = kPong;
    return true;
}

// The first `max` bytes as hex pairs ("04 3f 80 00 00"), "..." after them when the datagram is longer.
inline std::string hex(const uint8_t *d, size_t n, size_t max = 32) {
    std::string s;
    char b[4];
    for (size_t i = 0; i < n && i < max; ++i) {
        std::snprintf(b, sizeof b, i ? " %02x" : "%02x", unsigned(d[i]));
        s += b;
    }
    if (n > max) s += " ...";
    return s;
}

// How much of one peer's datagrams the log gets, per packet kind: the first `dump_first` each with a hex dump, then
// one summary line per `period` seconds (count and sizes since the last line).
class Trace {
public:
    enum Action { None, Dump, Summary };
    struct Count {
        uint32_t n = 0;
        size_t min = 0, max = 0;
        double since = 0;
    };
    Trace() = default;
    Trace(unsigned dump_first, double period) : dump_first_(dump_first), period_(period) {}
    // One datagram of `kind` and `size` at `now`. Summary: `out` has the counts since the last line (this one
    // included); they start again.
    Action note(uint8_t kind, size_t size, double now, Count &out) {
        Kind &k = kinds_[kind];
        if (k.dumped < dump_first_) {
            ++k.dumped;
            return Dump;
        }
        Count &c = k.count;
        if (c.n == 0) {
            c.since = now;
            c.min = c.max = size;
        }
        ++c.n;
        if (size < c.min) c.min = size;
        if (size > c.max) c.max = size;
        if (now - c.since < period_) return None;
        out = c;
        c = Count{};
        return Summary;
    }

private:
    struct Kind {
        unsigned dumped = 0;
        Count count;
    };
    unsigned dump_first_ = 8;
    double period_ = 10.0;
    std::map<uint8_t, Kind> kinds_;
};

// ---- the datagram form (crossplay-ps3.md section 9) --------------------------------------------------
// A PS3 hands its bit stream to the socket as it lies in memory: 32-bit words of MSB-first bits, stored big-endian, so
// byte i of the datagram holds stream bits 8i..8i+7, and only the bytes that hold bits are sent (ceil(bits / 8)). No
// header of ours, no tag byte: the first byte is the packet kind.
constexpr size_t kMaxDatagram = 8191;   // a PS3's packet build buffer and its receive limit
constexpr uint32_t kHeaderBits = 8 + 1 + 11 + 10 + 32;   // kind, has messages, sequence, ack, ack bits

constexpr size_t bytes_for(uint32_t bits) { return (size_t(bits) + 7) / 8; }

// Stream words (the MSB-first u32 values bitstream.h holds) -> datagram bytes; the bits after the last one are 0.
inline void to_bytes(const uint32_t *words, uint32_t bits, std::vector<uint8_t> &out) {
    out.resize(bytes_for(bits));
    for (size_t i = 0; i < out.size(); ++i) out[i] = uint8_t(words[i / 4] >> (24 - 8 * (i % 4)));
    if (bits % 8) out.back() &= uint8_t(0xff << (8 - bits % 8));
}

// Datagram bytes -> zeroed stream words with one spare word (a reader may look one word ahead); returns the number of
// bits a reader may take: 8 per byte.
inline uint32_t to_words(const uint8_t *d, size_t n, std::vector<uint32_t> &words) {
    words.assign((n + 3) / 4 + 1, 0);
    for (size_t i = 0; i < n; ++i) words[i / 4] |= uint32_t(d[i]) << (24 - 8 * (i % 4));
    return uint32_t(n * 8);
}

// The shortest datagram of each kind a PS3 sends (0: not a kind a PS3 ever sends; kind 1 and 6..255 hit a debug
// assertion on a PS3): a kind-0 header needs 62 bits, the others are the kind and one or two 32-bit fields.
inline size_t min_bytes(uint8_t kind) {
    switch (kind) {
    case kData: return 8;
    case kClockRequest: case kPing: case kPong: return 5;
    case kClockAnswer: return 9;
    default: return 0;
    }
}
// A datagram the PC takes (R3): a known kind, at least that kind's length, at most kMaxDatagram.
inline bool acceptable(const uint8_t *d, size_t n) {
    return n >= 1 && n <= kMaxDatagram && min_bytes(d[0]) != 0 && n >= min_bytes(d[0]);
}

inline uint32_t f32_bits(float f) {
    uint32_t u;
    std::memcpy(&u, &f, 4);
    return u;
}
inline float f32_of(uint32_t u) {
    float f;
    std::memcpy(&f, &u, 4);
    return f;
}
inline uint32_t get_be32(const uint8_t *d) {
    return uint32_t(d[0]) << 24 | uint32_t(d[1]) << 16 | uint32_t(d[2]) << 8 | uint32_t(d[3]);
}

// Kinds 2..5 (R1, R6, R7, R9): the kind byte and its 32-bit fields, big-endian (kind 2 {own net clock}, 3 {echo, own
// net clock}, 4 {f32 frame time}, 5 {the ping's f32}). False, and nothing written, for any other kind (kind 0 has its
// own writer below; 1 and 6..255 are never sent) or a wrong field count.
inline bool encode(uint8_t kind, std::initializer_list<uint32_t> fields, std::vector<uint8_t> &out) {
    const size_t want = kind == kClockAnswer ? 2 : 1;
    if (kind < kClockRequest || kind > kPong || fields.size() != want) return false;
    out.assign(1, kind);
    for (uint32_t v : fields)
        for (int s = 24; s >= 0; s -= 8) out.push_back(uint8_t(v >> s));
    return true;
}

// A received datagram of kind 2..5: its fields (b only for kind 3). False for kind 0, unknown kinds and short ones.
struct Small {
    uint8_t kind = 0;
    uint32_t a = 0, b = 0;
};
inline bool decode(const uint8_t *d, size_t n, Small &out) {
    if (!acceptable(d, n) || d[0] == kData) return false;
    out.kind = d[0];
    out.a = get_be32(d + 1);
    out.b = d[0] == kClockAnswer ? get_be32(d + 5) : 0;
    return true;
}

// ---- kind 0: the packet header (F11, F12; R4, R5) -----------------------------------------------------------
struct Header {
    uint32_t has_messages = 0, seq = 0, ack = 0, ack_bits = 0;
};
// Kind 0, has messages 1, sequence 11, ack 10, ack bits 32 (62 bits). The PC form between PCs writes the same bits.
inline void write_header(BitStream &bs, const Header &h) {
    write_bits(bs, 0, 8);
    write_bits(bs, h.has_messages, 1);
    write_bits(bs, h.seq & 0x7ff, 11);
    write_bits(bs, h.ack & 0x3ff, 10);
    write_bits(bs, h.ack_bits, 32);
}
inline bool read_header(BitStream &bs, Header &h) {
    uint32_t kind = 1;
    return read_bits(bs, kind, 8) && kind == kData && read_bits(bs, h.has_messages, 1) && read_bits(bs, h.seq, 11) &&
           read_bits(bs, h.ack, 10) && read_bits(bs, h.ack_bits, 32);
}
// After the message body of every kind-0 packet (ack-only ones too) a PS3 writes its voice block; a peer without voice
// writes the single bit 0 (F14). The PC never sends voice in this block.
inline bool write_no_voice(BitStream &bs) { return write_bits(bs, 0, 1); }

// The link counters of one peer (message layer +0x08 / +0x0c / +0x14 / +0x18): the last sequence we sent, the highest
// sequence received, the received bits (bit k: packet recv_seq - k came with messages), the highest of our sequences
// the peer acknowledged.
struct Counters {
    uint32_t next_seq = 0, recv_seq = 0, recv_bits = 0, acked_seq = 0;
};
enum class Take { Accept, Stale, AckAhead };
struct Taken {
    uint32_t seq = 0, ack = 0;
    bool fresh = false;
};
// F12 steps 3 and 4. The 11-bit sequence extends upward only from the highest received (a lower value is one 2048
// wrap ahead), so a packet more than 31 ahead, an older one and a lost-order one are all Stale; a repeat of the newest
// is taken but not fresh. The 10-bit ack extends upward from the highest acknowledged; above our last sequence the
// packet is ignored (AckAhead). Nothing changes on a refusal.
inline Take accept(const Counters &c, const Header &h, Taken &t) {
    uint32_t seq = (c.recv_seq & ~0x7ffu) | (h.seq & 0x7ff);
    if (seq < c.recv_seq) seq += 0x800;
    if (seq - c.recv_seq > 31) return Take::Stale;
    uint32_t ack = (c.acked_seq & ~0x3ffu) | (h.ack & 0x3ff);
    if (ack < c.acked_seq) ack += 0x400;
    if (ack > c.next_seq) return Take::AckAhead;
    t = Taken{seq, ack, seq > c.recv_seq};
    return Take::Accept;
}
// F12 steps 6 and 8: a fresh packet shifts the received bits by how far it moved on (32 or more: all old bits gone)
// and adds its own has-messages bit; then the highest received and acknowledged take the packet's values.
inline void take(Counters &c, const Taken &t, uint32_t has_messages) {
    if (t.fresh) {
        const uint32_t d = t.seq - c.recv_seq;
        c.recv_bits = (d >= 32 ? 0 : c.recv_bits << d) | (has_messages & 1);
    }
    c.recv_seq = t.seq;
    c.acked_seq = t.ack;
}
// F12 step 7: one of our packets up to the new ack arrived when its ack bit is set (bit 0 = the ack itself); a packet
// 32 or more behind the ack counts as lost.
inline bool delivered(uint32_t ack, uint32_t ack_bits, uint32_t seq) {
    const uint32_t k = ack - seq;
    return k < 32 && (ack_bits >> k & 1);
}
// R15: the biggest kind-0 datagram the PC builds (gamenet.cpp: the pack's limit plus room for its last message, plus
// the voice bit) stays within what a PS3 takes.
constexpr uint32_t kPcMaxDataBits = 1200 * 8 + 1024 + 1;
static_assert(bytes_for(kPcMaxDataBits) <= kMaxDatagram, "a PC data packet fits a PS3's receive buffer");

// ---- kinds 2 / 3: the net clock (F7, F8; R7, R8) ------------------------------------------------------------
// A client asks its host for the host's net clock (300 ticks per second) until 8 answers came, one request every
// 0.02 + 0.1 x random[0, 1) s; the 4 answers with the shortest half round trip set its net clock.
class ClockSync {
public:
    static constexpr int kSamples = 8, kBest = 4;
    bool done() const { return count_ >= kSamples; }
    int count() const { return count_; }
    // Again from no samples (F7: at start, on a new host or link, when a client enters the match setup).
    void restart() {
        count_ = 0;
        next_ = 0;
        asked_ = false;
    }
    // A request goes out now: link time past the next request time and fewer than 8 samples. `rnd` in [0, 1).
    bool request_due(double now, double rnd) {
        if (done() || !(now > next_)) return false;
        next_ = now + 0.02 + 0.1 * rnd;
        return true;
    }
    // The net clock value a request carried (the caller tells each one it sends). Once told, an answer must echo a value
    // between the first and the last request of this round: anything else is no echo of ours (a bogus sample).
    void sent(int32_t value) {
        if (!asked_) first_ = value;
        last_ = value;
        asked_ = true;
    }
    bool echo_ours(int32_t echo) const {
        return !asked_ || (int32_t(uint32_t(echo) - uint32_t(first_)) >= 0 && int32_t(uint32_t(last_) - uint32_t(echo)) >= 0);
    }
    // One clock answer: `now` our net clock, `echo` the request's field it carries back, `remote` the answerer's net
    // clock. half = (now - echo) / 2 truncated toward zero; a half <= 0, or an echo that is not one of our requests, is
    // no sample. With the 8th sample: the 4 with the smallest half, their mean offset (half + remote - now) truncated
    // toward zero, and true with `clock` = now + that mean (the new net clock). Answers after the 8th are ignored. The
    // step itself is not bounded: a first sync can move the clock far.
    bool answer(int32_t now, int32_t echo, int32_t remote, int32_t &clock) {
        if (done() || !echo_ours(echo)) return false;
        const int32_t half = int32_t(uint32_t(now) - uint32_t(echo)) / 2;
        if (half <= 0) return false;
        samples_[count_] = Sample{half, int32_t(uint32_t(half) + uint32_t(remote) - uint32_t(now))};
        if (++count_ < kSamples) return false;
        std::stable_sort(samples_, samples_ + kSamples, [](const Sample &x, const Sample &y) { return x.half < y.half; });
        int64_t sum = 0;
        for (int i = 0; i < kBest; ++i) sum += samples_[i].offset;
        clock = int32_t(uint32_t(now) + uint32_t(int32_t(sum / kBest)));
        return true;
    }

private:
    struct Sample {
        int32_t half, offset;
    };
    Sample samples_[kSamples]{};
    int count_ = 0;
    double next_ = 0;
    bool asked_ = false;
    int32_t first_ = 0, last_ = 0;
};

// ---- kinds 4 / 5 and the link timers (F9, F10, F18; R9, R10, R13, R16) --------------------------------------
// Every link timer runs on a clock the net clock sync never moves (a PS3: its frame counter / 300; the PC: gamenet's
// link clock).
constexpr double kPingSeconds = 10.0;
// A ping to each peer when its time came (the first on the first frame its record can send), then 10 s later.
inline bool ping_due(double &next_ping, double now) {
    if (now < next_ping) return false;
    next_ping = now + kPingSeconds;
    return true;
}
// The pong's value: (now - the echoed ping time) x 500 in single precision, truncated: half the round trip in ms. The
// echo comes from the wire: a result that is not a number, negative or 1e6 ms and more is no sample (-1).
inline int32_t latency_ms(double now, uint32_t echo_bits) {
    const float ms = (float(now) - f32_of(echo_bits)) * 500.0f;
    if (!(ms >= 0.0f && ms < 1e6f)) return -1;
    return int32_t(ms);
}

// The silence rule of matchmaking (F18): a direct peer that sent no kind-0 packet for more than 20 s (since its last
// one or since its record was made) is relayed through the host from then on (a client) or kicked (the host). Never
// outside matchmaking (custom games and parties keep the record until the link dies).
constexpr double kSilenceSeconds = 20.0;
enum class Silence { None, Relay, Kick };
inline Silence silence(bool matchmaking, bool host, bool relayed, double last_data, double now) {
    if (!matchmaking || relayed || !(now - last_data > kSilenceSeconds)) return Silence::None;
    return host ? Silence::Kick : Silence::Relay;
}

}  // namespace u2mp::ps3_link
