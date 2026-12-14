#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <utility>
#include <vector>
#include "video_core/buffer_cache/shared_page_fault.h"

// A CPU access faults on a page that a pending readback still read-protects. Before 13 Dec 2026
// every such fault landed the readback first, waiting for the GPU. Now a fault that cannot touch
// the readback's bytes stops the page's protection instead, and the readback lands later through
// the readback guard. This runs both orders on the same inputs: "land, then the game's access"
// (before) against "the game's access, then the guarded landing" (now).

namespace {

using Bytes = std::array<std::uint8_t, 4096>;
using Pieces = std::vector<std::pair<std::uint64_t, std::uint64_t>>;

constexpr std::uint64_t Page = 0x10000000;
constexpr std::uint64_t GuardLine = 64; // as BufferCache's readback guard

/// One CPU write of the game: `size` bytes of `value` at `address`.
struct Write {
    std::uint64_t address;
    std::uint64_t size;
    std::uint8_t value;
};

void Apply(Bytes& memory, const Write& write) {
    std::memset(memory.data() + (write.address - Page), write.value, write.size);
}

/// The guarded landing of every piece (as BufferCache::LandGuarded walks a piece: its bytes in
/// each 64-byte line of guest memory are kept or overwritten as a whole).
void Land(Bytes& memory, const Bytes& before, const Bytes& gpu, const Pieces& pieces) {
    for (const auto& [piece, piece_size] : pieces) {
        for (std::uint64_t line = piece; line < piece + piece_size;) {
            const std::uint64_t end = std::min(line / GuardLine * GuardLine + GuardLine, piece + piece_size);
            const std::uint64_t k = line - Page;
            if (!VideoCore::GameChangedLine(memory.data() + k, before.data() + k, gpu.data() + k, end - line)) {
                std::memcpy(memory.data() + k, gpu.data() + k, end - line);
            }
            line = end;
        }
    }
}

struct Result {
    Bytes land_first;  ///< before: the fault lands the readback, then the access goes on
    Bytes write_first; ///< now, for a released page: the access goes on, the readback lands later
};

Result Run(const Bytes& start, const Bytes& gpu, const Pieces& pieces, const std::vector<Write>& writes) {
    Result result{start, start};
    Land(result.land_first, start, gpu, pieces);
    for (const Write& write : writes) {
        Apply(result.land_first, write);
        Apply(result.write_first, write);
    }
    Land(result.write_first, start, gpu, pieces);
    return result;
}

} // namespace

int main() {
    // The game's own data fills the page; a few bytes of GPU results sit near its end (as in
    // Uncharted 3 multiplayer: 4- and 8-byte pieces, the game's data before them).
    Bytes start;
    for (std::size_t i = 0; i < start.size(); ++i) {
        start[i] = static_cast<std::uint8_t>(i * 7 + 1);
    }
    const Pieces pieces{{Page + 0x3f4, 4}, {Page + 0x3fc, 4}, {Page + 0x400, 8}};
    Bytes gpu = start;
    for (const auto& [piece, piece_size] : pieces) {
        std::memset(gpu.data() + (piece - Page), 0xee, piece_size);
    }

    // The rule: which faulting accesses may touch a piece (FaultAccessReach bytes from the address).
    using VideoCore::FaultAccessReach;
    using VideoCore::OverlapsAnyPiece;
    assert(!OverlapsAnyPiece(pieces, Page + 0x140, FaultAccessReach)); // the game's own data
    assert(!OverlapsAnyPiece(pieces, Page + 0x3b4, FaultAccessReach)); // ends where a piece starts
    assert(OverlapsAnyPiece(pieces, Page + 0x3b5, FaultAccessReach));  // may reach its first byte
    assert(OverlapsAnyPiece(pieces, Page + 0x3c8, FaultAccessReach));  // 44 bytes before a piece
    assert(OverlapsAnyPiece(pieces, Page + 0x3f4, FaultAccessReach));  // at a piece
    assert(OverlapsAnyPiece(pieces, Page + 0x407, FaultAccessReach));  // its last byte
    assert(!OverlapsAnyPiece(pieces, Page + 0x408, FaultAccessReach)); // right after the last piece
    assert(!OverlapsAnyPiece(Pieces{}, Page + 0x3f4, FaultAccessReach));

    // 1. No write (a read of the game's own data): both orders leave the same memory.
    {
        const Result r = Run(start, gpu, pieces, {});
        assert(r.land_first == r.write_first && r.land_first == gpu);
    }
    // 2. Writes that the rule releases (they cannot touch a piece): the same memory in both
    //    orders, whatever they write, the piece's old or new value included.
    for (const Write write : {Write{Page + 0x140, 8, 0x55}, Write{Page + 0x380, 52, 0xee},
                              Write{Page + 0x408, 16, 0x11}, Write{Page + 0xff8, 8, 0x00}}) {
        assert(write.size <= FaultAccessReach && !OverlapsAnyPiece(pieces, write.address, FaultAccessReach));
        const Result r = Run(start, gpu, pieces, {write});
        assert(r.land_first == r.write_first);
    }
    // 3. A write into a piece. The rule never releases the page for it (it lands first, as
    //    before). Once the page was released for another access, though, such a write no longer
    //    faults; the guard then keeps what the game wrote:
    {
        const Write write{Page + 0x400, 8, 0x77}; // a different value over a whole piece
        assert(OverlapsAnyPiece(pieces, write.address, FaultAccessReach));
        const Result r = Run(start, gpu, pieces, {write});
        assert(std::memcmp(r.write_first.data() + 0x400, r.land_first.data() + 0x400, 8) == 0);
        assert(r.write_first[0x400] == 0x77);
        assert(r.land_first == r.write_first); // the other pieces land as they are
    }
    //    The guard works by a piece's bytes in one 64-byte line: a write into part of them keeps
    //    the game's bytes of all of them, so the GPU's value of the rest does not land ("land
    //    first" has it there). Other pieces, in the same line too, land as they are.
    {
        const Write write{Page + 0x400, 4, 0x77};
        const Result r = Run(start, gpu, pieces, {write});
        assert(r.write_first[0x400] == 0x77 && r.land_first[0x400] == 0x77);
        assert(r.land_first[0x404] == 0xee && r.write_first[0x404] == start[0x404]);
        assert(r.land_first[0x3fc] == 0xee && r.write_first[0x3fc] == 0xee);
    }
    //    And a rewrite with the value the bytes already held cannot be told from no write: the
    //    GPU's value lands over it, where "land first" ends with the game's.
    {
        Bytes same = start;
        std::memset(same.data() + 0x400, 0x33, 8);
        const Write write{Page + 0x400, 8, 0x33};
        const Result r = Run(same, gpu, pieces, {write});
        assert(r.land_first[0x400] == 0x33 && r.write_first[0x400] == 0xee);
    }
    // These last two are why an access that may touch a piece still lands the readback first, and
    // why the release is only for accesses that cannot.
    std::puts("shared page fault: ok");
    return 0;
}
