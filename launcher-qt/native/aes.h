// aes.h - AES (FIPS-197) with 128- and 256-bit keys, one block at a time, and CBC decryption: the PS3 packages and
// EBOOTs (ps3.cpp) and the encrypted sectors of a PS3 disc image (launcher-qt/src/ps3iso.cpp).
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace aes {

inline uint8_t times2(uint8_t a) { return uint8_t((a << 1) ^ ((a & 0x80) ? 0x1b : 0)); }
inline uint8_t gf_mul(uint8_t a, uint8_t b) {
    uint8_t r = 0;
    for (; b; b >>= 1, a = times2(a))
        if (b & 1) r ^= a;
    return r;
}

// the substitution box and its inverse, made from their definition (the inverse in GF(2^8), then the affine map)
struct Boxes {
    uint8_t s[256], inv[256];
    uint32_t unmix[4][256];   // what a byte at row 0..3 of a column adds to the column when its mix is undone
    Boxes() {
        for (int x = 0; x < 256; ++x) {
            uint8_t y = 0;   // x's inverse (0 for 0)
            for (int c = 1; c < 256 && x; ++c)
                if (gf_mul(uint8_t(x), uint8_t(c)) == 1) { y = uint8_t(c); break; }
            uint8_t v = 0x63;
            for (int k = 0; k < 5; ++k) v ^= uint8_t((y << k) | (y >> (8 - k)));
            s[x] = v;
        }
        for (int x = 0; x < 256; ++x) inv[s[x]] = uint8_t(x);
        const uint8_t factor[4] = {14, 11, 13, 9};
        for (int row = 0; row < 4; ++row)
            for (int x = 0; x < 256; ++x) {
                uint8_t add[4];
                for (int i = 0; i < 4; ++i) add[i] = gf_mul(uint8_t(x), factor[(row - i) & 3]);
                std::memcpy(&unmix[row][x], add, 4);
            }
    }
};
inline const Boxes &boxes() {
    static const Boxes b;
    return b;
}

class Aes {
public:
    Aes(const uint8_t *key, int bits) {
        const Boxes &b = boxes();
        const int nk = bits / 32;
        rounds_ = nk + 6;
        const int words = 4 * (rounds_ + 1);
        std::memcpy(w_, key, size_t(nk) * 4);
        uint8_t rcon = 1;
        for (int i = nk; i < words; ++i) {
            uint8_t t[4];
            std::memcpy(t, w_ + (i - 1) * 4, 4);
            if (i % nk == 0) {
                const uint8_t first = t[0];
                t[0] = uint8_t(b.s[t[1]] ^ rcon);
                t[1] = b.s[t[2]];
                t[2] = b.s[t[3]];
                t[3] = b.s[first];
                rcon = times2(rcon);
            } else if (nk > 6 && i % nk == 4) {
                for (uint8_t &v : t) v = b.s[v];
            }
            for (int k = 0; k < 4; ++k) w_[i * 4 + k] = uint8_t(w_[(i - nk) * 4 + k] ^ t[k]);
        }
    }

    void encrypt(const uint8_t *in, uint8_t *out) const {
        const Boxes &b = boxes();
        uint8_t s[16];
        add_key(in, s, 0);
        for (int r = 1; r <= rounds_; ++r) {
            uint8_t t[16];
            for (int c = 0; c < 4; ++c)        // substitute and shift row i left by i
                for (int i = 0; i < 4; ++i) t[c * 4 + i] = b.s[s[((c + i) & 3) * 4 + i]];
            if (r != rounds_)
                for (int c = 0; c < 4; ++c) {   // mix each column
                    uint8_t *a = t + c * 4;
                    const uint8_t all = uint8_t(a[0] ^ a[1] ^ a[2] ^ a[3]), first = a[0];
                    for (int i = 0; i < 4; ++i)
                        a[i] = uint8_t(a[i] ^ all ^ times2(uint8_t(a[i] ^ (i == 3 ? first : a[i + 1]))));
                }
            add_key(t, s, r);
        }
        std::memcpy(out, s, 16);
    }

    void decrypt(const uint8_t *in, uint8_t *out) const {
        const Boxes &b = boxes();
        uint8_t s[16];
        add_key(in, s, rounds_);
        for (int r = rounds_ - 1; r >= 0; --r) {
            uint8_t t[16];
            for (int c = 0; c < 4; ++c)        // shift row i right by i and substitute back
                for (int i = 0; i < 4; ++i) t[((c + i) & 3) * 4 + i] = b.inv[s[c * 4 + i]];
            add_key(t, s, r);
            if (r != 0)
                for (int c = 0; c < 4; ++c) {   // undo the column mix
                    uint8_t *a = s + c * 4;
                    const uint32_t mixed = b.unmix[0][a[0]] ^ b.unmix[1][a[1]] ^ b.unmix[2][a[2]] ^ b.unmix[3][a[3]];
                    std::memcpy(a, &mixed, 4);
                }
        }
        std::memcpy(out, s, 16);
    }

private:
    void add_key(const uint8_t *in, uint8_t *out, int round) const {
        for (int k = 0; k < 16; ++k) out[k] = uint8_t(in[k] ^ w_[round * 16 + k]);
    }
    int rounds_;
    uint8_t w_[240];
};

// AES-CBC decryption in place (n: a multiple of 16)
inline void cbc_decrypt(const Aes &aes, const uint8_t *iv_in, uint8_t *data, size_t n) {
    uint8_t iv[16], next[16];
    std::memcpy(iv, iv_in, 16);
    for (size_t at = 0; at + 16 <= n; at += 16) {
        std::memcpy(next, data + at, 16);
        aes.decrypt(data + at, data + at);
        for (int k = 0; k < 16; ++k) data[at + k] ^= iv[k];
        std::memcpy(iv, next, 16);
    }
}

}  // namespace aes
