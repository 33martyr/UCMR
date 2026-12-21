// selfcrypto.h - the cryptography a signed PS3 executable needs, written from the standards: AES (FIPS-197) with
// ECB, CBC and CTR, AES-CMAC (RFC 4493), HMAC-SHA1 (RFC 2104) and ECDSA (FIPS 186) on the 160-bit prime curves the
// PS3 uses. No key is part of this source (selfsign.h says where they come from).
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace ps3pkg {

class Aes {
public:
    Aes(const uint8_t *key, int bits);   // bits: 128 or 256
    void encrypt(const uint8_t in[16], uint8_t out[16]) const;
    void decrypt(const uint8_t in[16], uint8_t out[16]) const;

private:
    int rounds_;
    std::array<uint8_t, 240> rk_{};   // the round keys
};

void aes_cbc_encrypt(const Aes &aes, const uint8_t iv[16], uint8_t *data, size_t n);   // n: a multiple of 16
void aes_cbc_decrypt(const Aes &aes, const uint8_t iv[16], uint8_t *data, size_t n);
void aes_ctr(const Aes &aes, const uint8_t iv[16], uint8_t *data, size_t n);          // both ways
std::array<uint8_t, 16> aes_cmac(const uint8_t key[16], const uint8_t *data, size_t n);
std::array<uint8_t, 20> hmac_sha1(const uint8_t *key, size_t key_size, const uint8_t *data, size_t n);

// A curve y^2 = x^3 + a x + b over the prime p, with base point G of order N; all values big-endian.
struct Curve {
    std::array<uint8_t, 20> p{}, a{}, b{}, gx{}, gy{};
    std::array<uint8_t, 21> n{};
};

// Whether the point (x then y, 20 bytes each) lies on the curve.
bool ec_on_curve(const Curve &c, const uint8_t point[40]);
// The public point of a private key (x then y, 20 bytes each).
std::array<uint8_t, 40> ec_public(const Curve &c, const uint8_t priv[21]);
// A signature (r, s; 21 bytes each) of a 20-byte hash; k_seed: 21 random bytes.
void ecdsa_sign(const Curve &c, const uint8_t priv[21], const uint8_t hash[20], const uint8_t k_seed[21], uint8_t r[21], uint8_t s[21]);
bool ecdsa_verify(const Curve &c, const uint8_t pub[40], const uint8_t hash[20], const uint8_t r[21], const uint8_t s[21]);

}  // namespace ps3pkg
