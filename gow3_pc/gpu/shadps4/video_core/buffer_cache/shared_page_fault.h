// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace VideoCore {

// gow3 13 Dec 2026: the rules for a CPU access that faults on a page a pending readback still
// read-protects (BufferCache::ReleaseStuckPage, Rasterizer::LandWatchedReadback), kept free of the
// cache so that tests/test_shared_page_fault.cpp can run them.

/// How many bytes from its address a faulting access is taken to touch. The fault gives the address
/// only, not the access size. A longer access (a block copy that starts more than this before a
/// readback's bytes and runs into them) is not seen; the readback guard then keeps what it wrote.
/// Measured on a test branch (Uncharted 3 multiplayer, three maps, 80 windows of 5 s of play): no
/// line the game had changed before a readback of a released page landed.
inline constexpr std::uint64_t FaultAccessReach = 64;

/// True when [address, address + size) overlaps one of `pieces` (pairs of address and size).
template <typename Pieces>
[[nodiscard]] bool OverlapsAnyPiece(const Pieces& pieces, std::uint64_t address, std::uint64_t size) {
    for (const auto& [piece, piece_size] : pieces) {
        if (piece < address + size && address < piece + piece_size) {
            return true;
        }
    }
    return false;
}

/// The readback guard's test for one line of `size` bytes (BufferCache::LandGuarded): `now` is guest
/// memory at the landing, `before` what it held when the readback was queued, `gpu` what the GPU
/// wrote. True when the game changed the line since, and not to the GPU's value: the game wrote it
/// after the GPU, so the landing keeps the game's bytes.
[[nodiscard]] inline bool GameChangedLine(const std::uint8_t* now, const std::uint8_t* before,
                                          const std::uint8_t* gpu, std::size_t size) {
    return std::memcmp(now, before, size) != 0 && std::memcmp(now, gpu, size) != 0;
}

} // namespace VideoCore
