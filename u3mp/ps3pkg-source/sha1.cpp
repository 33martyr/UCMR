// sha1.cpp - SHA-1 as FIPS 180-4 describes it: 512-bit blocks, 80 rounds, big-endian words.
#include "sha1.h"

#include <cstring>

namespace ps3pkg {

namespace {
uint32_t rol(uint32_t v, int n) { return v << n | v >> (32 - n); }
}  // namespace

Sha1::Sha1() : h_{0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u} {}

void Sha1::block(const uint8_t *p) {
    uint32_t w[80];
    for (int i = 0; i < 16; ++i) w[i] = (uint32_t)p[i * 4] << 24 | (uint32_t)p[i * 4 + 1] << 16 | (uint32_t)p[i * 4 + 2] << 8 | p[i * 4 + 3];
    for (int i = 16; i < 80; ++i) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    uint32_t a = h_[0], b = h_[1], c = h_[2], d = h_[3], e = h_[4];
    for (int i = 0; i < 80; ++i) {
        uint32_t f, k;
        if (i < 20) f = (b & c) | (~b & d), k = 0x5A827999u;
        else if (i < 40) f = b ^ c ^ d, k = 0x6ED9EBA1u;
        else if (i < 60) f = (b & c) | (b & d) | (c & d), k = 0x8F1BBCDCu;
        else f = b ^ c ^ d, k = 0xCA62C1D6u;
        const uint32_t t = rol(a, 5) + f + e + k + w[i];
        e = d, d = c, c = rol(b, 30), b = a, a = t;
    }
    h_[0] += a, h_[1] += b, h_[2] += c, h_[3] += d, h_[4] += e;
}

void Sha1::update(const uint8_t *data, size_t size) {
    total_ += size;
    while (size) {
        if (used_ == 0 && size >= 64) {
            block(data);
            data += 64, size -= 64;
            continue;
        }
        const size_t n = size < 64 - used_ ? size : 64 - used_;
        std::memcpy(buf_ + used_, data, n);
        used_ += n, data += n, size -= n;
        if (used_ == 64) block(buf_), used_ = 0;
    }
}

std::array<uint8_t, 20> Sha1::finish() {
    const uint64_t bits = total_ * 8;
    const uint8_t one = 0x80, zero = 0;
    update(&one, 1);
    while (used_ != 56) update(&zero, 1);
    uint8_t len[8];
    for (int i = 0; i < 8; ++i) len[i] = (uint8_t)(bits >> (56 - 8 * i));
    update(len, 8);
    std::array<uint8_t, 20> out;
    for (int i = 0; i < 5; ++i)
        for (int j = 0; j < 4; ++j) out[i * 4 + j] = (uint8_t)(h_[i] >> (24 - 8 * j));
    return out;
}

std::array<uint8_t, 20> sha1(const uint8_t *data, size_t size) {
    Sha1 s;
    s.update(data, size);
    return s.finish();
}

}  // namespace ps3pkg
