// ps3elf.cpp - see ps3elf.h
#include "ps3elf.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <stdexcept>

namespace ps3pkg {

std::string hex32(uint32_t v) {
    char b[16];
    std::snprintf(b, sizeof b, "%08x", v);
    return b;
}

namespace {
std::string hex64(uint64_t v) {
    char b[24];
    std::snprintf(b, sizeof b, "0x%llx", (unsigned long long)v);
    return b;
}
uint64_t align_up(uint64_t v, uint64_t a) { return (v + a - 1) / a * a; }

Phdr read_phdr(const Bytes &b, uint64_t o) {
    Phdr p;
    p.type = be32(b, o);
    p.flags = be32(b, o + 4);
    p.offset = be64(b, o + 8);
    p.vaddr = be64(b, o + 16);
    p.paddr = be64(b, o + 24);
    p.filesz = be64(b, o + 32);
    p.memsz = be64(b, o + 40);
    p.align = be64(b, o + 48);
    return p;
}
void write_phdr(Bytes &b, uint64_t o, const Phdr &p) {
    put32(b, o, p.type);
    put32(b, o + 4, p.flags);
    put64(b, o + 8, p.offset);
    put64(b, o + 16, p.vaddr);
    put64(b, o + 24, p.paddr);
    put64(b, o + 32, p.filesz);
    put64(b, o + 40, p.memsz);
    put64(b, o + 48, p.align);
}

bool is_elf64_ppc(const Bytes &b) {
    return b.size() >= 0x40 && b[0] == 0x7f && b[1] == 'E' && b[2] == 'L' && b[3] == 'F' && b[4] == 2 && b[5] == 2 && be16(b, 0x12) == 0x15;
}

// instruction words
const uint32_t LI_R12_0 = 0x39800000, ORIS_R12 = 0x658c0000, LIS_R12 = 0x3d800000, LWZ_R12_R12 = 0x818c0000,
               MTCTR_R0 = 0x7c0903a6, BCTR = 0x4e800420, ORI_R12 = 0x618c0000, MTCTR_R12 = 0x7d8903a6, LI_R4 = 0x38800000;
}  // namespace

// ------------------------------------------------------------------------------------------ ELF
Elf Elf::parse(Bytes file, const std::string &what) {
    if (!is_elf64_ppc(file)) throw std::runtime_error(what + " is not a decrypted PS3 executable (ELF64 big-endian PowerPC)");
    Elf e;
    e.data = std::move(file);
    e.entry = be64(e.data, 0x18);
    e.phoff = be64(e.data, 0x20);
    e.shoff = be64(e.data, 0x28);
    e.shentsize = be16(e.data, 0x3a);
    e.shnum = be16(e.data, 0x3c);
    if (e.shnum && e.shoff + (uint64_t)e.shnum * e.shentsize > e.data.size()) throw std::runtime_error(what + ": damaged section headers");
    const uint16_t phentsize = be16(e.data, 0x36), phnum = be16(e.data, 0x38);
    if (phentsize != 56 || e.phoff + (uint64_t)phnum * 56 > e.data.size()) throw std::runtime_error(what + ": damaged program headers");
    for (uint16_t i = 0; i < phnum; ++i) {
        Phdr p = read_phdr(e.data, e.phoff + i * 56ull);
        if (p.type == PT_LOAD && p.filesz && p.offset + p.filesz > e.data.size()) throw std::runtime_error(what + ": a segment runs past the end of the file");
        e.ph.push_back(p);
    }
    return e;
}

int64_t Elf::off(uint64_t va, uint64_t n) const {
    for (const Phdr &p : ph)
        if (p.type == PT_LOAD && p.filesz && va >= p.vaddr && va + n <= p.vaddr + p.filesz) return (int64_t)(p.offset + (va - p.vaddr));
    return -1;
}

uint32_t Elf::u32(uint64_t va) const {
    const int64_t o = off(va, 4);
    if (o < 0) throw std::runtime_error("address " + hex64(va) + " is outside the executable's file data");
    return be32(data, (uint64_t)o);
}

std::vector<Import> read_imports(const Elf &e) {
    const Phdr *prx = nullptr;
    for (const Phdr &p : e.ph)
        if (p.type == PT_PRX_PARAM) prx = &p;
    if (!prx || prx->filesz < 0x20) throw std::runtime_error("the executable has no PRX parameter block (not a PS3 game executable)");
    if (be32(e.data, prx->offset + 4) != 0x1b434cec) throw std::runtime_error("the PRX parameter block has an unknown magic");
    const uint32_t start = be32(e.data, prx->offset + 0x18), end = be32(e.data, prx->offset + 0x1c);
    std::vector<Import> out;
    for (uint32_t s = start; s < end;) {
        const int64_t o = e.off(s, 0x2c);
        if (o < 0) throw std::runtime_error("a library stub entry is outside the file");
        const uint8_t size = e.data[(size_t)o];
        if (size < 0x2c) throw std::runtime_error("a library stub entry has a bad size");
        const uint16_t count = be16(e.data, (uint64_t)o + 6);
        const uint32_t name = be32(e.data, (uint64_t)o + 0x10), nids = be32(e.data, (uint64_t)o + 0x14),
                       slots = be32(e.data, (uint64_t)o + 0x18);
        std::string lib;
        if (const int64_t n = e.off(name); n >= 0)
            for (size_t i = (size_t)n; i < e.data.size() && e.data[i] && lib.size() < 64; ++i) lib += (char)e.data[i];
        for (uint16_t i = 0; i < count; ++i) {
            Import im;
            im.lib = lib;
            im.nid = e.u32(nids + i * 4u);
            im.slot = slots + i * 4u;
            out.push_back(im);
        }
        s += size;
    }
    return out;
}

std::map<uint32_t, std::vector<uint32_t>> find_stubs(const Elf &e) {
    std::map<uint32_t, std::vector<uint32_t>> out;
    for (const Phdr &p : e.ph) {
        if (p.type != PT_LOAD || !(p.flags & 1) || p.filesz < 16) continue;
        const uint64_t words = p.filesz / 4;
        auto w = [&](uint64_t i) { return be32(e.data, p.offset + i * 4); };
        for (uint64_t i = 0; i + 4 < words; ++i) {
            const uint32_t w0 = w(i);
            uint32_t hi, lo, after;
            if (w0 == LI_R12_0 && (w(i + 1) & 0xffff0000) == ORIS_R12 && (w(i + 2) & 0xffff0000) == LWZ_R12_R12) {
                hi = w(i + 1) & 0xffff, lo = w(i + 2) & 0xffff, after = (uint32_t)i + 3;
            } else if ((w0 & 0xffff0000) == LIS_R12 && (w(i + 1) & 0xffff0000) == LWZ_R12_R12) {
                hi = w0 & 0xffff, lo = w(i + 1) & 0xffff, after = (uint32_t)i + 2;
            } else {
                continue;
            }
            bool mtctr = false, bctr = false;
            for (uint64_t j = after; j < after + 6 && j < words; ++j) {
                if (w(j) == MTCTR_R0) mtctr = true;
                if (w(j) == BCTR) {
                    bctr = true;
                    break;
                }
            }
            if (!mtctr || !bctr) continue;
            const uint32_t slot = (hi << 16) + (uint32_t)(int32_t)(int16_t)lo;
            out[slot].push_back((uint32_t)(p.vaddr + i * 4));
        }
    }
    return out;
}

std::string compare_with_eboot(const Elf &e, const Bytes &b, bool &checked) {
    checked = false;
    uint64_t elf_off, ph_off;
    if (b.size() >= 0x40 && be32(b, 0) == 0x53434500) {   // "SCE\0": a SELF keeps the ELF and program headers plain
        elf_off = be64(b, 0x30);
        ph_off = be64(b, 0x38);
    } else if (is_elf64_ppc(b)) {
        elf_off = 0;
        ph_off = be64(b, 0x20);
    } else {
        return "";
    }
    if (elf_off + 0x40 > b.size()) return "";
    checked = true;
    if (be64(b, elf_off + 0x18) != e.entry) return "entry point " + hex64(be64(b, elf_off + 0x18)) + " vs " + hex64(e.entry);
    const uint16_t phnum = be16(b, elf_off + 0x38);
    if (phnum != e.ph.size()) return "program header count " + std::to_string(phnum) + " vs " + std::to_string(e.ph.size());
    if (ph_off + phnum * 56ull > b.size()) return "damaged program headers";
    for (size_t i = 0; i < e.ph.size(); ++i) {
        const Phdr &a = e.ph[i];
        if (a.empty_load()) continue;
        const Phdr o = read_phdr(b, ph_off + i * 56);
        if (o.type != a.type || o.vaddr != a.vaddr || o.filesz != a.filesz || o.memsz != a.memsz)
            return "segment " + std::to_string(i) + " (" + hex64(o.vaddr) + " size " + hex64(o.memsz) + " vs " + hex64(a.vaddr) + " size " +
                   hex64(a.memsz) + ")";
    }
    return "";
}

std::string layout_problems(const Elf &e) {
    std::string out;
    auto bad = [&](int rule, const std::string &what) { out += "rule " + std::to_string(rule) + ": " + what + "\n"; };
    uint64_t prev_off = 0, data_end = 0, prev_end_va = 0;
    bool seen_empty = false;
    for (size_t i = 0; i < e.ph.size(); ++i) {
        const Phdr &p = e.ph[i];
        if (p.type != PT_LOAD) continue;
        if (p.offset < prev_off) bad(1, "segment " + std::to_string(i) + " offset " + hex64(p.offset) + " < " + hex64(prev_off));
        prev_off = p.offset;
        if (p.empty_load()) {
            seen_empty = true;
            continue;
        }
        if (seen_empty) bad(2, "segment " + std::to_string(i) + " follows an empty PT_LOAD");
        if (p.vaddr < prev_end_va) bad(2, "segment " + std::to_string(i) + " at " + hex64(p.vaddr) + " is below / overlaps the previous one");
        prev_end_va = p.vaddr + p.memsz;
        data_end = std::max(data_end, p.offset + p.filesz);
        if (!(p.flags & 0x400000)) bad(5, "segment " + std::to_string(i) + " flags " + hex64(p.flags));
        if (p.align > 1 && p.offset % p.align != p.vaddr % p.align) bad(6, "segment " + std::to_string(i) + " offset / address alignment");
    }
    for (size_t i = 0; i < e.ph.size(); ++i)
        if (e.ph[i].empty_load() && e.ph[i].offset != data_end)
            bad(3, "empty segment " + std::to_string(i) + " offset " + hex64(e.ph[i].offset) + ", end of data " + hex64(data_end));
    if (data_end > e.shoff) bad(4, "segment data ends at " + hex64(data_end) + ", after the section headers at " + hex64(e.shoff));
    if (e.shoff + (uint64_t)e.shnum * e.shentsize != e.data.size()) bad(4, "the section header table does not end the file");
    for (size_t i = 0; i < e.ph.size(); ++i) {
        const Phdr &p = e.ph[i];
        if (p.type == PT_LOAD || p.type == 6 /* PT_PHDR */ || !p.memsz) continue;
        bool inside = false;
        for (const Phdr &l : e.ph)
            if (l.type == PT_LOAD && !l.empty_load() && p.vaddr >= l.vaddr && p.vaddr + p.memsz <= l.vaddr + l.memsz &&
                p.offset >= l.offset && p.offset + p.filesz <= l.offset + l.filesz)
                inside = true;
        if (!inside) bad(7, "segment " + std::to_string(i) + " (type " + hex32(p.type) + ") is not inside a loaded segment");
    }
    return out;
}

// ------------------------------------------------------------------------------------------ layer
Layer Layer::parse(const Bytes &file, const std::string &what) {
    Bytes flat;
    if (file.size() >= 8 && std::memcmp(file.data(), "UCMRNET1", 8) == 0) {
        flat = file;
    } else if (is_elf64_ppc(file)) {
        const Elf e = Elf::parse(file, what);
        uint64_t lo = UINT64_MAX, hi = 0;
        for (const Phdr &p : e.ph)
            if (p.type == PT_LOAD && p.filesz) lo = std::min(lo, p.vaddr), hi = std::max(hi, p.vaddr + p.filesz);
        if (lo >= hi || hi - lo > 64u << 20) throw std::runtime_error(what + ": no usable segments");
        flat.assign(hi - lo, 0);
        for (const Phdr &p : e.ph)
            if (p.type == PT_LOAD && p.filesz) std::copy_n(e.data.begin() + (ptrdiff_t)p.offset, p.filesz, flat.begin() + (ptrdiff_t)(p.vaddr - lo));
    } else {
        throw std::runtime_error(what + " is not a ps3net layer (ps3net.bin / ps3net.elf)");
    }
    if (flat.size() < 0x40 || std::memcmp(flat.data(), "UCMRNET1", 8) != 0) throw std::runtime_error(what + " has no layer header");
    if (be32(flat, 8) != 1) throw std::runtime_error(what + ": unknown layer format " + std::to_string(be32(flat, 8)));
    Layer l;
    uint32_t *f[] = {&l.base, &l.rx_end, &l.rw_start, &l.rw_file_end, &l.rw_end, &l.hooks_start, &l.hooks_end,
                     &l.rec_size, &l.imports, &l.imports_cap, &l.config, &l.config_size, &l.toc};
    for (size_t i = 0; i < sizeof f / sizeof f[0]; ++i) *f[i] = be32(flat, 0x0c + 4 * i);
    const bool ok = l.base % 0x10000 == 0 && l.rx_end > l.base && l.rw_start >= l.rx_end && l.rw_start % 0x10000 == 0 &&
                    l.rw_file_end >= l.rw_start && l.rw_end >= l.rw_file_end && l.rw_end < 0x80000000u && l.rec_size == 24 &&
                    l.hooks_start >= l.rw_start && l.hooks_end <= l.rw_file_end && l.hooks_start <= l.hooks_end &&
                    (l.hooks_end - l.hooks_start) % 24 == 0 && l.imports >= l.rw_start &&
                    l.imports + 8ull + 8ull * l.imports_cap <= l.rw_file_end && l.config >= l.rw_start &&
                    l.config + 46ull <= l.rw_file_end && l.config_size >= 46;
    if (!ok) throw std::runtime_error(what + ": inconsistent layer header");
    const uint64_t need = l.rw_file_end - l.base;
    if (flat.size() > need) flat.resize(need);
    if (flat.size() <= l.config + 46ull - l.base) throw std::runtime_error(what + " is cut short");
    flat.resize(need, 0);   // llvm-objcopy stops at the last byte; the header's end is 16-aligned
    l.image = std::move(flat);
    return l;
}

std::vector<HookRec> Layer::hooks() const {
    std::vector<HookRec> out;
    for (uint32_t a = hooks_start; a < hooks_end; a += rec_size) {
        HookRec h;
        h.addr = a;
        h.nid = u32(a);
        h.entry = u32(a + 4);
        out.push_back(h);
    }
    return out;
}

// ------------------------------------------------------------------------------------------ inject
namespace {
// lis rX,hi then, within the next `reach` instructions, ori rX,rX,lo: the usual way PowerPC code builds a 32-bit value.
std::vector<uint32_t> find_const32(const Elf &e, uint32_t value, uint64_t reach = 4) {
    std::vector<uint32_t> at;
    const uint32_t hi = value >> 16, lo = value & 0xffff;
    for (const Phdr &p : e.ph) {
        if (p.type != PT_LOAD || !(p.flags & 1) || p.filesz < 8) continue;
        const uint64_t words = p.filesz / 4;
        for (uint64_t i = 0; i + 1 < words; ++i) {
            const uint32_t w0 = be32(e.data, p.offset + i * 4);
            if ((w0 & 0xfc1fffff) != (0x3c000000u | hi)) continue;   // addis rX,0,hi
            const uint32_t rx = (w0 >> 21) & 31;
            for (uint64_t j = i + 1; j <= i + reach && j < words; ++j)
                if (be32(e.data, p.offset + j * 4) == (0x60000000u | rx << 21 | rx << 16 | lo)) {
                    at.push_back((uint32_t)(p.vaddr + i * 4));
                    break;
                }
        }
    }
    return at;
}
bool in_segment(const Elf &e, uint32_t va, uint32_t need_flags) {
    for (const Phdr &p : e.ph)
        if (p.type == PT_LOAD && p.filesz && (p.flags & need_flags) == need_flags && va >= p.vaddr && va + 4 <= p.vaddr + p.filesz)
            return true;
    return false;
}
// Addresses of the words in the non-executable segments that hold `value`.
std::vector<uint32_t> data_words(const Elf &e, uint32_t value) {
    std::vector<uint32_t> at;
    for (const Phdr &p : e.ph) {
        if (p.type != PT_LOAD || (p.flags & 1) || p.filesz < 4) continue;
        for (uint64_t i = 0; i + 4 <= p.filesz; i += 4)
            if (be32(e.data, p.offset + i) == value) at.push_back((uint32_t)(p.vaddr + i));
    }
    return at;
}
}  // namespace

uint32_t find_prompt_table(const Elf &e) {
    const uint32_t EV_OPTIONS = 0xfa872aa5, BLR = 0x4e800020, LI_R3_8 = 0x38600008;
    for (uint32_t a : find_const32(e, EV_OPTIONS)) {
        uint32_t start = a;   // the function start: just after the previous blr, a few instructions up
        for (int k = 0; k < 16 && in_segment(e, start - 4, 1) && e.u32(start - 4) != BLR; ++k) start -= 4;
        if (!in_segment(e, start - 4, 1) || e.u32(start - 4) != BLR) continue;
        for (uint32_t opd : data_words(e, start)) {
            const uint32_t toc = e.u32(opd + 4);
            for (uint32_t slot : data_words(e, opd)) {
                const uint32_t table = slot - 0x68;
                if (!in_segment(e, table, 2) || !in_segment(e, slot, 2)) continue;
                bool ok = true;
                for (uint32_t off : {0x1cu, 0x20u, 0x30u}) {
                    const uint32_t d = in_segment(e, table + off, 0) ? e.u32(table + off) : 0;
                    ok = ok && d && in_segment(e, d + 4, 0) && in_segment(e, e.u32(d), 1) && e.u32(d + 4) == toc;
                }
                // the button method answers the Square button (8) for the first prompt: li r3,8 near its start
                bool square = false;
                if (ok)
                    for (uint32_t i = 0, f = e.u32(e.u32(table + 0x30)); i < 8 && in_segment(e, f + 4 * i, 1); ++i)
                        square = square || e.u32(f + 4 * i) == LI_R3_8;
                if (ok && square) return table;
            }
        }
    }
    return 0;
}

uint32_t find_help_bar(const Elf &e) {
    const uint32_t CREDITS_TEXT = 0x2a6891c3, TEXT_SLOT = 7, SLOTS[4] = {6, 7, 10, 20};
    try {
        if (!in_segment(e, (uint32_t)e.entry + 4, 0)) return 0;
        const uint32_t toc = e.u32(e.entry + 4);   // the game's TOC: the one in the entry point's descriptor
        auto is_opd = [&](uint32_t d) { return in_segment(e, d, 0) && in_segment(e, d + 4, 0) && e.u32(d + 4) == toc; };
        uint32_t found = 0;
        int count = 0;
        for (uint32_t a : find_const32(e, CREDITS_TEXT, 8)) {
            // the function: the nearest address above that a descriptor with the game's TOC points at
            std::vector<uint32_t> opds;
            for (uint32_t start = a; opds.empty() && start + 0x80 > a && in_segment(e, start, 1); start -= 4)
                for (uint32_t opd : data_words(e, start))
                    if (is_opd(opd)) opds.push_back(opd);
            for (uint32_t opd : opds) {
                for (uint32_t slot : data_words(e, opd)) {
                    const uint32_t table = slot - 4 * TEXT_SLOT;
                    bool ok = in_segment(e, table, 2) && in_segment(e, table + 4 * 20, 2);
                    for (uint32_t s : SLOTS) ok = ok && is_opd(e.u32(table + 4 * s));
                    if (ok && table != found) {
                        found = table;
                        ++count;
                    }
                }
            }
        }
        return count == 1 ? found : 0;
    } catch (const std::exception &) {
    }
    return 0;
}

std::vector<uint32_t> find_download_branches(const Elf &e) {
    // lbz r0,flag(rX); cmpwi cr7,r0,0; beq cr7,...: the test of the flag at `at`; 0 = none, else the lbz
    const auto test = [&](uint32_t at) -> uint32_t {
        const uint32_t load = e.u32(at);
        return (load >> 21) == (34u << 5) && e.u32(at + 4) == 0x2f800000 && (e.u32(at + 8) >> 16) == 0x419e ? load : 0;
    };
    std::vector<uint32_t> texts, maps, all;
    uint32_t flag = 0;
    const auto each = [&](auto look) {
        for (const Phdr &p : e.ph)
            if (p.type == PT_LOAD && (p.flags & 1) && p.filesz >= 128)
                for (uint64_t i = 0; i + 128 <= p.filesz; i += 4)
                    if (test((uint32_t)(p.vaddr + i))) look((uint32_t)(p.vaddr + i));
    };
    // the texts: two folders 2048 bytes apart in one record, the downloaded ones first
    each([&](uint32_t at) {
        const uint32_t first = e.u32(at + 16), second = e.u32(at + 28);
        if ((first >> 26) != 14 || (second >> 26) != 14 || (e.u32(at + 20) >> 26) != 18) return;   // addi, addi, b
        if ((first & 0xffff) != 1168 || (second & 0xffff) != 1168 + 2048) return;
        texts.push_back(at + 8);
        flag = e.u32(at) & 0xffff;
    });
    // the map changes: the same flag, then the name of their table
    each([&](uint32_t at) {
        if ((e.u32(at) & 0xffff) != flag) return;
        bool high = false, low = false;
        for (uint32_t k = 3; k < 16; ++k) {
            high = high || e.u32(at + 4 * k) == 0x3c604e45;
            low = low || e.u32(at + 4 * k) == 0x6063f19f;
        }
        if (high && low) maps.push_back(at + 8);
    });
    if (texts.size() != 1 || maps.size() != 2)
        throw std::runtime_error("the places that use the game's downloads were not found (is this The Last of Us 1.11?)");
    all = maps;
    all.push_back(texts[0]);
    return all;
}

FriendList find_friend_list(const Elf &e) {
    const uint32_t COUNT_NID = 0xafef640d;   // sceNpBasicGetFriendListEntryCount
    const uint32_t LI_R4_100 = 0x38800064, LI_R5_50 = 0x38a00032;
    FriendList none;
    try {
        std::vector<uint32_t> count_stubs;
        const auto stubs = find_stubs(e);
        for (const Import &im : read_imports(e)) {
            if (im.nid != COUNT_NID) continue;
            const auto it = stubs.find(im.slot);
            if (it != stubs.end()) count_stubs.insert(count_stubs.end(), it->second.begin(), it->second.end());
        }
        if (count_stubs.empty()) return none;
        const auto code = [&](uint32_t va) { return in_segment(e, va, 1); };
        const auto call = [&](uint32_t at) -> uint32_t {   // the target of a bl at `at`, else 0
            if (!code(at)) return 0;
            const uint32_t w = e.u32(at);
            if ((w & 0xfc000003) != 0x48000001) return 0;
            int32_t d = (int32_t)(w & 0x03fffffc);
            if (d & 0x02000000) d -= 0x04000000;
            return at + (uint32_t)d;
        };
        uint32_t found = 0, made = 0;
        int count = 0;
        for (const Phdr &p : e.ph) {
            if (p.type != PT_LOAD || !(p.flags & 1) || p.filesz < 8) continue;
            for (uint64_t i = 0; i + 4 <= p.filesz; i += 4) {
                if (be32(e.data, p.offset + i) != LI_R4_100) continue;
                const uint32_t a = (uint32_t)(p.vaddr + i);
                // the players met list's size is set for the same call
                bool fifty = false;
                for (int32_t k : {-8, -4, 4}) fifty = fifty || (code(a + (uint32_t)k) && e.u32(a + (uint32_t)k) == LI_R5_50);
                if (!fifty) continue;
                uint32_t make = call(a + 4);
                if (!make) make = call(a + 8);
                if (!make || !code(make) || !code(make + 4 * 15)) continue;
                // the function called keeps its second argument as the list's size: object + 4
                uint32_t holds = 1u << 4;   // registers that hold the argument
                bool keeps = false;
                for (uint32_t k = 0; k < 16 && !keeps; ++k) {
                    const uint32_t w = e.u32(make + 4 * k);
                    if ((w & 0xffe0ffff) == 0x7c802378) holds |= 1u << ((w >> 16) & 31);                    // mr rX,r4
                    keeps = (w & 0xfc1fffff) == 0x90030004 && (holds >> ((w >> 21) & 31) & 1);              // stw rX,4(r3)
                }
                if (!keeps) continue;
                // and the function that reads the friend list from the console lies beside it
                bool reads = false;
                for (uint32_t at = make - 0x400; at < make + 0x400 && !reads; at += 4) {
                    const uint32_t t = call(at);
                    reads = t && std::find(count_stubs.begin(), count_stubs.end(), t) != count_stubs.end();
                }
                if (reads && a != found) {
                    found = a;
                    made = make;
                    ++count;
                }
            }
        }
        if (count != 1) return none;
        // the size of one friend: what the function multiplies the list's size by
        uint32_t entry = 0;
        for (uint32_t k = 0; k < 48 && !entry && code(made + 4 * k); ++k)
            if ((e.u32(made + 4 * k) >> 26) == 7) entry = e.u32(made + 4 * k) & 0xffff;   // mulli
        if (!entry) return none;
        // the picker: the one unsigned compare with 100, followed by a branch on "greater", near a multiply by that size
        uint32_t picker = 0;
        int pickers = 0;
        for (const Phdr &p : e.ph) {
            if (p.type != PT_LOAD || !(p.flags & 1) || p.filesz < 8) continue;
            const uint64_t words = p.filesz / 4;
            for (uint64_t i = 0; i < words; ++i) {
                const uint32_t w = be32(e.data, p.offset + i * 4);
                if ((w & 0xfc20ffff) != 0x28000064) continue;   // cmplwi crN,rX,100
                const uint32_t greater = ((w >> 23) & 7) * 4 + 1;
                bool branch = false, size = false;
                for (uint64_t j = i + 1; j <= i + 2 && j < words; ++j) {
                    const uint32_t b = be32(e.data, p.offset + j * 4);
                    branch = branch || ((b >> 26) == 16 && ((b >> 21) & 31) == 12 && ((b >> 16) & 31) == greater);
                }
                for (uint64_t j = i > 32 ? i - 32 : 0; j <= i + 32 && j < words; ++j) {
                    const uint32_t m = be32(e.data, p.offset + j * 4);
                    size = size || ((m >> 26) == 7 && (m & 0xffff) == entry);
                }
                if (branch && size) {
                    picker = (uint32_t)(p.vaddr + i * 4);
                    ++pickers;
                }
            }
        }
        if (pickers != 1) return none;
        FriendList f;
        f.capacity = found;
        f.picker = picker;
        f.entry_size = entry;
        return f;
    } catch (const std::exception &) {
    }
    return none;
}

MenuPage find_menu_page(const Elf &e, int game) {
    // string ids of the menu data's page table and of the Options page; instruction words
    const uint32_t PAGE_TABLE = 0x74ffceeb, OPTIONS_PAGE = 0xc7597732, BLR = 0x4e800020, BCTRL = 0x4e800421;
    // what the layer assumes about the menu (ppu/page.cpp for U3, ppu/page_u2.cpp for U2): page record and widget
    // record sizes, the page and title object sizes, the page list's slots, the menu object's page list, page count,
    // page table and open-page depth, the plain title's method count and its text method's slot
    const bool u2 = game == 2;
    const uint32_t PAGE_RECORD = u2 ? 68 : 76, WIDGET_RECORD = 72, PAGE_OBJECT = u2 ? 224 : 220, TITLE_OBJECT = u2 ? 44 : 12,
                   MAX_PAGES = u2 ? 90 : 141, M_PAGES = u2 ? 720 : 752, M_PAGE_COUNT = u2 ? 1080 : 1316,
                   M_TABLE = u2 ? 2516 : 3360, M_DEPTH = u2 ? 1456 : 1896, TITLE_METHODS = u2 ? 22 : 28,
                   TITLE_TEXT = u2 ? 4 : 5;
    const MenuPage none;
    try {
        MenuPage m;
        auto code = [&](uint32_t va) { return in_segment(e, va, 1) ? e.u32(va) : 0; };
        auto is_bl = [](uint32_t w) { return (w & 0xfc000003) == 0x48000001; };
        auto target = [](uint32_t va, uint32_t w) {
            int32_t d = (int32_t)(w & 0x03fffffc);
            if (d & 0x02000000) d -= 0x04000000;
            return va + (uint32_t)d;
        };
        auto simm = [](uint32_t w) { return (uint32_t)(int32_t)(int16_t)(w & 0xffff); };
        auto li = [](uint32_t reg, uint32_t v) { return 0x38000000u | reg << 21 | v; };
        m.toc = e.u32(e.entry + 4);
        auto descriptor = [&](uint32_t d) {   // {code, the game's TOC}
            return d && in_segment(e, d, 0) && in_segment(e, d + 4, 0) && in_segment(e, e.u32(d), 1) && e.u32(d + 4) == m.toc;
        };

        // the page builder: [start, end) around the page table's string id
        uint32_t start = 0, end = 0;
        for (uint32_t a : find_const32(e, PAGE_TABLE)) {
            uint32_t s = a;
            if (u2) {   // U2: from the function's frame set-up (stdu r1,-N(r1)); the code above it may end in a branch
                for (int k = 0; k < 128 && code(s) && (code(s) & 0xffff0003) != 0xf8210001; ++k) s -= 4;
                if ((code(s) & 0xffff0003) != 0xf8210001) continue;
            } else {
                for (int k = 0; k < 128 && code(s - 4) && code(s - 4) != BLR; ++k) s -= 4;
                if (code(s - 4) != BLR) continue;
            }
            uint32_t t = a;
            for (int k = 0; k < 4096 && code(t) && code(t) != BLR; ++k) t += 4;
            if (code(t) != BLR) continue;
            start = s;
            end = t;
            break;
        }
        if (!start) return none;
        auto has = [&](uint32_t mask, uint32_t word) {
            for (uint32_t a = start; a < end; a += 4)
                if ((e.u32(a) & mask) == word) return true;
            return false;
        };
        auto step = [&](uint32_t size) {   // U3: mulli rX,rY,size; U2: addi rX,rX,size (its loops step through records)
            for (uint32_t a = start; a < end; a += 4) {
                const uint32_t w = e.u32(a);
                if (!u2 && (w & 0xfc00ffff) == (0x1c000000u | size)) return true;
                if (u2 && (w & 0xfc00ffff) == (0x38000000u | size) && ((w >> 21) & 31) == ((w >> 16) & 31)) return true;
            }
            return false;
        };
        if (!has(0xfc00ffff, 0x80000000u | M_PAGE_COUNT) || !has(0xfc00ffff, 0x38000000u | M_PAGES) ||   // lwz, addi
            !has(0xffe0ffff, 0x90600000u | M_TABLE) || !has(0xfc00ffff, 0x90000000u | M_DEPTH) ||       // stw r3, stw
            !step(PAGE_RECORD) || !step(WIDGET_RECORD))
            return none;
        uint32_t pool = 0, first_call = 0, last_call = 0;
        for (uint32_t a = start; a < end; a += 4) {
            const uint32_t w = e.u32(a);
            if (!pool && (w & 0xffff0000) == 0x83c20000) pool = e.u32(m.toc + simm(w));   // lwz r30,X(r2)
            if (!is_bl(w)) continue;
            if (!first_call) first_call = a;
            last_call = a;
        }
        if (!pool || !first_call || first_call == last_call) return none;
        m.mem_push = target(first_call, e.u32(first_call));
        m.mem_pop = target(last_call, e.u32(last_call));
        if (u2) {   // U2 enters the memory context through a small function: the context's pool, then the push
            const uint32_t w = m.mem_push;
            uint32_t calls = 0;
            m.mem_push = 0;
            for (uint32_t b = w; b < w + 4 * 32 && code(b) && code(b) != BLR; b += 4)
                if (is_bl(code(b)) && ++calls == 2) m.mem_push = target(b, code(b));
            if (!m.mem_push) return none;
        }
        bool context = u2;   // U2: the layer pushes its own pool, so it needs no context number
        for (uint32_t a = start; !u2 && a < first_call; a += 4)
            if ((e.u32(a) & 0xffff0000) == li(0, 0)) {   // li r0,N: the memory context's number
                m.mem_context = e.u32(a) & 0xffff;
                context = true;
            }
        if (!context) return none;
        // a new title: li r3,12 / bl allocator / ... lwz rX,D(r30) (its method table); U2: li r3,44, the call up to
        // three instructions later
        uint32_t a = start, call = 0;
        for (; a < end && !call; a += 4)
            if (e.u32(a) == li(3, TITLE_OBJECT))
                for (uint32_t k = 1; k <= (u2 ? 3u : 1u) && !call; ++k)
                    if (is_bl(code(a + 4 * k))) call = a + 4 * k;
        if (!call) return none;
        a = call - 4;
        m.alloc = target(call, e.u32(call));
        for (uint32_t b = a + 8; b < a + 40 && b < end && !m.title_vt; b += 4)
            if ((e.u32(b) & 0xfc1f0000) == 0x801e0000) m.title_vt = e.u32(pool + simm(e.u32(b)));
        auto title_table = [&](uint32_t t) {   // TITLE_METHODS descriptors, then nothing; the text method reads the id
            if (!t || !in_segment(e, t + 4 * TITLE_METHODS, 0) || e.u32(t + 4 * TITLE_METHODS)) return false;
            for (uint32_t i = 0; i < TITLE_METHODS; ++i)
                if (!descriptor(e.u32(t + 4 * i))) return false;
            for (uint32_t i = 0, f = e.u32(e.u32(t + 4 * TITLE_TEXT)); i < 8; ++i)
                if (code(f + 4 * i) == 0x80830004) return true;   // lwz r4,4(r3)
            return false;
        };
        // U2 loads the table once, before its loop: the first table constant in the builder that has that shape
        for (uint32_t b = start; u2 && b < end && !title_table(m.title_vt); b += 4)
            if ((e.u32(b) & 0xfc1f0000) == 0x801e0000 && in_segment(e, pool + simm(e.u32(b)), 0))
                m.title_vt = e.u32(pool + simm(e.u32(b)));
        // a new page: li r3,220 / bl allocator, then the calls "page object", "page takes its record", "widget from
        // a widget record", "page takes a widget"
        for (; a < end; a += 4)
            if (e.u32(a) == li(3, PAGE_OBJECT)) break;
        uint32_t calls[5] = {}, n = 0;
        for (uint32_t b = a; b < a + 4 * 48 && b < end && n < 5; b += 4)
            if (is_bl(e.u32(b))) calls[n++] = target(b, e.u32(b));
        if (n < 5 || calls[0] != m.alloc) return none;
        m.page_init = calls[1];
        m.page_record = calls[2];
        m.widget_make = calls[3];
        m.page_add = calls[4];
        // the plain title's method table
        if (!title_table(m.title_vt)) return none;

        // "show page": the call after the Options page's string id; it walks the page list's 141 slots
        for (uint32_t s : find_const32(e, OPTIONS_PAGE)) {
            for (uint32_t b = s + 4; b < s + 4 * 16 && !m.show_page; b += 4)
                if (is_bl(code(b))) m.show_page = target(b, e.u32(b));
            if (m.show_page) break;
        }
        if (u2) {
            // U2 builds no Options page id in code: of the functions that walk the page list (li rX,90 in their
            // set-up, a load from the page list soon after), the one most calls go to
            std::map<uint32_t, int> calls;
            for (const Phdr &p : e.ph) {
                if (p.type != PT_LOAD || !(p.flags & 1)) continue;
                for (uint64_t i = 0; i + 4 * 24 <= p.filesz; i += 4) {
                    if ((be32(e.data, p.offset + i) & 0xffff0003) != 0xf8210001) continue;   // stdu r1,-N(r1)
                    bool walk = false, load = false;
                    for (uint64_t j = 1; j < 24; ++j) {
                        const uint32_t w = be32(e.data, p.offset + i + 4 * j);
                        walk = walk || (j < 8 && (w & 0xfc1fffff) == li(0, MAX_PAGES));
                        load = load || (w & 0xfc00ffff) == (0x80000000u | M_PAGES);   // lwz rX,M_PAGES(rY)
                    }
                    if (walk && load) calls[(uint32_t)(p.vaddr + i)] = 0;
                }
            }
            for (const Phdr &p : e.ph) {
                if (p.type != PT_LOAD || !(p.flags & 1)) continue;
                for (uint64_t i = 0; i + 4 <= p.filesz; i += 4) {
                    const uint32_t va = (uint32_t)(p.vaddr + i), w = be32(e.data, p.offset + i);
                    if (is_bl(w))
                        if (auto it = calls.find(target(va, w)); it != calls.end()) ++it->second;
                }
            }
            int most = 0, ties = 0;
            for (const auto &[f, n2] : calls)
                if (n2 > most) {
                    most = n2;
                    ties = 0;
                    m.show_page = f;
                } else if (n2 == most) {
                    ++ties;
                }
            if (!most || ties) return none;
        }
        bool slots = false;
        for (uint32_t i = 0; m.show_page && i < 8; ++i)   // li r0,N (U3); U2 any register
            slots = slots || (u2 ? (code(m.show_page + 4 * i) & 0xfc1fffff) : code(m.show_page + 4 * i)) == li(0, MAX_PAGES);
        if (!slots) return none;
        // the menu object: what most callers of "show page" load into r3 from their constant pool
        std::map<uint32_t, int> votes;
        uint32_t entry_id = 0, entry_ids = 0;
        for (const Phdr &p : e.ph) {
            if (p.type != PT_LOAD || !(p.flags & 1)) continue;
            for (uint64_t i = 0; i + 4 <= p.filesz; i += 4) {
                const uint32_t va = (uint32_t)(p.vaddr + i), w = be32(e.data, p.offset + i);
                if (is_bl(w) && target(va, w) == m.show_page) {
                    uint32_t load = 0;
                    for (uint32_t b = va - 4; b >= va - 32 && !load; b -= 4)
                        if ((code(b) & 0xffff0000) == 0x807e0000) load = code(b);   // lwz r3,D(r30)
                    for (uint32_t b = va - 4, k = 0; load && k < 2048 && code(b) && code(b) != BLR; b -= 4, ++k)
                        if ((code(b) & 0xffff0000) == 0x83c20000) {
                            const uint32_t slot = e.u32(m.toc + simm(code(b))) + simm(load);
                            if (in_segment(e, slot, 0)) ++votes[e.u32(slot)];
                            break;
                        }
                }
                // the list sources' dispatcher: lwz rX,116(r3), then lwz rY,0(rY) / cmpwi cr7,rY,N (several), then
                // a call through a descriptor
                if ((w & 0xfc1fffff) == 0x80030074) {
                    for (uint32_t b = va + 4; b < va + 40; b += 4) {
                        const uint32_t l = code(b), ry = (l >> 21) & 31, c = code(b + 4);
                        if ((l & 0xfc00ffff) != 0x80000000 || ((l >> 16) & 31) != ry) continue;
                        if ((c & 0xffff0000) != (0x2f800000u | ry << 16) || (c & 0xffff) >= 0x400) continue;
                        int compares = 0;
                        bool call = false;
                        for (uint32_t d = b + 4; d < b + 4 * 12; d += 4) compares += (code(d) & 0xffff0000) == (0x2f800000u | ry << 16);
                        for (uint32_t d = b; d < b + 4 * 48 && code(d) != BLR; d += 4) call = call || code(d) == BCTRL;
                        if (compares >= 3 && call && entry_id != (c & 0xffff)) {
                            entry_id = c & 0xffff;
                            ++entry_ids;
                        }
                        break;
                    }
                }
            }
        }
        int best = 0;
        for (const auto &[addr, n2] : votes)
            if (n2 > best) {
                best = n2;
                m.menu = addr;
            }
        bool menu_ok = false;
        for (const Phdr &p : e.ph)
            menu_ok = menu_ok || (p.type == PT_LOAD && (p.flags & 2) && m.menu >= p.vaddr && m.menu + 4096 <= p.vaddr + p.memsz);
        if (!menu_ok) return none;
        if (u2) {   // U2's page answers through its own list source object, not a list source table entry
            m.found = true;
            return m;
        }
        if (entry_ids != 1) return none;
        // the list source table's entry {list id, descriptor, flags} for that id, between entries of the same shape
        uint32_t entries = 0;
        for (uint32_t t : data_words(e, entry_id)) {
            if (!in_segment(e, t, 2) || !in_segment(e, t + 16, 2) || !in_segment(e, t - 12, 2)) continue;
            if (!descriptor(e.u32(t + 4)) || e.u32(t + 12) >= 0x400 || !descriptor(e.u32(t + 16)) || e.u32(t - 12) >= 0x400 ||
                !descriptor(e.u32(t - 8)))
                continue;
            m.entry = t;
            ++entries;
        }
        if (entries != 1) return none;
        m.found = true;
        return m;
    } catch (const std::exception &) {
        return none;   // an address outside the file: not the executable this was made for
    }
}

// ------------------------------------------------------------------------------------------ memory budget
namespace {
// Address of the string `s` when the file's segments hold it exactly once as a whole string (a zero byte before and
// after it), else 0.
uint32_t string_address(const Elf &e, const std::string &s) {
    uint32_t at = 0;
    int count = 0;
    for (const Phdr &p : e.ph) {
        if (p.type != PT_LOAD || p.filesz < s.size() + 2) continue;
        const uint8_t *b = e.data.data() + p.offset;
        for (uint64_t i = 1; i + s.size() < p.filesz; ++i)
            if (b[i] == (uint8_t)s[0] && !b[i - 1] && !b[i + s.size()] && std::memcmp(b + i, s.data(), s.size()) == 0) {
                at = (uint32_t)(p.vaddr + i);
                ++count;
            }
    }
    return count == 1 ? at : 0;
}
bool string_starts(const Elf &e, uint32_t va, const std::string &prefix) {
    const int64_t o = e.off(va, prefix.size());
    return o >= 0 && std::memcmp(e.data.data() + o, prefix.data(), prefix.size()) == 0;
}

// A value the code built: known or not, and the address of the lis that made it when a single lis did.
struct Built {
    bool known = false;
    uint32_t value = 0, lis = 0;
};
// Follows a function as straight-line code from `from` to its blr and keeps the constants it builds (li, lis, ori,
// oris, addi, addis, mr, clrldi to 32 bits, and words loaded from the constant pool r30 points at); returns what it stores with stw at
// known addresses. A call forgets the registers a call may change; any other instruction forgets what it may write.
// With `calls`, also what every call got in r3, r4 and r5.
struct Call {
    Built arg[3];
};
std::map<uint32_t, Built> constant_stores(const Elf &e, uint32_t from, uint32_t pool, std::vector<Call> *calls = nullptr) {
    std::map<uint32_t, Built> mem;
    Built reg[32];
    reg[30] = {true, pool, 0};
    for (uint32_t a = from, n = 0; n < 0x8000 && e.off(a, 4) >= 0; a += 4, ++n) {
        const uint32_t w = e.u32(a), op = w >> 26, rt = (w >> 21) & 31, ra = (w >> 16) & 31, ui = w & 0xffff;
        const uint32_t si = (uint32_t)(int32_t)(int16_t)ui;
        if (w == 0x4e800020) break;      // blr
        if (w == 0x60000000) continue;   // nop
        if (op == 14 || op == 15) {      // addi / addis; li / lis when ra is 0
            const uint32_t add = op == 15 ? si << 16 : si;
            if (ra == 0) reg[rt] = {true, add, op == 15 ? a : 0};
            else reg[rt] = {reg[ra].known, reg[ra].value + add, 0};
        } else if (op == 24 || op == 25) {   // ori / oris: source rt, destination ra
            // an ori leaves the upper half as the lis made it, so that lis still sets it
            reg[ra] = {reg[rt].known, reg[rt].value | (op == 25 ? ui << 16 : ui), op == 24 ? reg[rt].lis : 0};
        } else if (op == 31 && ((w >> 1) & 1023) == 444 && rt == ((w >> 11) & 31)) {   // mr ra,rt
            reg[ra] = reg[rt];
        } else if (op == 30 && (w & 0xffff) == 0x0020) {   // clrldi ra,rt,32: a 32-bit value stays what it is
            reg[ra] = reg[rt];
        } else if (op == 32) {   // lwz
            Built v;
            if (ra == 30 && reg[30].known && e.off(pool + si, 4) >= 0) v = {true, e.u32(pool + si), 0};
            reg[rt] = v;
        } else if (op == 36) {   // stw
            if (reg[ra].known) mem[reg[ra].value + si] = reg[rt];
        } else if (op == 16 || op == 18 || op == 19) {   // branches: straight on; a call changes r0 and r3..r12
            if (w & 1) {
                if (calls) calls->push_back({{reg[3], reg[4], reg[5]}});
                reg[0] = {};
                for (int r = 3; r <= 12; ++r) reg[r] = {};
            }
        } else if (op == 10 || op == 11 || op == 38 || op == 44 || op == 54 || op == 52 || (op == 62 && !(w & 3))) {
            // compares and plain stores (stb, sth, stfs, stfd, std): no register changes
        } else if (op == 48 || op == 50) {
            // lfs, lfd: no integer register changes
        } else if (op == 33 || op == 34 || op == 35 || (op >= 40 && op <= 43) || op == 58) {
            reg[rt] = {};   // other loads into rt
        } else if (op == 31 && ((w >> 1) & 1023) == 467) {
            // mtspr (mtctr, mtlr): no register changes; its second field is the special register's number
        } else if (op == 31 && ((w >> 1) & 1023) == 339) {
            reg[rt] = {};   // mfspr (mflr)
        } else if (op == 46) {   // lmw: rt to r31
            for (uint32_t r = rt; r < 32; ++r) reg[r] = {};
        } else {
            reg[rt] = {};
            reg[ra] = {};
        }
        if (!reg[30].known) break;   // the pool register is gone: the function's end
    }
    return mem;
}

// Uncharted 2's form of the plan (ps3elf.h, BudgetTable): the tables that hold the three names.
std::vector<BudgetTable> find_budget_tables(const Elf &e, uint32_t code_name, uint32_t io_name, uint32_t heap_name) {
    std::vector<BudgetTable> tables;
    if (e.off(e.entry, 8) < 0) return tables;
    const uint32_t toc = e.u32(e.entry + 4);   // the game's TOC: the one in the entry point's descriptor
    // a record is {id, size, name}; a budget's id is not 0 and its name starts with "ALLOCATION_"
    const auto record = [&](uint32_t at) { return e.off(at, 12) >= 0 && e.u32(at) && string_starts(e, e.u32(at + 8), "ALLOCATION_"); };
    struct Row {
        uint32_t at = 0, id = 0, size = 0, name = 0;
    };
    for (uint32_t named : data_words(e, code_name)) {
        uint32_t start = named - 8;   // the table's first record: back from the "code and data" record
        if (!record(start)) continue;
        while (record(start - 12)) start -= 12;
        std::vector<Row> rows;
        bool ended = false;   // the record after the last budget has the id 0
        for (uint32_t at = start; rows.size() < 4096 && e.off(at, 12) >= 0 && !ended; at += 12) {
            if (!e.u32(at)) ended = true;
            else if (!record(at)) break;
            else rows.push_back({at, e.u32(at), e.u32(at + 4), e.u32(at + 8)});
        }
        if (!ended) continue;
        const auto row_of = [&](uint32_t name) {   // the record with this name, when the table has it once
            const Row *found = nullptr;
            int count = 0;
            for (const Row &x : rows)
                if (x.name == name) found = &x, ++count;
            return count == 1 ? found : nullptr;
        };
        const auto total = [&](uint32_t category) {   // what the records of a category add up to
            uint64_t sum = 0;
            for (const Row &x : rows)
                if ((x.id & 0xff000000) == category) sum += x.size;
            return sum;
        };
        const Row *code = row_of(code_name), *io = row_of(io_name), *io_heap = row_of(heap_name);
        if (!code || !io || !io_heap) continue;
        const uint32_t code_category = code->id & 0xff000000, io_category = io->id & 0xff000000, parts = io_heap->id & 0xff000000;
        // "code and data" and the I/O memory are top-level budgets of different categories; the loading heap is one of
        // the I/O memory's parts, which add up to the I/O memory
        if (code_category == io_category || parts == code_category || parts == io_category || total(parts) != io->size) continue;
        bool again = false;
        for (const BudgetTable &t : tables) again = again || t.code == code->at + 4;
        if (again) continue;

        // the code that checks this table: calls with the table, a category and the category's total, the total made
        // by a lis that makes nothing else
        std::vector<uint32_t> code_lis, io_lis;
        const std::vector<uint32_t> pointers = data_words(e, start);
        for (const Phdr &p : e.ph) {
            if (p.type != PT_LOAD || !(p.flags & 1)) continue;
            for (uint64_t i = 0; i + 4 <= p.filesz; i += 4) {
                const uint32_t w = be32(e.data, p.offset + i);
                if ((w & 0xffff0000) != 0x83c20000) continue;   // lwz r30,X(r2): the function's constant pool
                const uint32_t slot = toc + (uint32_t)(int32_t)(int16_t)(w & 0xffff);
                if (e.off(slot, 4) < 0) continue;
                const uint32_t pool = e.u32(slot);
                bool reach = false;   // the pool holds a pointer to the table
                for (uint32_t at : pointers) reach = reach || at - pool + 0x8000 < 0x10000;
                if (!reach) continue;
                std::vector<Call> calls;
                const std::map<uint32_t, Built> mem = constant_stores(e, (uint32_t)(p.vaddr + i + 4), pool, &calls);
                for (const Call &c : calls) {
                    const Built &sum = c.arg[2];
                    if (!c.arg[0].known || c.arg[0].value != start || !c.arg[1].known || !sum.known || !sum.lis) continue;
                    int uses = 0;   // what that lis made: this argument only
                    for (const Call &other : calls)
                        for (const Built &a : other.arg) uses += a.lis == sum.lis;
                    for (const auto &[at, v] : mem) uses += v.lis == sum.lis;
                    if (uses != 1) continue;
                    if (c.arg[1].value == code_category && sum.value == total(code_category)) code_lis.push_back(sum.lis);
                    if (c.arg[1].value == io_category && sum.value == total(io_category)) io_lis.push_back(sum.lis);
                }
            }
        }
        if (code_lis.size() != 1 || io_lis.size() != 1) continue;
        BudgetTable t;
        t.code = code->at + 4, t.io = io->at + 4, t.io_heap = io_heap->at + 4;
        t.code_size = code->size, t.io_size = io->size, t.io_heap_size = io_heap->size;
        t.code_total = code_lis[0], t.io_total = io_lis[0];
        t.code_total_size = (uint32_t)total(code_category), t.io_total_size = (uint32_t)total(io_category);
        tables.push_back(t);
    }
    return tables;
}
}  // namespace

MemoryPlans find_memory_plans(const Elf &e) {
    MemoryPlans m;
    {
        const uint32_t code = string_address(e, "ALLOCATION_CODE_AND_DATA"), io = string_address(e, "ALLOCATION_IO_MEMORY"),
                       io_heap = string_address(e, "ALLOCATION_IO_LOADING_HEAP");
        m.table_names = code && io && io_heap;
        if (m.table_names) m.tables = find_budget_tables(e, code, io, io_heap);
    }
    static const char *const NAMES[4] = {"ALLOCATION_CODE_AND_DATA", "ALLOCATION_USER_MEM", "ALLOCATION_IO_MEMORY",
                                         "ALLOCATION_LOADING_HEAP_HIDDEN"};
    uint32_t name[4];
    for (int i = 0; i < 4; ++i)
        if (!(name[i] = string_address(e, NAMES[i]))) return m;
    m.present = true;
    if (e.off(e.entry, 8) < 0) return m;
    const uint32_t toc = e.u32(e.entry + 4);   // the game's TOC: the one in the entry point's descriptor
    const std::vector<uint32_t> pointers = data_words(e, name[0]);
    for (const Phdr &p : e.ph) {
        if (p.type != PT_LOAD || !(p.flags & 1)) continue;
        for (uint64_t i = 0; i + 4 <= p.filesz; i += 4) {
            const uint32_t w = be32(e.data, p.offset + i);
            if ((w & 0xffff0000) != 0x83c20000) continue;   // lwz r30,X(r2): the function's constant pool
            const uint32_t slot = toc + (uint32_t)(int32_t)(int16_t)(w & 0xffff);
            if (e.off(slot, 4) < 0) continue;
            const uint32_t pool = e.u32(slot);
            bool reach = false;   // the pool holds a pointer to the first name
            for (uint32_t at : pointers) reach = reach || at - pool + 0x8000 < 0x10000;
            if (!reach) continue;
            const std::map<uint32_t, Built> mem = constant_stores(e, (uint32_t)(p.vaddr + i + 4), pool);
            // a record is {type, group, size, alignment, name}: the group is stored 12 and the size 8 bytes before the name
            struct Size {
                uint32_t at = 0, lis = 0, value = 0;
            };
            // the size of the budget whose name is at `nm` (a name is stored once), when one plain lis made it
            const auto size_of = [&](uint32_t nm) {
                uint32_t at = 0, named = 0;
                for (const auto &[a, v] : mem)
                    if (nm && v.known && v.value == nm) at = a - 8, ++named;
                const auto it = named == 1 ? mem.find(at) : mem.end();
                return it != mem.end() && it->second.known && it->second.lis ? Size{at, it->second.lis, it->second.value} : Size{};
            };
            Size s[4], free;
            std::vector<uint32_t> shared;   // the sizes of other budgets that the hidden loading heap's lis sets
            bool ok = true;
            for (int k = 0; k < 4 && ok; ++k) {
                s[k] = size_of(name[k]);
                ok = s[k].lis != 0;
                // nothing else may take its value from that lis; only the hidden loading heap's may also set sizes of
                // the debug memory's budgets
                for (const auto &[at, v] : mem) {
                    if (!ok || v.lis != s[k].lis || at == s[k].at) continue;
                    const auto other = mem.find(at + 8);
                    ok = k == 3 && other != mem.end() && other->second.known && string_starts(e, other->second.value, "ALLOCATION_DEBUG_");
                    shared.push_back(at);
                }
            }
            for (int k = 0; k < 4 && ok; ++k)
                for (int j = 0; j < k; ++j) ok = ok && s[k].lis != s[j].lis;
            if (ok && !shared.empty()) {
                // those budgets shrink with the heap: the debug memory's free budget, in the same group and set by a
                // lis of its own, takes what they give up
                free = size_of(string_address(e, "ALLOCATION_DEBUG_IO_FREE"));
                const auto group = mem.find(free.at - 4);
                ok = free.lis && group != mem.end() && group->second.known;
                for (int k = 0; k < 4 && ok; ++k) ok = free.lis != s[k].lis;
                for (const auto &[at, v] : mem) ok = ok && (v.lis != free.lis || at == free.at);
                for (uint32_t at : shared) {
                    const auto other = mem.find(at - 4);
                    ok = ok && other != mem.end() && other->second.known && other->second.value == group->second.value;
                }
            }
            for (const MemoryBudget &b : m.plans) ok = ok && b.code != s[0].lis;   // not the same plan again
            if (!ok) continue;
            MemoryBudget b;
            b.code = s[0].lis, b.user = s[1].lis, b.io = s[2].lis, b.hidden = s[3].lis;
            b.code_size = s[0].value, b.user_size = s[1].value, b.io_size = s[2].value, b.hidden_size = s[3].value;
            b.debug_shared = (uint32_t)shared.size(), b.debug_free = free.lis, b.debug_free_size = free.value;
            m.plans.push_back(b);
        }
    }
    return m;
}

InjectResult inject(const Elf &game, Layer layer, const LayerConfig &cfg) {
    InjectResult r;
    std::vector<size_t> empty;
    for (size_t i = 0; i < game.ph.size(); ++i)
        if (game.ph[i].empty_load()) empty.push_back(i);
    if (empty.size() < 2)
        throw std::runtime_error("the executable has " + std::to_string(empty.size()) +
                                 " empty PT_LOAD entries, 2 are needed (is it already patched?)");
    if (const std::string p = layout_problems(game); !p.empty())
        throw std::runtime_error("the executable's layout is not the one of a retail PS3 game:\n" + p);
    for (const Phdr &p : game.ph)
        if (p.type == PT_LOAD && p.memsz && p.vaddr < layer.rw_end && layer.base < p.vaddr + p.memsz)
            throw std::runtime_error("the layer (" + hex64(layer.base) + ".." + hex64(layer.rw_end) + ") overlaps the game's segment at " +
                                     hex64(p.vaddr) + ".." + hex64(p.vaddr + p.memsz));

    // the import table: the game's whole import list, sorted by NID
    std::vector<Import> imports = read_imports(game);
    std::stable_sort(imports.begin(), imports.end(), [](const Import &a, const Import &b) { return a.nid < b.nid; });
    for (size_t i = 1; i < imports.size(); ++i)
        if (imports[i].nid == imports[i - 1].nid) ++r.duplicate_nids;
    if (imports.size() > layer.imports_cap)
        throw std::runtime_error("the game has " + std::to_string(imports.size()) + " imports, the layer's table holds " + std::to_string(layer.imports_cap));
    layer.set32(layer.imports, (uint32_t)imports.size());
    layer.set32(layer.imports + 4, 0);
    for (size_t i = 0; i < imports.size(); ++i) {
        layer.set32(layer.imports + 8 + 8 * (uint32_t)i, imports[i].nid);
        layer.set32(layer.imports + 12 + 8 * (uint32_t)i, imports[i].slot);
    }
    r.imports = imports.size();

    // rt::Config
    const uint32_t c = layer.config - layer.base;
    std::fill_n(layer.image.begin() + c, layer.config_size, 0);
    put32(layer.image, c, cfg.game);
    auto text = [&](uint32_t at, size_t cap, const std::string &s) {
        for (size_t i = 0; i < cap - 1 && i < s.size(); ++i) layer.image[c + at + i] = (uint8_t)s[i];
    };
    text(4, 10, cfg.title_id);
    text(14, 16, cfg.build);
    text(30, 16, cfg.layer_version);
    // The Last of Us: no menu page or prompt of ours, the layer's dialogs (R2 + SELECT) do
    if (layer.config_size >= 52 && cfg.game != 4) {   // rt::Config::prompt_table (layers before it have a 48-byte config)
        r.prompt_table = find_prompt_table(game);
        put32(layer.image, c + 48, r.prompt_table);
    }
    if (layer.config_size >= 104 && cfg.game != 4) {   // rt::Config::page (layers before it have a 52-byte config)
        r.page = find_menu_page(game, (int)cfg.game);
        const MenuPage &m = r.page;
        const uint32_t words[13] = {m.entry,     m.toc,      m.menu,     m.show_page, m.alloc,       m.page_init, m.page_record,
                                    m.widget_make, m.page_add, m.mem_push, m.mem_pop,   m.mem_context, m.title_vt};
        for (uint32_t i = 0; i < 13; ++i) put32(layer.image, c + 52 + 4 * i, m.found ? words[i] : 0);
    }
    if (layer.config_size >= 108 && cfg.game != 4) {   // rt::Config::help_bar (layers before it have a 104-byte config)
        r.help_bar = r.prompt_table ? 0 : find_help_bar(game);
        put32(layer.image, c + 104, r.help_bar);
    }

    // hooks: point every stub of the hooked import at our entry
    Elf out = game;
    const auto stubs = find_stubs(game);
    auto set_word = [&](uint32_t va, uint32_t w) {
        const int64_t o = out.off(va, 4);
        if (o < 0) throw std::runtime_error("address " + hex32(va) + " is outside the file");
        put32(out.data, (uint64_t)o, w);
        r.patched_words.push_back({va, w});
    };
    for (const HookRec &h : layer.hooks()) {
        HookResult hr;
        hr.nid = h.nid;
        hr.entry = h.entry;
        for (const Import &im : imports) {
            if (im.nid != h.nid) continue;
            if (!hr.slot) hr.slot = im.slot;
            const auto it = stubs.find(im.slot);
            if (it == stubs.end())
                throw std::runtime_error("the stub code of import " + hex32(h.nid) + " (" + im.lib + ", slot " + hex32(im.slot) + ") was not found");
            for (uint32_t s : it->second) {
                const int64_t d = (int64_t)h.entry - (int64_t)s;
                if (d >= -0x2000000 && d < 0x2000000) {
                    set_word(s, 0x48000000u | ((uint32_t)d & 0x03fffffcu));
                } else {
                    if (h.entry >= 0x80000000u) throw std::runtime_error("hook entry above 2 GiB");
                    set_word(s, LIS_R12 | (h.entry >> 16));
                    set_word(s + 4, ORI_R12 | (h.entry & 0xffff));
                    set_word(s + 8, MTCTR_R12);
                    set_word(s + 12, BCTR);
                    hr.far = true;
                }
                hr.stubs.push_back(s);
            }
        }
        if (hr.slot) {
            layer.set32(h.addr + 8, hr.slot);
            layer.set32(h.addr + 12, (layer.u32(h.addr + 12) & 2) | (hr.stubs.empty() ? 0 : 1));   // 2: the layer's own flag
        }
        r.hooks.push_back(hr);
    }

    // the game's memory plan: our two segments count as "code and data" at start, so that budget grows by their size
    // (whole MiB, the unit the game takes its user memory in) and the hidden loading heap's, with the two budgets that
    // hold it, shrinks by the same amount, the way the game's own code moves memory between these budgets. The game
    // checks at start that every group of budgets adds up, so the debug budgets that shrink with the heap (they share
    // its instruction) give their part to the debug memory's free budget.
    r.plans = find_memory_plans(game);
    const uint64_t ours = align_up(layer.rx_end - layer.base, 0x10000) + align_up(layer.rw_end - layer.rw_start, 0x10000);
    const uint32_t move = (uint32_t)align_up(ours, 0x100000);
    const auto set_lis = [&](uint32_t at, uint32_t value) { set_word(at, (game.u32(at) & 0xffff0000) | (value >> 16)); };
    for (const MemoryBudget &b : r.plans.plans) {
        const uint64_t debug_free = b.debug_free_size + (uint64_t)b.debug_shared * move;
        if (move >= b.hidden_size || move >= b.io_size || move >= b.user_size || (uint64_t)b.code_size + move >= 0x80000000u ||
            debug_free >= 0x80000000u)
            throw std::runtime_error("the layer takes " + std::to_string(ours >> 10) + " KiB, more than the game's hidden loading heap (" +
                                     std::to_string(b.hidden_size >> 10) + " KiB) can give up");
        set_lis(b.code, b.code_size + move);
        set_lis(b.user, b.user_size - move);
        set_lis(b.io, b.io_size - move);
        set_lis(b.hidden, b.hidden_size - move);
        if (b.debug_shared) set_lis(b.debug_free, (uint32_t)debug_free);
        r.budget_moved = move;
    }
    // Uncharted 2 keeps the plan in tables (ps3elf.h, BudgetTable): in each, the room comes out of the I/O
    // loading heap and the I/O memory that holds it, and the totals that the game's check holds for the two categories move with it.
    for (const BudgetTable &t : r.plans.tables) {
        if (move >= t.io_heap_size || move >= t.io_size || move >= t.io_total_size || (uint64_t)t.code_size + move >= 0x80000000u ||
            (uint64_t)t.code_total_size + move >= 0x80000000u)
            throw std::runtime_error("the layer takes " + std::to_string(ours >> 10) + " KiB, more than the game's I/O loading heap (" +
                                     std::to_string(t.io_heap_size >> 10) + " KiB) can give up");
        set_word(t.code, t.code_size + move);
        set_word(t.io, t.io_size - move);
        set_word(t.io_heap, t.io_heap_size - move);
        set_lis(t.code_total, t.code_total_size + move);
        set_lis(t.io_total, t.io_total_size - move);
        r.budget_moved = move;
    }
    if (cfg.game == 2 && r.plans.tables.empty()) {
        throw std::runtime_error(r.plans.table_names ? "the game's memory plan was found, but not a table that adds up with the code that checks it"
                                                      : "the game's memory plan was not found (is this Uncharted 2?)");
    }
    if (cfg.game != 2 && r.plans.plans.empty()) {
        throw std::runtime_error(r.plans.present ? "the game's memory plan was found, but not the code that sets its four budgets"
                                                  : "the game's memory plan was not found (is this the game that was asked for?)");
    }

    if (cfg.game == 4)
        for (uint32_t at : find_download_branches(game)) {   // always taken: the condition goes, the target stays
            const uint32_t w = game.u32(at), distance = (w & 0xfffc) | (w & 0x8000 ? 0x03ff0000 : 0);
            set_word(at, 0x48000000u | distance);
        }

    // the game's friend list: PSN's 100 becomes the layer's 250 (the game keeps 100 when the place is not found)
    r.friends = find_friend_list(game);
    if (r.friends.capacity) {
        set_word(r.friends.capacity, LI_R4 | FRIEND_CAPACITY);
        set_word(r.friends.picker, (game.u32(r.friends.picker) & 0xffff0000) | 99);
    }

    // our segments at the end of the file, and two program headers for them
    const uint32_t rx_size = layer.rx_end - layer.base, rw_file = layer.rw_file_end - layer.rw_start, rw_mem = layer.rw_end - layer.rw_start;
    r.rx_offset = align_up(out.data.size(), 0x10000);
    r.rw_offset = align_up(r.rx_offset + rx_size, 0x10000);
    const uint64_t data_end = r.rw_offset + rw_file;
    r.shoff = align_up(data_end, 8);
    const uint64_t sh_bytes = (uint64_t)game.shnum * game.shentsize;
    out.data.resize(r.shoff + sh_bytes, 0);
    std::copy_n(layer.image.begin(), rx_size, out.data.begin() + (ptrdiff_t)r.rx_offset);
    std::copy_n(layer.image.begin() + (layer.rw_start - layer.base), rw_file, out.data.begin() + (ptrdiff_t)r.rw_offset);
    // the section header table moves behind our data (rule 4: it ends the file); the old copy stays unreferenced
    std::copy_n(game.data.begin() + (ptrdiff_t)game.shoff, sh_bytes, out.data.begin() + (ptrdiff_t)r.shoff);
    put64(out.data, 0x28, game.shnum ? r.shoff : 0);
    // the game's own segment flags (with the PS3 access bits), e.g. 0x400005 / 0x600006
    uint32_t rx_flags = 0x400005, rw_flags = 0x600006;
    for (const Phdr &p : game.ph)
        if (p.type == PT_LOAD && !p.empty_load()) {
            if ((p.flags & 7) == 5) rx_flags = p.flags;
            if ((p.flags & 7) == 6) rw_flags = p.flags;
        }
    Phdr rx, rw;
    rx.type = rw.type = PT_LOAD;
    rx.flags = rx_flags;
    rw.flags = rw_flags;
    rx.offset = r.rx_offset;
    rx.vaddr = rx.paddr = layer.base;
    rx.filesz = rx.memsz = rx_size;
    rw.offset = r.rw_offset;
    rw.vaddr = rw.paddr = layer.rw_start;
    rw.filesz = rw_file;
    rw.memsz = rw_mem;
    rx.align = rw.align = 0x10000;
    write_phdr(out.data, game.phoff + empty[0] * 56, rx);
    write_phdr(out.data, game.phoff + empty[1] * 56, rw);
    r.filled_phdrs = {empty[0], empty[1]};
    // the remaining empty entries point at the new end of the segment data, as they did at the old one (rules 1, 3)
    for (size_t k = 2; k < empty.size(); ++k) {
        put64(out.data, game.phoff + empty[k] * 56 + 8, data_end);
        r.moved_empty_phdrs.push_back(empty[k]);
    }
    const Elf check = Elf::parse(out.data, "the injected executable");
    const std::string problems = layout_problems(check);
    if (!problems.empty()) throw std::runtime_error("the injected executable breaks the PS3 layout rules:\n" + problems);
    r.elf = std::move(out.data);
    return r;
}

}  // namespace ps3pkg
