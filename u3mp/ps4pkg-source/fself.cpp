// fself.cpp - fake-signed SELF writer (format summary in fself.h).
#include "fself.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#include "sha256.h"

namespace ps4pkg {
namespace {

const uint32_t PT_LOAD = 1, PT_SCE_DYNLIBDATA = 0x61000000, PT_SCE_RELRO = 0x61000010, PT_SCE_COMMENT = 0x6fffff00,
               PT_SCE_VERSION = 0x6fffff01;
const uint64_t BLOCK = 0x4000;  // data entries are split into 16 KiB blocks
const uint64_t PROP_SIGNED = 1ull << 2, PROP_HAS_BLOCKS = 1ull << 11, PROP_HAS_DIGESTS = 1ull << 16;

// Property word for a SELF entry pointing at `index` (a partner entry or a program header).
uint64_t props_index(uint64_t index) { return (index & 0xffff) << 20; }

// Output buffer with "write at offset" semantics (gaps are zero, later writes replace earlier bytes).
struct Out {
    Bytes b;
    uint64_t pos = 0;
    void at(uint64_t p) { pos = p; }
    void bytes(const uint8_t* p, size_t n) {
        if (b.size() < pos + n) b.resize(pos + n);
        if (n) std::memcpy(b.data() + pos, p, n);
        pos += n;
    }
    void bytes(const Bytes& v) { bytes(v.data(), v.size()); }
    void zeros(size_t n) { Bytes z(n, 0); bytes(z); }
    template <typename T> void le(T v) { uint8_t t[sizeof(T)]; for (size_t i = 0; i < sizeof(T); i++) t[i] = uint8_t(uint64_t(v) >> (8 * i)); bytes(t, sizeof(T)); }
};

struct Entry { uint64_t props, offset, size; Bytes data; };

}  // namespace

std::optional<uint64_t> parse_ptype(const std::string& in) {
    std::string s;
    for (char c : in) if (!std::isspace((unsigned char)c)) s += char(std::tolower((unsigned char)c));
    static const std::pair<const char*, uint64_t> names[] = {
        {"fake", PTYPE_FAKE}, {"npdrm_exec", PTYPE_NPDRM_EXEC}, {"npdrm_dynlib", PTYPE_NPDRM_DYNLIB},
        {"system_exec", PTYPE_SYSTEM_EXEC}, {"system_dynlib", PTYPE_SYSTEM_DYNLIB}, {"host_kernel", PTYPE_HOST_KERNEL},
        {"secure_module", PTYPE_SECURE_MODULE}, {"secure_kernel", PTYPE_SECURE_KERNEL}};
    for (auto& n : names) if (s == n.first) return n.second;
    try {
        size_t used = 0;
        uint64_t v = std::stoull(s, &used, 0);
        if (used == s.size() && !s.empty()) return v;
    } catch (...) {}
    return std::nullopt;
}

Bytes make_fself(const Bytes& elf, const FselfOptions& opt) {
    // --- check the ELF header: 64-bit little-endian x86-64 executable or PS4 dynamic object
    if (elf.size() < 0x40 || std::memcmp(elf.data(), "\x7f" "ELF", 4) != 0) throw std::runtime_error("ELF: invalid magic");
    if (elf[4] != 2 || elf[5] != 1) throw std::runtime_error("ELF: unsupported class or data encoding");
    uint16_t e_type = rd16(elf, 0x10), machine = rd16(elf, 0x12);
    uint32_t e_version = rd32(elf, 0x14);
    uint64_t phoff = rd64(elf, 0x20);
    uint16_t ehsize = rd16(elf, 0x34), phentsize = rd16(elf, 0x36), phnum = rd16(elf, 0x38), shentsize = rd16(elf, 0x3a);
    if (machine != 0x3e || e_version != 1) throw std::runtime_error("ELF: unsupported machine type or version");
    if (phentsize != 56 || (shentsize > 0 && shentsize != 64)) throw std::runtime_error("ELF: unsupported header entry size");
    if (e_type != 0x2 && e_type != 0xfe00 && e_type != 0xfe10 && e_type != 0xfe18) throw std::runtime_error("ELF: unsupported type");

    // --- ELF header as stored in the SELF: ident bytes 9..14 cleared, ident version = e_version, no sections
    Bytes ehdr(elf.begin(), elf.begin() + 0x40);
    std::fill(ehdr.begin() + 9, ehdr.begin() + 15, 0);
    ehdr[6] = uint8_t(e_version);
    wr16(ehdr, 0x3c, 0);

    // --- program headers and the segments that become SELF entries
    struct Ph { uint32_t type; uint64_t off, filesz; Bytes raw; };
    std::vector<Ph> ph;
    std::optional<Bytes> version_data;
    std::vector<Entry> ents;
    for (uint16_t i = 0; i < phnum; i++) {
        uint64_t at = phoff + uint64_t(i) * 56;
        need(elf.size(), at, 56, "program header");
        Ph p{rd32(elf, at), rd64(elf, at + 8), rd64(elf, at + 32), Bytes(elf.begin() + at, elf.begin() + at + 56)};
        Bytes seg = p.filesz ? slice(elf, p.off, p.off + p.filesz) : Bytes{};
        if (p.type == PT_SCE_VERSION) version_data = seg;
        if (p.type == PT_LOAD || p.type == PT_SCE_RELRO || p.type == PT_SCE_DYNLIBDATA || p.type == PT_SCE_COMMENT) {
            uint64_t n = ents.size();
            ents.push_back({PROP_SIGNED | PROP_HAS_DIGESTS | props_index(n + 1), 0, align_up(p.filesz, BLOCK) / BLOCK * 32, {}});
            ents.push_back({PROP_SIGNED | PROP_HAS_BLOCKS | (2ull << 12) /* log2(16 KiB) - 12 */ | props_index(i), 0, p.filesz, seg});
            ents[n].data.assign(ents[n].size, 0);  // digests stay zero in a fake SELF
        }
        ph.push_back(std::move(p));
    }

    // --- sizes and entry offsets
    uint64_t n = ents.size();
    uint64_t elf_hdr = align_up(std::max<uint64_t>(ehsize, phoff + 56ull * phnum), 16);
    uint64_t header_size = 0x20 + n * 32 + elf_hdr + 0x40 /* ext info */ + 0x30 /* npdrm block */;
    uint64_t meta_size = n * 80 + 80 + 0x100;
    if (header_size > 0xffff || meta_size > 0xffff) throw std::runtime_error("SELF header too large");
    uint64_t off = header_size + meta_size;
    for (auto& e : ents) {
        e.offset = off;
        off = align_up(off + e.size, 16);
    }
    uint64_t file_size = off;

    // --- write everything in order
    Out o;
    o.bytes((const uint8_t*)"\x4f\x15\x3d\x1d", 4);
    o.le<uint8_t>(0); o.le<uint8_t>(1); o.le<uint8_t>(1); o.le<uint8_t>(0x12);  // version, mode, endian, attributes
    o.le<uint32_t>(0x101);
    o.le<uint16_t>(uint16_t(header_size));
    o.le<uint16_t>(uint16_t(meta_size));
    o.le<uint64_t>(file_size);
    o.le<uint16_t>(uint16_t(n));
    o.le<uint16_t>(0x22);  // flags: 0x2 | two signed blocks << 4
    o.zeros(4);
    for (auto& e : ents) { o.le<uint64_t>(e.props); o.le<uint64_t>(e.offset); o.le<uint64_t>(e.size); o.le<uint64_t>(e.size); }
    uint64_t elf_at = o.pos;
    o.bytes(ehdr);
    for (uint16_t i = 0; i < phnum; i++) { o.at(elf_at + phoff + uint64_t(i) * 56); o.bytes(ph[i].raw); }
    o.at(elf_at + elf_hdr);
    o.le<uint64_t>(opt.paid); o.le<uint64_t>(opt.ptype); o.le<uint64_t>(opt.app_version); o.le<uint64_t>(opt.fw_version);
    auto digest = sha256(elf.data(), elf.size());
    o.bytes(digest.data(), digest.size());
    o.le<uint16_t>(3);  // NPDRM control block: type 3, then zero content id and padding
    o.zeros(0x30 - 2);
    o.zeros(n * 80);    // meta blocks
    o.zeros(48); o.le<uint32_t>(0x10000); o.zeros(28);  // meta footer
    Bytes sig(0x100, 0);
    if (opt.auth_info) {
        const Bytes& a = *opt.auth_info;
        if (a.size() != 0x88) throw std::runtime_error("auth info must be 0x88 bytes");
        wr64(sig, 0, a.size());
        wr64(sig, 8, opt.paid);
        std::memcpy(sig.data() + 16, a.data() + 8, a.size() - 8);
    }
    o.bytes(sig);
    for (auto& e : ents) { o.at(e.offset); o.bytes(e.data); }
    if (version_data) o.bytes(*version_data);
    return o.b;
}

}  // namespace ps4pkg
