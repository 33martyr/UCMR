// fakeself.cpp - the fake SELF. All numbers are big-endian. Layout of what is written:
//   0x00  file header (0x20): "SCE\0", header version, attribute 0x8000 (unsigned), kind 1 (SELF), an offset near the
//         end of the records, header size, size of the ELF
//   0x20  offsets (0x50): format 3, then where the identity record, the ELF header, the program headers, the section
//         headers, the segment table, the version record and the control records are, and the control records' size
//   0x70  identity record (0x20), copied
//   0x90  ELF header and program headers, as in the ELF
//         segment table: per program header {offset in this file, size, 1 = not compressed, 0, 0, 2 = plain for a
//         loaded segment / 0 for the others} (32 bytes)
//         version record, copied; control records, copied, the NPDRM record's check values in their keyless form
//   header size (a multiple of 0x80): the whole ELF, unchanged
#include "fakeself.h"

#include <cstring>
#include <stdexcept>

#include "sha1.h"

namespace ps3pkg {

namespace {

constexpr uint32_t MAGIC = 0x53434500;   // "SCE\0"
constexpr uint16_t UNSIGNED = 0x8000;
constexpr uint64_t FILE_HEADER = 0x20, OFFSETS = 0x50, IDENTITY = 0x20, ELF_HEADER = 0x40, PHDR = 56, SEGMENT = 32;
constexpr uint64_t RECORDS_MAX = 0x1000;   // far above any real version or control record block
constexpr uint32_t PT_LOAD = 1;

uint16_t r16(const Bytes &b, uint64_t o) { return (uint16_t)(b.at(o) << 8 | b.at(o + 1)); }
uint32_t r32(const Bytes &b, uint64_t o) { return (uint32_t)r16(b, o) << 16 | r16(b, o + 2); }
uint64_t r64(const Bytes &b, uint64_t o) { return (uint64_t)r32(b, o) << 32 | r32(b, o + 4); }
void w16(Bytes &b, uint64_t o, uint16_t v) { b.at(o) = (uint8_t)(v >> 8), b.at(o + 1) = (uint8_t)v; }
void w32(Bytes &b, uint64_t o, uint32_t v) { w16(b, o, (uint16_t)(v >> 16)), w16(b, o + 2, (uint16_t)v); }
void w64(Bytes &b, uint64_t o, uint64_t v) { w32(b, o, (uint32_t)(v >> 32)), w32(b, o + 4, (uint32_t)v); }
uint64_t up(uint64_t v, uint64_t a) { return (v + a - 1) / a * a; }

std::runtime_error bad(const std::string &what) { return std::runtime_error("the update's EBOOT.BIN cannot be used for the package's EBOOT: " + what); }

// a part of `b` that must lie inside it
Bytes part(const Bytes &b, uint64_t at, uint64_t size, const char *what) {
    if (at > b.size() || size > b.size() - at) throw bad(std::string(what) + " lies outside the file");
    return Bytes(b.begin() + at, b.begin() + at + size);
}

}  // namespace

bool is_self(const Bytes &f) { return f.size() >= FILE_HEADER + OFFSETS && r32(f, 0) == MAGIC && r16(f, 10) == 1; }
bool is_fake_self(const Bytes &f) { return is_self(f) && (r16(f, 8) & UNSIGNED) != 0; }

Bytes make_fake_self(const Bytes &elf, const Bytes &self) {
    if (!is_self(self)) throw bad("it is not a SELF");
    if (elf.size() < ELF_HEADER || r32(elf, 0) != 0x7F454C46) throw std::runtime_error("the patched EBOOT is not an ELF");
    const uint64_t phoff = r64(elf, 0x20), shoff = r64(elf, 0x28);
    const uint16_t phnum = r16(elf, 0x38);
    if (r16(elf, 0x36) != PHDR || phoff > elf.size() || phnum * PHDR > elf.size() - phoff) throw std::runtime_error("the patched EBOOT's program headers are damaged");

    // the records of the player's own SELF
    const uint64_t s_identity = r64(self, 0x28), s_version = r64(self, 0x50), s_control = r64(self, 0x58), s_control_size = r64(self, 0x60);
    if (s_control_size == 0 || s_control_size > RECORDS_MAX) throw bad("it has no control records");
    const Bytes identity = part(self, s_identity, IDENTITY, "the identity record");
    const Bytes control = part(self, s_control, s_control_size, "the control records");
    Bytes version;   // from its offset up to the control records, which follow it
    if (s_version != 0) {
        if (s_version >= s_control || s_control - s_version > RECORDS_MAX) throw bad("its version record is not where expected");
        version = part(self, s_version, s_control - s_version, "the version record");
    }

    const uint64_t at_identity = FILE_HEADER + OFFSETS, at_elf = at_identity + IDENTITY, at_ph = at_elf + ELF_HEADER;
    const uint64_t at_segments = up(at_ph + phnum * PHDR, 16);
    const uint64_t at_version = up(at_segments + phnum * SEGMENT, 16);
    const uint64_t at_control = up(at_version + version.size(), 16);
    const uint64_t records_end = at_control + control.size();
    const uint64_t header_size = up(records_end, 0x80);

    Bytes out(header_size + elf.size());
    w32(out, 0, MAGIC);
    w32(out, 4, r32(self, 4));              // the header version of the player's file
    w16(out, 8, UNSIGNED);
    w16(out, 10, 1);
    w32(out, 12, (uint32_t)(records_end - 0x10));
    w64(out, 16, header_size);
    w64(out, 24, elf.size());
    w64(out, 0x20, 3);
    w64(out, 0x28, at_identity);
    w64(out, 0x30, at_elf);
    w64(out, 0x38, at_ph);
    w64(out, 0x40, shoff ? header_size + shoff : 0);
    w64(out, 0x48, at_segments);
    w64(out, 0x50, version.empty() ? 0 : at_version);
    w64(out, 0x58, at_control);
    w64(out, 0x60, control.size());
    std::memcpy(out.data() + at_identity, identity.data(), identity.size());
    std::memcpy(out.data() + at_elf, elf.data(), ELF_HEADER);
    std::memcpy(out.data() + at_ph, elf.data() + phoff, phnum * PHDR);
    for (uint16_t i = 0; i < phnum; ++i) {
        const uint64_t p = phoff + i * PHDR, s = at_segments + i * SEGMENT;
        w64(out, s, header_size + r64(elf, p + 8));
        w64(out, s + 8, r64(elf, p + 32));
        w32(out, s + 16, 1);
        w32(out, s + 28, r32(elf, p) == PT_LOAD ? 2 : 0);
    }
    if (!version.empty()) std::memcpy(out.data() + at_version, version.data(), version.size());
    std::memcpy(out.data() + at_control, control.data(), control.size());
    std::memcpy(out.data() + header_size, elf.data(), elf.size());

    // The NPDRM record (control record kind 3). In a signed SELF its three 16-byte check values are made with keys; a
    // fake SELF carries the keyless form that goes with the debug attribute, and a console answers the signed form in
    // a fake SELF with error 80029534 (licence key). Keyless form: the first value is a digest of the file, the second
    // is its complement, and the third is the second XORed with 0xAA and with the licence key of unsigned programs,
    // which is fifteen zero bytes and a one. Content id, licence kind and program kind stay the player's file's.
    for (uint64_t c = at_control; c + 16 <= records_end;) {
        const uint32_t kind = r32(out, c), size = r32(out, c + 4);
        if (size < 16 || size > records_end - c) break;
        if (kind == 3 && size >= 16 + 0x70) {
            const uint64_t digest = c + 16 + 0x40, complement = digest + 16, licence = digest + 32;
            std::memset(out.data() + digest, 0, 48);
            const auto h = sha1(out.data(), out.size());
            for (int i = 0; i < 16; ++i) {
                out[digest + i] = h[i];
                out[complement + i] = (uint8_t)~h[i];
                out[licence + i] = (uint8_t)(~h[i] ^ 0xAA ^ (i == 15 ? 1 : 0));
            }
        }
        c += size;
    }
    return out;
}

Bytes elf_of_fake_self(const Bytes &f) {
    if (!is_fake_self(f)) throw std::runtime_error("not a fake SELF");
    const uint64_t header_size = r64(f, 16), size = r64(f, 24);
    if (header_size > f.size() || size > f.size() - header_size) throw std::runtime_error("the fake SELF's sizes lie outside the file");
    return Bytes(f.begin() + header_size, f.begin() + header_size + size);
}

}  // namespace ps3pkg
