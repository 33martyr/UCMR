// sha1.h - SHA-1 (FIPS 180-4), for the PS3 package file's digests and its key stream (pkgfile.cpp).
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

namespace ps3pkg {

class Sha1 {
public:
    Sha1();
    void update(const uint8_t *data, size_t size);
    std::array<uint8_t, 20> finish();

private:
    void block(const uint8_t *p);
    uint32_t h_[5];
    uint8_t buf_[64];
    size_t used_ = 0;
    uint64_t total_ = 0;
};

std::array<uint8_t, 20> sha1(const uint8_t *data, size_t size);

}  // namespace ps3pkg
