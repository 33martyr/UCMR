// The sealed frame of The Last of Us's small online services (sign-in, reports, leaderboards), the same on PS3 and PS4: a
// four-byte header, a 16-byte check value and the enciphered body. Uncharted 3's services use the same frame; its helper
// has the same rules (u3mp/helper-source/u3x_private.cpp, G16), described in our research notes. Game-free, header-only,
// and usable without a C++ library: the PS3 network layer (u3mp/ps3pkg-source/ppu) has none.
#pragma once
#include <stddef.h>
#include <stdint.h>
#if __STDC_HOSTED__
#include <optional>
#include <string>
#include <string_view>
#endif

namespace tlou {

class NetFrame {
public:
    static constexpr size_t kHeader = 4, kCheck = 16, kFront = kHeader + kCheck, kLongest = kFront + 0xffff + 0xff + 3;
    static constexpr uint8_t kMark = 0x33;

    // Length of the whole frame that starts with these four bytes; 0: not a frame.
    static size_t length(const uint8_t *header) {
        return header[0] == kMark ? kFront + ((data_length(header) + header[1] + 3u) & ~size_t{3}) : 0;
    }
    static size_t sealed_length(size_t size) { return kFront + ((size + 3) & ~size_t{3}); }
    // Writes the frame for `size` bytes (at most 0xffff) into `frame`, which holds sealed_length(size) bytes.
    static void seal(uint8_t *frame, const uint8_t *data, size_t size, uint32_t counter, const uint8_t *key) {
        const size_t pad = -size & 3, whole = size + pad;
        uint8_t *const body = frame + kFront;
        for (size_t i = 0; i < whole; ++i) body[i] = i < size ? data[i] : 0;
        frame[0] = kMark;
        frame[1] = static_cast<uint8_t>(pad);
        frame[2] = static_cast<uint8_t>(size >> 8);
        frame[3] = static_cast<uint8_t>(size);
        State cipher(key, counter), sum(key, counter);
        for (size_t at = 0; at < whole; at += 4) {
            const uint32_t plain = get(body + at);
            sum.take(plain);
            put(body + at, cipher.take(plain));
        }
        sum.check(frame + kHeader);
    }
    // Reads a whole frame of `size` bytes (from length()) into `out`, which holds size - kFront bytes. The number of data
    // bytes, or -1 when its check value does not fit.
    static int64_t open(const uint8_t *frame, size_t size, uint32_t counter, const uint8_t *key, uint8_t *out) {
        State cipher(key, counter), sum(key, counter);
        for (size_t at = 0; at + kFront < size; at += 4) {
            const uint32_t plain = cipher.give(get(frame + kFront + at));
            sum.take(plain);
            put(out + at, plain);
        }
        uint8_t check[kCheck], different = 0;
        sum.check(check);
        for (size_t i = 0; i < kCheck; ++i) different |= check[i] ^ frame[kHeader + i];
        return different ? -1 : static_cast<int64_t>(data_length(frame));
    }

#if __STDC_HOSTED__
    static std::string seal(std::string_view data, uint32_t counter, const uint8_t *key) {
        std::string frame(sealed_length(data.size()), '\0');
        seal(reinterpret_cast<uint8_t *>(frame.data()), reinterpret_cast<const uint8_t *>(data.data()), data.size(), counter, key);
        return frame;
    }
    static std::optional<std::string> open(std::string_view frame, uint32_t counter, const uint8_t *key) {
        std::string body(frame.size() - kFront, '\0');
        const int64_t size = open(reinterpret_cast<const uint8_t *>(frame.data()), frame.size(), counter, key, reinterpret_cast<uint8_t *>(body.data()));
        if (size < 0) return std::nullopt;
        body.resize(static_cast<size_t>(size));
        return body;
    }
#endif

private:
    static size_t data_length(const uint8_t *header) { return static_cast<size_t>(header[2]) << 8 | header[3]; }
    static uint32_t get(const uint8_t *at) { return at[0] | uint32_t{at[1]} << 8 | uint32_t{at[2]} << 16 | uint32_t{at[3]} << 24; }
    static void put(uint8_t *at, uint32_t value) {
        for (int i = 0; i < 4; ++i) at[i] = static_cast<uint8_t>(value >> 8 * i);
    }

    // A stream cipher over 32-bit words; every cipher word goes back into the state.
    struct State {
        uint32_t w[4];
        State(const uint8_t *key, uint32_t counter) {
            for (int i = 0; i < 4; ++i) w[i] = get(key + 4 * i);
            take(counter);
            const uint32_t first[4] = {w[0], w[1], w[2], w[3]};
            for (const uint32_t word : first) take(word);
        }
        uint32_t take(uint32_t plain) { step(); return w[3] ^= plain; }
        uint32_t give(uint32_t cipher) {
            step();
            const uint32_t plain = w[3] ^ cipher;
            w[3] = cipher;
            return plain;
        }
        static uint32_t turn(uint32_t x, int n) { return x << n | x >> (32 - n); }
        void step() {
            w[3] ^= 0x5b3aa654u; /* the protocol's two constants */
            w[2] = turn(w[2] + w[0] + w[3], 7);
            w[1] = turn(w[1] + w[3] + w[2], 11);
            w[2] ^= 0x75970a4du;
            w[0] = turn(w[0] + w[2] + w[1], 17);
            w[3] += (w[0] & w[1]) | (w[2] & ~w[1]);
            w[0] = ~w[0];
            w[1] = ~w[1];
        }
        void check(uint8_t *out) const {
            const uint32_t all = w[0] ^ w[1] ^ w[2] ^ w[3];
            for (int i = 0; i < 4; ++i) put(out + 4 * i, all ^ w[i]);
        }
    };
};

}  // namespace tlou
