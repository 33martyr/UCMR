// selfcrypto.cpp - see selfcrypto.h.
#include "selfcrypto.h"

#include "sha1.h"

#include <cstring>

namespace ps3pkg {

// ---- AES ----

namespace {

uint8_t xtime(uint8_t v) { return uint8_t(v << 1 ^ (v & 0x80 ? 0x1B : 0)); }
uint8_t gmul(uint8_t a, uint8_t b) {
    uint8_t r = 0;
    for (; b; b >>= 1, a = xtime(a))
        if (b & 1) r ^= a;
    return r;
}

// The S-box and its inverse, computed: the multiplicative inverse in GF(2^8) followed by the affine map.
struct Boxes {
    uint8_t s[256], inv[256];
    Boxes() {
        for (int x = 0; x < 256; ++x) {
            uint8_t y = 0;
            if (x)
                for (int c = 1; c < 256; ++c)
                    if (gmul(uint8_t(x), uint8_t(c)) == 1) { y = uint8_t(c); break; }
            uint8_t r = y;
            for (int i = 1; i < 5; ++i) r ^= uint8_t(y << i | y >> (8 - i));
            s[x] = uint8_t(r ^ 0x63);
        }
        for (int x = 0; x < 256; ++x) inv[s[x]] = uint8_t(x);
    }
};
const Boxes &boxes() {
    static const Boxes b;
    return b;
}

void add_round_key(uint8_t st[16], const uint8_t *k) {
    for (int i = 0; i < 16; ++i) st[i] ^= k[i];
}
void shift_rows(uint8_t st[16], bool inverse) {   // state is column-major: st[col * 4 + row]
    uint8_t t[16];
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r) {
            const int from = inverse ? (c + 4 - r) % 4 : (c + r) % 4;
            t[c * 4 + r] = st[from * 4 + r];
        }
    std::memcpy(st, t, 16);
}
void mix_columns(uint8_t st[16], bool inverse) {
    const uint8_t m[4] = {uint8_t(inverse ? 14 : 2), uint8_t(inverse ? 11 : 3), uint8_t(inverse ? 13 : 1), uint8_t(inverse ? 9 : 1)};
    for (int c = 0; c < 4; ++c) {
        uint8_t *col = st + c * 4, t[4];
        for (int r = 0; r < 4; ++r)
            t[r] = gmul(col[r], m[0]) ^ gmul(col[(r + 1) % 4], m[1]) ^ gmul(col[(r + 2) % 4], m[2]) ^ gmul(col[(r + 3) % 4], m[3]);
        std::memcpy(col, t, 4);
    }
}

}  // namespace

Aes::Aes(const uint8_t *key, int bits) {
    const Boxes &b = boxes();
    const int nk = bits / 32;
    rounds_ = nk + 6;
    const int words = 4 * (rounds_ + 1);
    std::memcpy(rk_.data(), key, size_t(nk) * 4);
    uint8_t rcon = 1;
    for (int i = nk; i < words; ++i) {
        uint8_t t[4];
        std::memcpy(t, &rk_[size_t(i - 1) * 4], 4);
        if (i % nk == 0) {
            const uint8_t first = t[0];
            t[0] = uint8_t(b.s[t[1]] ^ rcon), t[1] = b.s[t[2]], t[2] = b.s[t[3]], t[3] = b.s[first];
            rcon = xtime(rcon);
        } else if (nk > 6 && i % nk == 4) {
            for (uint8_t &v : t) v = b.s[v];
        }
        for (int j = 0; j < 4; ++j) rk_[size_t(i) * 4 + j] = uint8_t(rk_[size_t(i - nk) * 4 + j] ^ t[j]);
    }
}

void Aes::encrypt(const uint8_t in[16], uint8_t out[16]) const {
    const Boxes &b = boxes();
    uint8_t st[16];
    std::memcpy(st, in, 16);
    add_round_key(st, rk_.data());
    for (int r = 1; r <= rounds_; ++r) {
        for (uint8_t &v : st) v = b.s[v];
        shift_rows(st, false);
        if (r != rounds_) mix_columns(st, false);
        add_round_key(st, &rk_[size_t(r) * 16]);
    }
    std::memcpy(out, st, 16);
}

