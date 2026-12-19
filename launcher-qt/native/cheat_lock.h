// cheat_lock.h - the cheat password. Anyone can turn on the launcher's cheats; a game started with a switch or a game
// speed on gets multiplayer only when the password was given on this PC (the two unlocks, all chapters and all
// rewards, never need it).
//
// The password itself is nowhere: what is kept is a key made from it with PBKDF2-HMAC-SHA256 (RFC 8018; a fixed salt,
// kRounds rounds, 32 bytes), and the source holds only the SHA-256 of that key (kVerifier). Finding the key from the
// verifier means breaking SHA-256; finding the password means trying passwords through PBKDF2 one by one. The launcher
// keeps the key in launcher.json (cheat_key) once the password was typed, and passes it in the live settings file; the
// game runtime (gow3_pc pokes.cpp) checks it the same way before it holds a cheat in a game that has multiplayer.
// Header only, so the launcher and the runtime share it; portable (sha256.h).
#pragma once

#include "sha256.h"

#include <cstdint>
#include <cstring>
#include <string>

namespace cheat_lock {

constexpr uint8_t kSalt[16] = {0x44, 0x58, 0x9f, 0x11, 0x8f, 0xb7, 0xcb, 0xc3, 0x53, 0xd9, 0xa8, 0x73, 0x6d, 0x33, 0x27, 0x28};
constexpr unsigned kRounds = 600000;
constexpr const char *kVerifier = "eacbd3d5dce33318c2664e0d34580d0a89b82c1302a88e2928cc8765dca25bce";   // SHA-256 of kDomain and the key
constexpr const char *kDomain = "UCMR cheat key 1";

// HMAC-SHA256 (RFC 2104) with the key's two padded blocks already hashed, so PBKDF2's rounds hash two blocks each
class Hmac {
public:
    Hmac(const void *key, size_t n) {
        uint8_t k[64] = {}, pad[64];
        if (n > 64) {
            sha256::Hash h;
            h.update(key, n);
            h.finish(k);
        } else {
            std::memcpy(k, key, n);
        }
        for (int i = 0; i < 64; ++i) pad[i] = k[i] ^ 0x36;
        inner_.update(pad, 64);
        for (int i = 0; i < 64; ++i) pad[i] = k[i] ^ 0x5c;
        outer_.update(pad, 64);
    }
    void mac(const void *message, size_t n, uint8_t out[32]) const {
        sha256::Hash in = inner_, outer = outer_;
        in.update(message, n);
        in.finish(out);
        outer.update(out, 32);
        outer.finish(out);
    }

private:
    sha256::Hash inner_, outer_;
};

inline std::string hex(const uint8_t *p, size_t n) {
    static const char digits[] = "0123456789abcdef";
    std::string s;
    for (size_t i = 0; i < n; ++i) s += {digits[p[i] >> 4], digits[p[i] & 15]};
    return s;
}

// PBKDF2-HMAC-SHA256, the first 32 bytes (one block)
inline void pbkdf2(const std::string &password, const uint8_t *salt, size_t salt_n, unsigned rounds, uint8_t out[32]) {
    const Hmac h(password.data(), password.size());
    std::string first(reinterpret_cast<const char *>(salt), salt_n);
    first += std::string("\0\0\0\1", 4);   // block number 1, big-endian
    uint8_t u[32];
    h.mac(first.data(), first.size(), u);
    std::memcpy(out, u, 32);
    for (unsigned r = 1; r < rounds; ++r) {
        h.mac(u, 32, u);
        for (int i = 0; i < 32; ++i) out[i] ^= u[i];
    }
}

// the key a password gives, as 64 hex digits
inline std::string key_of(const std::string &password) {
    uint8_t k[32];
    pbkdf2(password, kSalt, sizeof kSalt, kRounds, k);
    return hex(k, 32);
}

// the SHA-256 of kDomain and the key (64 hex digits), what kVerifier holds for the right key
inline std::string verifier_of(const std::string &key_hex) {
    if (key_hex.size() != 64) return "";
    uint8_t k[32];
    for (int i = 0; i < 32; ++i) {
        int v = 0;
        for (int j = 0; j < 2; ++j) {
            const char c = key_hex[2 * i + j];
            const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
            if (d < 0) return "";
            v = v * 16 + d;
        }
        k[i] = static_cast<uint8_t>(v);
    }
    sha256::Hash h;
    h.update(kDomain, std::strlen(kDomain));
    h.update(k, 32);
    return h.hex();
}

// true for the key of the cheat password (or of the one behind `verifier`)
inline bool key_valid(const std::string &key_hex, const char *verifier = kVerifier) {
    const std::string v = verifier_of(key_hex);
    return !v.empty() && v == verifier;
}

}  // namespace cheat_lock
