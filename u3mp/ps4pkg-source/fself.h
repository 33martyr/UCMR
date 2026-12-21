// fself.h - wrap a PS4 ELF into a fake-signed SELF (the format homebrew loaders accept unsigned).
//
// File layout written by make_fself():
//   0x00  SELF header: magic 4F 15 3D 1D, version 0, mode 1, endian 1, attributes 0x12,
//         u32 key type 0x101, u16 header size, u16 meta size, u64 file size, u16 entry count, u16 flags 0x22, 4 zero
//   0x20  entry table, two 32-byte entries {u64 properties, offset, file size, memory size} per stored segment:
//         a digest entry (signed, has digests, index = its partner entry) and a data entry (signed, 16 KiB blocks,
//         index = ELF program header). Stored segments: PT_LOAD, PT_SCE_RELRO, PT_SCE_DYNLIBDATA, PT_SCE_COMMENT.
//   then  the ELF header (bytes 9..14 zeroed, section count 0) and program headers, padded to 16
//   then  extended info {paid, program type, app version, fw version, SHA-256 of the whole ELF}
//         NPDRM control block (type 3, empty content id), one zero 80-byte meta block per entry,
//         an 80-byte meta footer (0x10000 at +48) and a 256-byte signature (zero, or built from auth info)
//   then  each entry's data at 16-byte aligned offsets (digest entries are zero, 32 bytes per 16 KiB block)
//   last  the PT_SCE_VERSION segment bytes, raw, right after the last entry's data
#pragma once
#include <cstdint>
#include <optional>
#include <string>

#include "le.h"

namespace ps4pkg {

enum : uint64_t {
    PTYPE_FAKE = 0x1, PTYPE_NPDRM_EXEC = 0x4, PTYPE_NPDRM_DYNLIB = 0x5, PTYPE_SYSTEM_EXEC = 0x8,
    PTYPE_SYSTEM_DYNLIB = 0x9, PTYPE_HOST_KERNEL = 0xC, PTYPE_SECURE_MODULE = 0xE, PTYPE_SECURE_KERNEL = 0xF
};

struct FselfOptions {
    uint64_t paid = 0x3100000000000001ull;  // program authentication id (the retail big3 value)
    uint64_t ptype = PTYPE_FAKE;
    uint64_t app_version = 0;
    uint64_t fw_version = 0;
    std::optional<Bytes> auth_info;  // 0x88 bytes; when set it goes into the signature area
};

// Builds the fake-signed SELF for `elf`; throws std::runtime_error if the ELF is not a supported PS4 ELF.
Bytes make_fself(const Bytes& elf, const FselfOptions& opt = {});

// Maps a program type name (fake, npdrm_exec, ...) or a number ("0x4") to its value; nothing if unknown.
std::optional<uint64_t> parse_ptype(const std::string& s);

}  // namespace ps4pkg