void Aes::decrypt(const uint8_t in[16], uint8_t out[16]) const {
    const Boxes &b = boxes();
    uint8_t st[16];
    std::memcpy(st, in, 16);
    add_round_key(st, &rk_[size_t(rounds_) * 16]);
    for (int r = rounds_ - 1; r >= 0; --r) {
        shift_rows(st, true);
        for (uint8_t &v : st) v = b.inv[v];
        add_round_key(st, &rk_[size_t(r) * 16]);
        if (r) mix_columns(st, true);
    }
    std::memcpy(out, st, 16);
}

void aes_cbc_encrypt(const Aes &aes, const uint8_t iv[16], uint8_t *data, size_t n) {
    uint8_t prev[16];
    std::memcpy(prev, iv, 16);
    for (size_t at = 0; at + 16 <= n; at += 16) {
        for (int i = 0; i < 16; ++i) data[at + i] ^= prev[i];
        aes.encrypt(data + at, data + at);
        std::memcpy(prev, data + at, 16);
    }
}

void aes_cbc_decrypt(const Aes &aes, const uint8_t iv[16], uint8_t *data, size_t n) {
    uint8_t prev[16], cur[16];
    std::memcpy(prev, iv, 16);
    for (size_t at = 0; at + 16 <= n; at += 16) {
        std::memcpy(cur, data + at, 16);
        aes.decrypt(data + at, data + at);
        for (int i = 0; i < 16; ++i) data[at + i] ^= prev[i];
        std::memcpy(prev, cur, 16);
    }
}

void aes_ctr(const Aes &aes, const uint8_t iv[16], uint8_t *data, size_t n) {
    uint8_t counter[16], stream[16];
    std::memcpy(counter, iv, 16);
    for (size_t at = 0; at < n; at += 16) {
        aes.encrypt(counter, stream);
        for (size_t i = 0; i < 16 && at + i < n; ++i) data[at + i] ^= stream[i];
        for (int i = 15; i >= 0 && ++counter[i] == 0; --i) {
        }
    }
}

std::array<uint8_t, 16> aes_cmac(const uint8_t key[16], const uint8_t *data, size_t n) {
    const Aes aes(key, 128);
    uint8_t l[16] = {}, k1[16], k2[16];
    aes.encrypt(l, l);
    auto dbl = [](const uint8_t in[16], uint8_t out[16]) {
        for (int i = 0; i < 16; ++i) out[i] = uint8_t(in[i] << 1 | (i < 15 ? in[i + 1] >> 7 : 0));
        if (in[0] & 0x80) out[15] ^= 0x87;
    };
    dbl(l, k1);
    dbl(k1, k2);
    const size_t blocks = n ? (n + 15) / 16 : 1;
    const bool complete = n && n % 16 == 0;
    uint8_t x[16] = {};
    for (size_t b = 0; b < blocks; ++b) {
        uint8_t m[16] = {};
        const size_t at = b * 16, take = n - at < 16 ? n - at : 16;
        if (at < n) std::memcpy(m, data + at, take);
        if (b + 1 == blocks) {
            if (complete) {
                for (int i = 0; i < 16; ++i) m[i] ^= k1[i];
            } else {
                m[take] = 0x80;
                for (int i = 0; i < 16; ++i) m[i] ^= k2[i];
            }
        }
        for (int i = 0; i < 16; ++i) x[i] ^= m[i];
        aes.encrypt(x, x);
    }
    std::array<uint8_t, 16> out;
    std::memcpy(out.data(), x, 16);
    return out;
}

std::array<uint8_t, 20> hmac_sha1(const uint8_t *key, size_t key_size, const uint8_t *data, size_t n) {
    uint8_t k[64] = {};
    if (key_size > 64) {
        const auto h = sha1(key, key_size);
        std::memcpy(k, h.data(), h.size());
    } else {
        std::memcpy(k, key, key_size);
    }
    uint8_t pad[64];
    for (int i = 0; i < 64; ++i) pad[i] = k[i] ^ 0x36;
    Sha1 inner;
    inner.update(pad, 64);
    inner.update(data, n);
    const auto ih = inner.finish();
    for (int i = 0; i < 64; ++i) pad[i] = k[i] ^ 0x5C;
    Sha1 outer;
    outer.update(pad, 64);
    outer.update(ih.data(), ih.size());
    return outer.finish();
}

// ---- 192-bit numbers and the curve ----

