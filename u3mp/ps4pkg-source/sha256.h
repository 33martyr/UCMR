// sha256.h - SHA-256 (FIPS 180-4) for the fake SELF digest and the image2elf report.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace ps4pkg {

// Returns the 32-byte SHA-256 digest of `n` bytes at `data`.
std::array<uint8_t, 32> sha256(const uint8_t* data, size_t n);

// Returns the SHA-256 digest as 64 lowercase hex characters.
std::string sha256_hex(const uint8_t* data, size_t n);

}  // namespace ps4pkg
