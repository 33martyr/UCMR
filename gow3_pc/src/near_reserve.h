// Stub space near the guest image (near_reserve.cpp).
//
// Code that jumps from the game image to our stubs uses 5-byte relative jumps, so every stub must
// lie within about +-1.5 GiB of the image. One 16 MiB address range there is reserved right after
// the image is loaded, before the GPU driver and its threads take the space around it. Hook,
// red-zone and CPU-emulation stubs take 64 KiB pieces of it first and search for free space
// themselves only when it gives none. Pieces are taken without a lock or a heap allocation (also
// from the fault handler) and are never given back.
#ifndef GOW3_NEAR_RESERVE_H
#define GOW3_NEAR_RESERVE_H
#include <atomic>
#include <cstddef>
#include <cstdint>

constexpr uint64_t kNearReserveSize = uint64_t{16} << 20;
constexpr uint64_t kNearPiece = uint64_t{64} << 10;
constexpr uint64_t kNearReach = UINT64_C(0x60000000);   // 1.5 GiB, the margin every stub search uses
constexpr uint64_t kNearNone = UINT64_MAX;

// The piece cursor (pure rule): takes `bytes`, rounded up to 64 KiB, from a range of `size` bytes
// whose first `used` bytes are taken. Returns the piece's offset (64 KiB-aligned), or kNearNone
// when it does not fit; a request that does not fit leaves the rest for smaller ones.
uint64_t near_reserve_take_offset(std::atomic<uint64_t> &used, uint64_t size, uint64_t bytes);

// Platform functions. Reserves (address space only, no memory) `size` bytes at a 64 KiB-aligned
// free address within relative-jump range of the whole image [image, image + image_size): above
// it first, one unmapped 64 KiB gap past its end, then below it. nullptr when there is none.
unsigned char *near_reserve_map(const unsigned char *image, uint64_t image_size, uint64_t size);
// Commits `bytes` at `p` (inside a reserved range) read-write, or read-write-execute.
bool near_reserve_commit(unsigned char *p, size_t bytes, bool executable);

// The runtime's reserve. Made once after the image is loaded (GOW3_NEAR_RESERVE=0: none); logs.
void near_reserve_init(const unsigned char *image, uint64_t image_size);
// A committed piece of `bytes` (rounded up to 64 KiB) of the reserve, nullptr when there is no
// reserve or it is used up (the caller searches as before).
unsigned char *near_reserve_take(size_t bytes, bool executable);
// Logs how much of the reserve is used (once, before the game starts).
void near_reserve_report();
#endif