namespace {

struct Num {   // little-endian 64-bit words; every value used here is below 2^168
    uint64_t w[3] = {0, 0, 0};
};

Num from_bytes(const uint8_t *b, size_t n) {
    Num r;
    for (size_t i = 0; i < n; ++i) {
        const size_t bit = (n - 1 - i) * 8;
        r.w[bit / 64] |= uint64_t(b[i]) << (bit % 64);
    }
    return r;
}
void to_bytes(const Num &v, uint8_t *b, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        const size_t bit = (n - 1 - i) * 8;
        b[i] = uint8_t(v.w[bit / 64] >> (bit % 64));
    }
}
int cmp(const Num &a, const Num &b) {
    for (int i = 2; i >= 0; --i)
        if (a.w[i] != b.w[i]) return a.w[i] < b.w[i] ? -1 : 1;
    return 0;
}
bool is_zero(const Num &a) { return !(a.w[0] | a.w[1] | a.w[2]); }
uint64_t add_to(Num &a, const Num &b) {   // a += b, returns the carry
    uint64_t carry = 0;
    for (int i = 0; i < 3; ++i) {
        const uint64_t s = a.w[i] + b.w[i];
        const uint64_t c1 = s < a.w[i];
        a.w[i] = s + carry;
        carry = c1 | (a.w[i] < s);
    }
    return carry;
}
void sub_from(Num &a, const Num &b) {   // a -= b (a >= b)
    uint64_t borrow = 0;
    for (int i = 0; i < 3; ++i) {
        const uint64_t d = a.w[i] - b.w[i];
        const uint64_t b1 = a.w[i] < b.w[i];
        a.w[i] = d - borrow;
        borrow = b1 | (d < borrow);
    }
}
bool bit(const Num &a, int i) { return a.w[i / 64] >> (i % 64) & 1; }
int bits(const Num &a) {
    for (int i = 191; i >= 0; --i)
        if (bit(a, i)) return i + 1;
    return 0;
}
void half(Num &a) {
    a.w[0] = a.w[0] >> 1 | a.w[1] << 63;
    a.w[1] = a.w[1] >> 1 | a.w[2] << 63;
    a.w[2] >>= 1;
}

// arithmetic modulo m (values already below m)
Num mod_reduce(Num a, const Num &m) {
    while (cmp(a, m) >= 0) sub_from(a, m);
    return a;
}
Num mod_add(Num a, const Num &b, const Num &m) {
    add_to(a, b);   // below 2^169: no carry out of 192 bits
    return mod_reduce(a, m);
}
Num mod_sub(Num a, const Num &b, const Num &m) {
    if (cmp(a, b) < 0) add_to(a, m);
    sub_from(a, b);
    return a;
}
Num mod_mul(const Num &a, const Num &b, const Num &m) {   // double and add, from the top bit of b
    Num r;
    for (int i = bits(b) - 1; i >= 0; --i) {
        r = mod_add(r, r, m);
        if (bit(b, i)) r = mod_add(r, a, m);
    }
    return r;
}
Num mod_inv(const Num &a, const Num &m) {   // m odd and prime, a not 0: binary extended Euclid
    if (is_zero(a)) return Num{};             // (no inverse; only reached with values that are not a curve's)
    Num u = a, v = m, x1, x2;
    x1.w[0] = 1;
    auto halve_mod = [&](Num &x) {
        if (x.w[0] & 1) {
            const uint64_t carry = add_to(x, m);
            half(x);
            x.w[2] |= carry << 63;
        } else {
            half(x);
        }
    };
    while (!(u.w[0] == 1 && !u.w[1] && !u.w[2]) && !(v.w[0] == 1 && !v.w[1] && !v.w[2])) {
        while (!(u.w[0] & 1)) half(u), halve_mod(x1);
        while (!(v.w[0] & 1)) half(v), halve_mod(x2);
        if (cmp(u, v) >= 0) sub_from(u, v), x1 = mod_sub(x1, x2, m);
        else sub_from(v, u), x2 = mod_sub(x2, x1, m);
        if (is_zero(u) || is_zero(v)) return Num{};   // a and m share a factor: m is not a prime
    }
    return u.w[0] == 1 && !u.w[1] && !u.w[2] ? x1 : x2;
}

