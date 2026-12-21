// rpcn_password.h - RPCS3's RPCN password derivation, shared by the PS3 layer (rpcn.cpp) and the host maker
// (maker.cpp writes the derived form into rpcn.cfg, so the PPU never runs it for a package made by the maker).
// PBKDF2-HMAC-SHA3-256, 200000 rounds, salt "No matter where you go, everybody's connected.", upper-case hex; a
// password that already is 64 hex digits is kept (upper-cased). Same result as our PC client (online-source
// u3_online.cpp derive), written byte-order independent (the sponge's lanes are little-endian words on any host).
// Header-only and freestanding: only <stdint.h>, no library calls.
#pragma once
#include <stdint.h>

namespace rpcn_pw {

constexpr uint32_t RATE = 136;

inline void keccak(uint64_t *s) {
    static const uint64_t KRC[24] = {
        0x0000000000000001ull, 0x0000000000008082ull, 0x800000000000808aull, 0x8000000080008000ull, 0x000000000000808bull,
        0x0000000080000001ull, 0x8000000080008081ull, 0x8000000000008009ull, 0x000000000000008aull, 0x0000000000000088ull,
        0x0000000080008009ull, 0x000000008000000aull, 0x000000008000808bull, 0x800000000000008bull, 0x8000000000008089ull,
        0x8000000000008003ull, 0x8000000000008002ull, 0x8000000000000080ull, 0x000000000000800aull, 0x800000008000000aull,
        0x8000000080008081ull, 0x8000000000008080ull, 0x0000000080000001ull, 0x8000000080008008ull};
    static const uint8_t KROT[24] = {1, 3, 6, 10, 15, 21, 28, 36, 45, 55, 2, 14, 27, 41, 56, 8, 25, 43, 62, 18, 39, 61, 20, 44};
    static const uint8_t KPIL[24] = {10, 7, 11, 17, 18, 3, 5, 16, 8, 21, 24, 4, 15, 23, 19, 13, 12, 2, 20, 14, 22, 9, 6, 1};
    for (int r = 0; r < 24; r++) {
        uint64_t b[5];
        for (int i = 0; i < 5; i++) b[i] = s[i] ^ s[i + 5] ^ s[i + 10] ^ s[i + 15] ^ s[i + 20];
        for (int i = 0; i < 5; i++) {
            uint64_t t = b[(i + 4) % 5] ^ ((b[(i + 1) % 5] << 1) | (b[(i + 1) % 5] >> 63));
            for (int j = 0; j < 25; j += 5) s[j + i] ^= t;
        }
        uint64_t t = s[1];
        for (int i = 0; i < 24; i++) {
            int j = KPIL[i];
            uint64_t c = s[j];
            int k = KROT[i];
            s[j] = (t << k) | (t >> (64 - k));
            t = c;
        }
        for (int j = 0; j < 25; j += 5) {
            for (int i = 0; i < 5; i++) b[i] = s[j + i];
            for (int i = 0; i < 5; i++) s[j + i] ^= (~b[(i + 1) % 5]) & b[(i + 2) % 5];
        }
        s[0] ^= KRC[r];
    }
}
inline void xor_byte(uint64_t *s, uint32_t i, uint8_t v) { s[i >> 3] ^= (uint64_t)v << ((i & 7) * 8); }
inline uint8_t get_byte(const uint64_t *s, uint32_t i) { return (uint8_t)(s[i >> 3] >> ((i & 7) * 8)); }
inline void copy_state(uint64_t *d, const uint64_t *s) { for (int i = 0; i < 25; i++) d[i] = s[i]; }
inline void wipe(void *p, uint32_t n) {
    volatile uint8_t *q = (volatile uint8_t *)p;
    while (n--) *q++ = 0;
}
inline void absorb(uint64_t *s, const uint8_t *p, uint32_t n, uint32_t *at) {
    for (uint32_t i = 0; i < n; i++) {
        xor_byte(s, *at, p[i]);
        if (++*at == RATE) { keccak(s); *at = 0; }
    }
}
inline void finish(uint64_t *s, uint32_t at, uint8_t *o) {
    xor_byte(s, at, 6);
    xor_byte(s, RATE - 1, 0x80);
    keccak(s);
    for (uint32_t i = 0; i < 32; i++) o[i] = get_byte(s, i);
}
inline void sha3_256(const uint8_t *p, uint32_t n, uint8_t out[32]) {
    uint64_t s[25] = {};
    uint32_t at = 0;
    absorb(s, p, n, &at);
    finish(s, at, out);
}
inline bool is_hex64(const char *p) {
    uint32_t n = 0;
    for (; p[n]; n++) {
        char c = p[n];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return false;
    }
    return n == 64;
}
// out: 64 upper-case hex digits + NUL.
inline void derive(const char *pw, char out[65]) {
    if (is_hex64(pw)) {
        for (int i = 0; i < 64; i++) { char c = pw[i]; out[i] = (c >= 'a' && c <= 'f') ? (char)(c - 32) : c; }
        out[64] = 0;
        return;
    }
    static const char salt[] = "No matter where you go, everybody's connected.";
    uint8_t key[RATE] = {};
    uint32_t pl = 0;
    while (pw[pl]) pl++;
    if (pl > RATE) sha3_256((const uint8_t *)pw, pl, key);
    else for (uint32_t i = 0; i < pl; i++) key[i] = (uint8_t)pw[i];
    uint64_t si[25] = {}, so[25] = {}, st[25];
    for (uint32_t i = 0; i < RATE; i++) { xor_byte(si, i, key[i] ^ 0x36); xor_byte(so, i, key[i] ^ 0x5c); }
    keccak(si);
    keccak(so);
    uint8_t u[32], t[32];
    uint32_t at = 0;
    copy_state(st, si);
    absorb(st, (const uint8_t *)salt, sizeof salt - 1, &at);
    { const uint8_t one[4] = {0, 0, 0, 1}; absorb(st, one, 4, &at); }
    finish(st, at, u);
    copy_state(st, so); at = 0; absorb(st, u, 32, &at); finish(st, at, u);
    for (int i = 0; i < 32; i++) t[i] = u[i];
    for (uint32_t r = 1; r < 200000u; r++) {
        copy_state(st, si); at = 0; absorb(st, u, 32, &at); finish(st, at, u);
        copy_state(st, so); at = 0; absorb(st, u, 32, &at); finish(st, at, u);
        for (int i = 0; i < 32; i++) t[i] ^= u[i];
    }
    static const char hex[] = "0123456789ABCDEF";
    for (int i = 0; i < 32; i++) { out[i * 2] = hex[t[i] >> 4]; out[i * 2 + 1] = hex[t[i] & 15]; }
    out[64] = 0;
    wipe(key, sizeof key); wipe(si, sizeof si); wipe(so, sizeof so); wipe(st, sizeof st); wipe(u, sizeof u); wipe(t, sizeof t);
}

}  // namespace rpcn_pw
