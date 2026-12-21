// fakeself.h - the patched ELF put into a PS3 SELF container of the unsigned ("fake signed", debug) kind, so the
// package's EBOOT.BIN is a SELF and not a bare ELF. A console starts only SELF files: a bare ELF as EBOOT.BIN ends in
// error 80010017 (program authentication fail). In a fake SELF nothing is encrypted and nothing is signed, so no key
// is needed and none is in here; its header says so with the debug attribute (0x8000). Custom firmware that runs
// unsigned programs takes it, a console with Sony's own firmware does not. RPCS3 loads it like any SELF.
//
// What a console reads about the program (its identity record, the version record and the control records, among
// them the NPDRM record with the update's content id) is copied at make time from the player's own installed
// EBOOT.BIN, where those records are plain. Nothing of them is stored in this source.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace ps3pkg {

using Bytes = std::vector<uint8_t>;

bool is_self(const Bytes &file);        // starts with a SELF header
bool is_fake_self(const Bytes &file);   // ... of the unsigned kind (one this maker wrote)

// The ELF inside a fake SELF whose header records come from `self` (the installed update's EBOOT.BIN, signed or one of
// ours). Throws std::runtime_error when `self` is not a SELF whose records can be read.
Bytes make_fake_self(const Bytes &elf, const Bytes &self);

// The ELF a fake SELF carries (for the checks). Throws on anything else.
Bytes elf_of_fake_self(const Bytes &file);

}  // namespace ps3pkg