struct Point {
    Num x, y;
    bool inf = true;
};
struct Field {
    Num p, a, b, n;
    Point g;
};
Field field_of(const Curve &c) {
    Field f;
    f.p = from_bytes(c.p.data(), 20), f.a = from_bytes(c.a.data(), 20), f.b = from_bytes(c.b.data(), 20);
    f.n = from_bytes(c.n.data(), 21);
    f.g.x = from_bytes(c.gx.data(), 20), f.g.y = from_bytes(c.gy.data(), 20), f.g.inf = false;
    return f;
}
Point add(const Field &f, const Point &P, const Point &Q) {
    if (P.inf) return Q;
    if (Q.inf) return P;
    Num l;
    if (cmp(P.x, Q.x) == 0) {
        if (cmp(P.y, Q.y) != 0 || is_zero(P.y)) return Point{};   // P = -Q
        const Num x2 = mod_mul(P.x, P.x, f.p);
        const Num top = mod_add(mod_add(mod_add(x2, x2, f.p), x2, f.p), f.a, f.p);
        l = mod_mul(top, mod_inv(mod_add(P.y, P.y, f.p), f.p), f.p);
    } else {
        l = mod_mul(mod_sub(Q.y, P.y, f.p), mod_inv(mod_sub(Q.x, P.x, f.p), f.p), f.p);
    }
    Point R;
    R.inf = false;
    R.x = mod_sub(mod_sub(mod_mul(l, l, f.p), P.x, f.p), Q.x, f.p);
    R.y = mod_sub(mod_mul(l, mod_sub(P.x, R.x, f.p), f.p), P.y, f.p);
    return R;
}
Point mul(const Field &f, const Num &k, const Point &P) {
    Point r;
    for (int i = bits(k) - 1; i >= 0; --i) {
        r = add(f, r, r);
        if (bit(k, i)) r = add(f, r, P);
    }
    return r;
}

}  // namespace

bool ec_on_curve(const Curve &c, const uint8_t point[40]) {
    const Field f = field_of(c);
    const Num x = from_bytes(point, 20), y = from_bytes(point + 20, 20);
    if (cmp(x, f.p) >= 0 || cmp(y, f.p) >= 0) return false;
    const Num rhs = mod_add(mod_add(mod_mul(mod_mul(x, x, f.p), x, f.p), mod_mul(f.a, x, f.p), f.p), f.b, f.p);
    return cmp(mod_mul(y, y, f.p), rhs) == 0;
}

std::array<uint8_t, 40> ec_public(const Curve &c, const uint8_t priv[21]) {
    const Field f = field_of(c);
    const Point q = mul(f, from_bytes(priv, 21), f.g);
    std::array<uint8_t, 40> out{};
    to_bytes(q.x, out.data(), 20);
    to_bytes(q.y, out.data() + 20, 20);
    return out;
}

void ecdsa_sign(const Curve &c, const uint8_t priv[21], const uint8_t hash[20], const uint8_t k_seed[21], uint8_t r_out[21], uint8_t s_out[21]) {
    const Field f = field_of(c);
    const Num d = mod_reduce(from_bytes(priv, 21), f.n), e = mod_reduce(from_bytes(hash, 20), f.n);
    Num k = from_bytes(k_seed, 21);
    for (;;) {
        k = mod_reduce(k, f.n);
        if (!is_zero(k)) {
            const Point kg = mul(f, k, f.g);
            const Num r = mod_reduce(kg.x, f.n);
            if (!is_zero(r)) {
                const Num s = mod_mul(mod_inv(k, f.n), mod_add(e, mod_mul(r, d, f.n), f.n), f.n);
                if (!is_zero(s)) {
                    to_bytes(r, r_out, 21);
                    to_bytes(s, s_out, 21);
                    return;
                }
            }
        }
        Num one;
        one.w[0] = 1;
        add_to(k, one);   // (never reached with a random k; keeps the loop finite in theory)
    }
}

bool ecdsa_verify(const Curve &c, const uint8_t pub[40], const uint8_t hash[20], const uint8_t r_in[21], const uint8_t s_in[21]) {
    const Field f = field_of(c);
    const Num r = from_bytes(r_in, 21), s = from_bytes(s_in, 21);
    if (is_zero(r) || is_zero(s) || cmp(r, f.n) >= 0 || cmp(s, f.n) >= 0) return false;
    Point q;
    q.x = from_bytes(pub, 20), q.y = from_bytes(pub + 20, 20), q.inf = false;
    const Num w = mod_inv(s, f.n), e = mod_reduce(from_bytes(hash, 20), f.n);
    const Point x = add(f, mul(f, mod_mul(e, w, f.n), f.g), mul(f, mod_mul(r, w, f.n), q));
    return !x.inf && cmp(mod_reduce(x.x, f.n), r) == 0;
}

}  // namespace ps3pkg
