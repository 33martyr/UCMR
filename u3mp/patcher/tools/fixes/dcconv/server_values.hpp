// dcconv/server_values.hpp: converter rule of dc-recipes (12 Dec 2026). A community server's net18.bin is the PS3
// 1.19 net.bin with the server's own changes (booster stats, rewards, timers, tunables, lists and the like); the game
// on PS3 runs with that file. The PC net.bin is built from the PS3 1.19 file and the PS4 game's own net.bin, so each
// value the server changed is written into the PC file's matching field, in the PS4 layout.
#pragma once
#include "dc.hpp"

#include <map>
#include <string>
#include <vector>

namespace u3 {

// what a server's file changed against the file it is made from
struct ServerChanges {
    std::map<uint64_t, uint8_t> bytes;   // offset in the base file -> the server's byte (data bytes only, never pointers)
    std::vector<uint32_t> changed;       // symbols whose data differ (sorted)
    std::vector<uint32_t> reshaped;      // symbols with an object of another size or pointer layout (sorted): not in bytes
};

// The objects both files reach from each symbol, walked side by side: an object is the span from its start to the
// next symbol value or pointer target. Objects of the same size with pointers at the same places are matched byte by
// byte and their pointers followed; any other pair marks the symbol reshaped (its bytes are left out). Symbols only one
// file has, or of another type, are reshaped too.
ServerChanges server_changes(const Dc &base, const Dc &server);

// what carry_server_values did, per symbol of ServerChanges::changed
struct CarryReport {
    size_t words = 0;                  // 4-byte words written into the PC file
    std::vector<uint32_t> carried;     // symbols written
    std::vector<uint32_t> already;     // symbols the PC file already holds as the server has them
    std::vector<uint32_t> skipped;     // symbols with a changed value that could not be placed exactly (not written)
    std::map<uint32_t, std::string> why;   // per skipped symbol: the first reason
};

// Writes the server's changed values into pc (a PS4 module made from base). Base and PC are walked side by side from
// each changed symbol, the k-th pointer of an object to the k-th pointer of its PC object. Inside an object each run of
// data between two pointers is aligned word by word: a PS3 word goes to the next PC word that holds it as a 32-bit
// value (swapped), as two 16-bit values (halves swapped) or as raw bytes, two PS3 words to one 64-bit value, and PC
// words left over must be zero (padding). A changed word is written only when every alignment of its run places it at
// the same PC bytes with the same result; a run the PC file does not hold as the base has it (the PS4 game changed it,
// or the PC file already has the server's value) is not written. A symbol is all or nothing: if one of its changed
// words cannot be placed, none is written.
CarryReport carry_server_values(Bytes &pc, const Dc &base, const ServerChanges &c);

// The weapon skin tables (long guns, pistols) of the PC net.bin as the PS3 file has them, row by row: the game sends a
// skin as its row number, so every console of a match needs the same rows in the same order, and a server can have more
// skins than the PS3 1.19 file. Returns the new file; the rows are new data at its end.
Bytes weapon_skin_tables(const Bytes &pc, const Dc &ps3);

}  // namespace u3
