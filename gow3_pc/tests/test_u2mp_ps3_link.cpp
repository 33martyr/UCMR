// u2mp PS3 game link rules (gow3_pc/src/u2mp/ps3_link.h; its vectors V1..V6,
// u2mp/docs/spec/crossplay-ps3.md section 9). Build: ninja -C gow3_pc/out/gpu u2mp-ps3-link-test. No game needed.
#include "../src/u2mp/gamenet_rules.h"
#include "../src/u2mp/ps3_link.h"

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace pl = u2mp::ps3_link;
namespace rules = u2mp::gamenet_rules;
using u2mp::BitStream;
using Bytes = std::vector<uint8_t>;

static int failures = 0;

static void check(bool ok, const char *what) {
    if (!ok) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

struct Field {
    uint32_t value;
    unsigned bits;
};

// A stream of fields, as words (MSB-first u32 values) and as the PS3 datagram.
struct Stream {
    std::vector<uint32_t> words = std::vector<uint32_t>(64, 0);
    BitStream bs{nullptr, 0, 64 * 32, 0};
    Stream() { bs.data = words.data(); }
    Stream &put(std::initializer_list<Field> fields) {
        for (const Field &f : fields) u2mp::write_bits(bs, f.value, f.bits);
        return *this;
    }
    Bytes bytes() const {
        Bytes out;
        pl::to_bytes(words.data(), bs.bits, out);
        return out;
    }
};

static std::string hex(const Bytes &b) { return pl::hex(b.data(), b.size(), 64); }

// Reads `fields`' widths back from a datagram and compares the values.
static bool reads_back(const Bytes &b, std::initializer_list<Field> fields) {
    std::vector<uint32_t> words;
    BitStream bs{nullptr, 0, pl::to_words(b.data(), b.size(), words), 0};
    bs.data = words.data();
    for (const Field &f : fields) {
        uint32_t v = 0;
        if (!u2mp::read_bits(bs, v, f.bits) || v != f.value) return false;
    }
    return true;
}

int main() {
    // ---- R1, R6, R7, R9: kinds 2..5 ----
    {
        Bytes b;
        check(pl::encode(pl::kPing, {pl::f32_bits(12.5f)}, b) && hex(b) == "04 41 48 00 00", "V1 ping");
        Bytes pong;
        pl::Small s;
        check(pl::decode(b.data(), b.size(), s) && s.kind == pl::kPing && s.a == 0x41480000u, "V1 decodes");
        check(pl::encode(pl::kPong, {s.a}, pong) && hex(pong) == "05 41 48 00 00", "V1b: the pong of V1");
        check(pl::encode(pl::kClockRequest, {1000}, b) && hex(b) == "02 00 00 03 e8", "V2a clock request");
        // R7: a request 02 00 00 03 e8 and our clock 54321 -> V2b
        check(pl::decode(b.data(), b.size(), s) && s.kind == pl::kClockRequest && s.a == 1000, "V2a decodes");
        Bytes answer;
        check(pl::encode(pl::kClockAnswer, {s.a, 54321}, answer) && hex(answer) == "03 00 00 03 e8 00 00 d4 31",
              "V2b clock answer");
        check(pl::decode(answer.data(), answer.size(), s) && s.a == 1000 && s.b == 54321, "V2b decodes");
        // the same bytes as the bit stream form
        check(Stream().put({{3, 8}, {1000, 32}, {54321, 32}}).bytes() == answer, "V2b = its bit stream");
        // R6: never kind 0 here, never 1 or above 5, never a wrong field count
        for (int k : {0, 1, 6, 7, 255}) check(!pl::encode(uint8_t(k), {1}, b), "the encoder rejects other kinds");
        check(!pl::encode(pl::kClockAnswer, {1}, b) && !pl::encode(pl::kPing, {1, 2}, b), "wrong field counts rejected");
    }

    // ---- R3: lengths ----
    {
        const uint8_t seven[7] = {0, 0x80, 0x10, 0, 0, 0, 0};
        check(!pl::acceptable(seven, 7), "a 7-byte kind 0 is dropped");
        const uint8_t eight[8] = {0, 0x01, 0xe0, 0x1d, 0xff, 0xff, 0xff, 0xfc};
        check(pl::acceptable(eight, 8), "an 8-byte kind 0 is taken");
        const uint8_t ping4[4] = {4, 0x41, 0x48, 0}, ping5[5] = {4, 0x41, 0x48, 0, 0};
        check(!pl::acceptable(ping4, 4) && pl::acceptable(ping5, 5), "kind 4 needs 5 bytes");
        const uint8_t answer8[8] = {3, 0, 0, 3, 0xe8, 0, 0, 0xd4};
        check(!pl::acceptable(answer8, 8), "kind 3 needs 9 bytes");
        const uint8_t one[1] = {1}, six[5] = {6, 0, 0, 0, 0};
        check(!pl::acceptable(one, 1) && !pl::acceptable(six, 5), "kinds 1 and 6 are dropped");
        check(!pl::acceptable(eight, 0), "an empty datagram is dropped");
        Bytes big(pl::kMaxDatagram + 1, 0);
        check(!pl::acceptable(big.data(), big.size()) && pl::acceptable(big.data(), pl::kMaxDatagram), "8191 bytes at most");
        // zeroed words with a spare one; max bits = 8 per byte
        std::vector<uint32_t> w;
        const uint8_t odd[5] = {0x04, 0x41, 0x48, 0x00, 0x01};
        check(pl::to_words(odd, 5, w) == 40 && w.size() == 3 && w[0] == 0x04414800u && w[1] == 0x01000000u && w[2] == 0,
              "big-endian load with a spare word");
    }

    // ---- R2, R4: kind 0 ----
    {
        // V3: the first packet after a reset, nothing queued: header, the pack's two end bits, the voice bit 0
        Stream v3;
        pl::write_header(v3.bs, {1, 1, 0, 0});
        v3.put({{0, 1}, {0, 1}});
        pl::write_no_voice(v3.bs);
        check(v3.bs.bits == 65 && hex(v3.bytes()) == "00 80 10 00 00 00 00 00 00", "V3: 65 bits, 9 bytes");
        check(v3.words[0] == 0x00801000u && v3.words[1] == 0 && v3.words[2] == 0, "V3 words");
        check(v3.bytes() != Bytes({0x10, 0x80, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}) && v3.bytes().size() == 9,
              "V3 is not the old little-endian whole-word form");
        // V4: ack-only (window full): header with has messages 0, then the voice bit 0
        Stream v4;
        pl::write_header(v4.bs, {0, 30, 7, 0x7fffffffu});
        pl::write_no_voice(v4.bs);
        check(v4.bs.bits == 63 && hex(v4.bytes()) == "00 01 e0 1d ff ff ff fc", "V4: 63 bits, 8 bytes");
        check(v4.words[0] == 0x0001e01du && v4.words[1] == 0xfffffffcu, "V4 words");
        // V5: one reliable message of type 60
        const std::initializer_list<Field> v5_fields = {Field{0, 8}, {1, 1}, {2, 11}, {1, 10}, {1, 32}, {0, 1}, {1, 1}, {1, 1}, {0, 7}, {60, 8},
                                {0, 1}, {0, 1}, {0, 1}};
        Stream v5;
        v5.put(v5_fields);
        check(v5.bs.bits == 83 && hex(v5.bytes()) == "00 80 20 04 00 00 00 05 80 3c 00", "V5: 83 bits, 11 bytes");
        check(v5.words[0] == 0x00802004u && v5.words[1] == 0x00000005u && v5.words[2] == 0x803c0000u, "V5 words");
        check(reads_back(v5.bytes(), v5_fields), "V5 round trip");
        // V6: one unreliable message of type 65 with a relay list (net ids 3 and 5)
        const std::initializer_list<Field> v6_fields = {Field{0, 8}, {1, 1}, {0x7ff, 11}, {0x3ff, 10}, {0x80000001u, 32}, {1, 1}, {65, 8}, {1, 1},
                                {1, 1}, {2, 4}, {3, 16}, {5, 16}, {0, 1}, {0, 1}, {0, 1}};
        Stream v6;
        v6.put(v6_fields);
        check(v6.bs.bits == 112 && hex(v6.bytes()) == "00 ff ff fe 00 00 00 06 83 90 00 18 00 28", "V6: 112 bits, 14 bytes");
        check(v6.words[0] == 0x00fffffeu && v6.words[1] == 0x00000006u && v6.words[2] == 0x83900018u &&
                  v6.words[3] == 0x00280000u,
              "V6 words");
        check(reads_back(v6.bytes(), v6_fields), "V6 round trip");
        check(reads_back(v3.bytes(), {{0, 8}, {1, 1}, {1, 11}, {0, 10}, {0, 32}, {0, 1}, {0, 1}, {0, 1}}), "V3 round trip");
        check(reads_back(v4.bytes(), {{0, 8}, {0, 1}, {30, 11}, {7, 10}, {0x7fffffff, 32}, {0, 1}}), "V4 round trip");
        // padding after the last bit is 0 even when the buffer held ones
        Stream dirty;
        for (uint32_t &w : dirty.words) w = 0xffffffffu;
        dirty.put({{1, 1}});
        check(hex(dirty.bytes()) == "80", "padding bits are 0");
        // R3: decode V5's header
        const Bytes b5 = v5.bytes();
        std::vector<uint32_t> w;
        BitStream bs{nullptr, 0, pl::to_words(b5.data(), b5.size(), w), 0};
        bs.data = w.data();
        pl::Header h;
        check(pl::read_header(bs, h) && h.has_messages == 1 && h.seq == 2 && h.ack == 1 && h.ack_bits == 1 && bs.bits == 62,
              "V5 header decodes");
        // R5: the reader stops at the reliable end bit; whatever follows (the voice block) is not read
        Bytes voice_on = b5;
        voice_on[10] |= 0x20;   // bit 82: the voice-present bit
        check(reads_back(voice_on, {{0, 8}, {1, 1}, {2, 11}, {1, 10}, {1, 32}, {0, 1}, {1, 1}, {1, 1}, {0, 7}, {60, 8}, {0, 1}, {0, 1}}),
              "bits after the reliable end bit do not change what is read");
        // PC <-> PC: write_header writes the very bits the old inline writes did
        Stream old_form, new_form;
        old_form.put({{0, 8}, {1, 1}, {0x5a3 & 0x7ff, 11}, {0x2c1 & 0x3ff, 10}, {0xdeadbeefu, 32}});
        pl::write_header(new_form.bs, {1, 0x15a3, 0x12c1, 0xdeadbeefu});
        check(old_form.words == new_form.words && old_form.bs.bits == new_form.bs.bits, "PC header bits unchanged");
        // R15
        check(pl::bytes_for(pl::kPcMaxDataBits) <= pl::kMaxDatagram && pl::bytes_for(pl::kPcMaxDataBits) <= 1400,
              "the largest PC data packet fits 8191 (and the 1400 cap)");
    }

    // ---- R5: receive rules ----
    {
        pl::Counters c;
        pl::Taken t;
        c.recv_seq = 2040;
        c.acked_seq = 0;
        c.next_seq = 5;
        check(pl::accept(c, {1, 3, 0, 0}, t) == pl::Take::Accept && t.seq == 2051 && t.fresh, "(2040, 3) -> 2051");
        c.recv_seq = 10;
        check(pl::accept(c, {1, 9, 0, 0}, t) == pl::Take::Stale, "(10, 9) -> dropped (older)");
        check(pl::accept(c, {1, 10 + 32, 0, 0}, t) == pl::Take::Stale, "more than 31 ahead -> dropped");
        check(pl::accept(c, {1, 10 + 31, 0, 0}, t) == pl::Take::Accept && t.seq == 41, "31 ahead -> taken");
        check(pl::accept(c, {1, 10, 0, 0}, t) == pl::Take::Accept && !t.fresh, "a repeat of the newest is taken, not fresh");
        // ack: upward from the highest acknowledged, above our last sequence -> ignored, nothing resolved
        c.acked_seq = 1020;
        c.next_seq = 1030;
        check(pl::accept(c, {1, 11, 1030 & 0x3ff, 0}, t) == pl::Take::Accept && t.ack == 1030, "ack 1030 wraps upward");
        const pl::Counters before = c;
        check(pl::accept(c, {1, 11, 1031 & 0x3ff, 0}, t) == pl::Take::AckAhead, "ack above next -> dropped");
        check(c.recv_seq == before.recv_seq && c.acked_seq == before.acked_seq && c.recv_bits == before.recv_bits,
              "a dropped packet changes nothing");
        // fresh-bit rule
        pl::Counters k;
        k.recv_seq = 4;
        k.recv_bits = 0b1011;
        k.next_seq = 3;
        check(pl::accept(k, {0, 6, 2, 0}, t) == pl::Take::Accept, "fresh ack-only taken");
        pl::take(k, t, 0);
        check(k.recv_seq == 6 && k.recv_bits == 0b101100 && k.acked_seq == 2, "bits shift by 2, has-messages 0 added");
        check(pl::accept(k, {1, 6, 2, 0}, t) == pl::Take::Accept && !t.fresh, "repeat");
        pl::take(k, t, 1);
        check(k.recv_bits == 0b101100, "a repeat leaves the bits");
        check(pl::accept(k, {1, 6 + 31, 3, 0}, t) == pl::Take::Accept, "31 ahead");
        pl::take(k, t, 1);
        check(k.recv_bits == ((0b101100u << 31) | 1), "shift 31");
        pl::Counters far;
        far.recv_bits = 0xffffffffu;
        far.recv_seq = 0;
        check(pl::accept(far, {1, 31, 0, 0}, t) == pl::Take::Accept, "far");
        pl::take(far, t, 1);
        check(far.recv_bits == 0x80000001u, "shift by 31 keeps only the old bit 0 (now bit 31) and the new one");
        // delivered / lost
        check(pl::delivered(10, 0b101, 10) && !pl::delivered(10, 0b101, 9) && pl::delivered(10, 0b101, 8), "ack bits");
        check(!pl::delivered(40, 0xffffffffu, 8), "32 or more behind the ack is lost");
    }

    // ---- R8: clock sampling ----
    {
        pl::ClockSync cs;
        const int32_t now = 10000;
        const int32_t halves[8] = {5, 3, 8, 1, 7, 2, 6, 4};
        const int32_t offsets[8] = {50, 30, 80, -11, 70, 20, 60, 40};
        int32_t clock = 0;
        bool stepped = false;
        // a half-0 and a negative sample are not counted
        check(!cs.answer(now, now, now + 5, clock) && cs.count() == 0, "half 0 is no sample");
        check(!cs.answer(now, now + 7, now + 5, clock) && cs.count() == 0, "a negative half is no sample");
        for (int i = 0; i < 8; ++i)
            stepped = cs.answer(now, now - 2 * halves[i], now + offsets[i] - halves[i], clock);
        // best 4 by half: 1, 2, 3, 4 -> offsets -11, 20, 30, 40: sum 79, mean 19 (truncated)
        check(stepped && clock == now + 19 && cs.done(), "8 samples: clock = now + mean of the best 4");
        check(!cs.answer(now, now - 2, now, clock), "answers after the 8th are ignored");
        pl::ClockSync neg;
        const int32_t nhalves[8] = {1, 1, 1, 1, 9, 9, 9, 9};
        const int32_t noffsets[8] = {-1, -1, -1, -2, 100, 100, 100, 100};
        for (int i = 0; i < 8; ++i) stepped = neg.answer(now, now - 2 * nhalves[i] - 1, now + noffsets[i] - nhalves[i], clock);
        check(stepped && clock == now - 1, "the mean truncates toward zero (-5 / 4 = -1); an odd round trip halves down");
        // requests: one every 0.02 + 0.1 x rnd s after the previous, none at time 0, none once done
        pl::ClockSync r;
        check(!r.request_due(0.0, 0.5), "no request at exactly the next time");
        check(r.request_due(0.001, 0.5) && !r.request_due(0.070, 0.5) && r.request_due(0.072, 0.0), "0.02 + 0.1 x rnd");
        check(!cs.request_due(100.0, 0.0), "no requests after 8 samples");
        cs.restart();
        check(cs.count() == 0 && cs.request_due(100.0, 0.0), "restart samples again");
        // Only echoes of our own requests count (between the first and the last value sent this round); a legitimately
        // large step is not bounded.
        pl::ClockSync e;
        e.sent(5000);
        e.sent(5010);
        check(!e.echo_ours(4999) && !e.echo_ours(5011) && e.echo_ours(5000) && e.echo_ours(5005) && e.echo_ours(5010),
              "echo window: first .. last request");
        check(!e.answer(5100, 4000, 9000, clock) && e.count() == 0, "an echo before our first request is no sample");
        check(!e.answer(5100, 6000, 9000, clock) && e.count() == 0, "an echo after our last request is no sample");
        bool big = false;
        for (int i = 0; i < 8; ++i) {
            e.sent(5010 + i);
            big = e.answer(5020 + i, 5010 + i, 5010 + i + 5 + 3000000, clock);
        }
        check(big && clock == 5027 + 3000000, "a large first step (10000 s) is taken as it is");
        pl::ClockSync w;   // the window across the 32-bit wrap
        w.sent(int32_t(0x7ffffff0));
        w.sent(int32_t(0x80000010u));
        check(w.echo_ours(int32_t(0x80000000u)) && !w.echo_ours(int32_t(0x80000011u)), "echo window across the wrap");
        w.restart();
        check(w.echo_ours(12345), "restart: no window until a request is sent");
    }

    // ---- R9: latency ----
    {
        check(pl::latency_ms(12.6, pl::f32_bits(12.5f)) == 50, "a 0.1 s round trip is 50");
        check(pl::latency_ms(12.5, pl::f32_bits(12.6f)) == -1, "an echo from the future is no sample");
        check(pl::latency_ms(1.0, pl::f32_bits(std::nanf(""))) == -1, "a NaN echo is no sample");
        check(pl::latency_ms(1.0, pl::f32_bits(-INFINITY)) == -1, "an infinite echo is no sample");
        check(pl::latency_ms(3000.0, pl::f32_bits(0.0f)) == -1, "1e6 ms and more is no sample");
        check(pl::latency_ms(1999.0, pl::f32_bits(0.0f)) == 999500, "a large but finite value stays");
    }

    // ---- R10: cadence of an idle record and its pings on a fake clock ----
    {
        rules::Cadence c;
        double next_ping = 0;
        std::vector<double> data, pings;
        for (int f = 0; f <= 64 * 25; ++f) {   // 25 s in frames of 1/64 s
            const double t = f / 64.0;
            if (pl::ping_due(next_ping, t)) pings.push_back(t);
            if (rules::tick(c, t) && rules::send(c, t, false)) data.push_back(t);
        }
        bool ok = data.size() == 13 && data[0] == 0;
        for (size_t i = 0; ok && i < data.size(); ++i) ok = data[i] >= 2.0 * double(i) && data[i] < 2.0 * double(i) + 0.07;
        check(ok, "idle: a data packet at 0, 2, 4, ... s");
        check(pings == std::vector<double>({0, 10, 20}), "pings at 0, 10, 20 s");
    }

    // ---- R13: the silence rule ----
    {
        using pl::Silence;
        check(pl::silence(true, false, false, 100.0, 120.0) == Silence::None, "20.0 s: no change");
        check(pl::silence(true, false, false, 100.0, 120.1) == Silence::Relay, "20.1 s: a client relays");
        check(pl::silence(true, true, false, 100.0, 120.1) == Silence::Kick, "20.1 s: the host kicks");
        check(pl::silence(false, false, false, 100.0, 500.0) == Silence::None, "never in custom games or parties");
        check(pl::silence(true, false, true, 100.0, 500.0) == Silence::None, "once relayed, nothing more");
    }

    // ---- R16: the link timers do not move with the net clock ----
    {
        rules::Cadence c;
        pl::ClockSync cs;
        int32_t clock = 0;
        // a sync that steps the net clock back by 300 ticks
        for (int i = 0; i < 8; ++i) cs.answer(54321, 54321 - 2, 54321 - 301, clock);
        check(clock == 54321 - 300, "the sync steps the net clock by -300");
        check(rules::tick(c, 1.0), "tick at link time 1.0");
        check(!rules::tick(c, 1.049) && rules::tick(c, 1.05), "the next tick still comes 0.05 s later on the link clock");
    }

    if (failures) {
        std::printf("u2mp ps3 link: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("u2mp ps3 link: all tests passed\n");
    return 0;
}
