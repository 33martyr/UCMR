// le.h - little-endian byte helpers shared by the PS4 package maker (sfo, fself, image2elf).
#pragma once
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace ps4pkg {

using Bytes = std::vector<uint8_t>;

// Throws if [off, off+n) does not fit into a buffer of size `size`.
inline void need(size_t size, uint64_t off, uint64_t n, const char* what) {
    if (off > size || n > size - off) throw std::runtime_error(std::string("read past end: ") + what);
}

// Reads an unsigned little-endian integer of N bytes at `off`.
template <typename T>
inline T rd(const uint8_t* p, size_t size, uint64_t off) {
    need(size, off, sizeof(T), "integer");
    T v = 0;
    for (size_t i = 0; i < sizeof(T); i++) v |= T(p[off + i]) << (8 * i);
    return v;
}
inline uint16_t rd16(const Bytes& b, uint64_t off) { return rd<uint16_t>(b.data(), b.size(), off); }
inline uint32_t rd32(const Bytes& b, uint64_t off) { return rd<uint32_t>(b.data(), b.size(), off); }
inline uint64_t rd64(const Bytes& b, uint64_t off) { return rd<uint64_t>(b.data(), b.size(), off); }

// Writes `v` little-endian into b[off..off+sizeof(T)), growing the buffer if needed.
template <typename T>
inline void wr(Bytes& b, uint64_t off, T v) {
    if (b.size() < off + sizeof(T)) b.resize(off + sizeof(T));
    for (size_t i = 0; i < sizeof(T); i++) b[off + i] = uint8_t(uint64_t(v) >> (8 * i));
}
inline void wr16(Bytes& b, uint64_t off, uint16_t v) { wr<uint16_t>(b, off, v); }
inline void wr32(Bytes& b, uint64_t off, uint32_t v) { wr<uint32_t>(b, off, v); }
inline void wr64(Bytes& b, uint64_t off, uint64_t v) { wr<uint64_t>(b, off, v); }

// Appends `v` little-endian at the end of the buffer.
template <typename T>
inline void put(Bytes& b, T v) { wr<T>(b, b.size(), v); }

// Rounds `x` up to a multiple of `a` (a must be a power of two).
inline uint64_t align_up(uint64_t x, uint64_t a) { return (x + a - 1) & ~(a - 1); }

// Python-style slice b[lo:hi] (bounds clamped to the buffer, empty when lo >= hi).
inline Bytes slice(const Bytes& b, uint64_t lo, uint64_t hi) {
    if (hi > b.size()) hi = b.size();
    if (lo >= hi) return {};
    return Bytes(b.begin() + lo, b.begin() + hi);
}

}  // namespace ps4pkg
