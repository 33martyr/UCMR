// u2mp PS3 link: datagrams of a PS3 peer (U2 1.10 on RPCS3), which carry the game's bit stream itself instead of the
// PC transport (net.h). Spec: u2mp/docs/spec/crossplay-ps3.md L1, u2mp/docs/TRANSPORT-INTERFACE.md section 2.
//
// The stream is written MSB first into 32-bit words and a PS3 stores its words big-endian, so the first byte of
// the datagram is the packet kind: 0 data, 2 clock request {u32 t}, 3 clock answer {u32 t, u32 net clock},
// 4 ping {f32 now}, 5 pong {f32 echo}. Game-free and header-only, so tests/test_u2mp_peer_rules.cpp checks it.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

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

}  // namespace u2mp::ps3_link
