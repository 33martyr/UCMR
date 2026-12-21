// ps4link.h - the PS4 executable as a "link": the operations that rebuild our big3-ps4_Shipping ELF (helper segments,
// relocations, game-code patches; image2elf.h) from the player's own retail ELF. Only our bytes are in it: every run
// the retail ELF already holds (at its own place or anywhere else) is a copy from it, as with the PC helper's link.json.
//
// File (little endian): "U3PS4LK1", sha256 of the retail ELF (32), sha256 of the result (32), u64 result size,
// u64 ops size, then the ops: 'C' u64 offset u64 length = copy from the retail ELF; 'I' u64 length + bytes = insert.
#pragma once
#include <string>

#include "le.h"

namespace ps4pkg {

// The link from `retail` (the ELF of the player's SELF) to `target` (image2elf's output).
Bytes make_link(const Bytes& retail, const Bytes& target);

// The target again from `retail` and a link; throws when the retail ELF is not the one the link was made for
// (another version of the game) or the result does not come out exactly.
Bytes apply_link(const Bytes& retail, const Bytes& link);

}  // namespace ps4pkg
