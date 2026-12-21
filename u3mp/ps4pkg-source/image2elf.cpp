// image2elf.cpp - port of eboot/image2elf.py (see image2elf.h for what it does).
#include "image2elf.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <stdexcept>
#include <utility>
#include <vector>

#include "sha256.h"

namespace ps4pkg {
namespace {

const uint32_t PT_LOAD = 1, PT_DYNAMIC = 2, PT_SCE_DYNLIBDATA = 0x61000000, PT_SCE_RELRO = 0x61000010,
               PT_SCE_COMMENT = 0x6fffff00, PT_SCE_VERSION = 0x6fffff01;
const uint64_t DT_SCE_STRTAB = 0x61000035, DT_SCE_STRSZ = 0x61000037, DT_SCE_SYMTAB = 0x61000039,
               DT_SCE_SYMTABSZ = 0x6100003f, DT_SCE_JMPREL = 0x61000029, DT_SCE_PLTRELSZ = 0x6100002d,
               DT_SCE_RELA = 0x6100002f, DT_SCE_RELASZ = 0x61000031, DT_SCE_IMPORT_LIB = 0x61000015,
               DT_SCE_NEEDED_MODULE = 0x6100000f;
const uint64_t R_X86_64_64 = 1, R_X86_64_RELATIVE = 8;
const uint64_t PRX_LO = 0x1df0000, PRX_HI = 0x2050000;  // PC image: libc.prx / libSceFios2.prx; elsewhere on PS4
const uint64_t HELPER_LO = 0x2050000;
const uint64_t PLAT_TABLE_VA = 0x2400000;  // fixed address of the U3PLAT1 table (plat_ps4.inc PLAT_TABLE_VA)
const char PLAT_MAGIC[8] = {'U', '3', 'P', 'L', 'A', 'T', '1', 0};
const char NID_TBL[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+-";
// libkernel / sysmodule functions the PS4 platform layer needs to resolve everything else (NIDs of big3's imports)
struct Boot { const char *nid, *lib, *fn; };
const Boot PLAT_BOOT[] = {{"wzvqT4UqKX8", "libkernel", "sceKernelLoadStartModule"},
                          {"LwG8g3niqwA", "libkernel", "sceKernelDlsym"},
                          {"g8cM39EUZ6o", "libSceSysmodule", "sceSysmoduleLoadModule"}};
const size_t PLAT_BOOT_N = sizeof(PLAT_BOOT) / sizeof(PLAT_BOOT[0]);

[[noreturn]] void fail(const std::string& m) { throw std::runtime_error(m); }

// "0x..." in lowercase like Python's hex(); `%#x` style.
std::string hex(uint64_t v) { char b[24]; std::snprintf(b, sizeof b, "0x%llx", (unsigned long long)v); return b; }
std::string hexs(int64_t v) { return v < 0 ? "-" + hex(uint64_t(-v)) : hex(uint64_t(v)); }
std::string dec(uint64_t v) { return std::to_string(v); }
std::string hexbytes(const Bytes& b) { static const char* h = "0123456789abcdef"; std::string s; for (uint8_t c : b) { s += h[c >> 4]; s += h[c & 15]; } return s; }

// ---------- minimal JSON value that prints exactly like Python's json.dumps(indent=1) ----------
struct J {
    enum Kind { Null, Int, Str, Arr, Obj } k = Null;
    int64_t i = 0;
    std::string s;
    std::vector<J> a;
    std::vector<std::pair<std::string, J>> o;
    J() = default;
    J(int64_t v) : k(Int), i(v) {}
    J(uint64_t v) : k(Int), i(int64_t(v)) {}
    J(int v) : k(Int), i(v) {}
    J(unsigned v) : k(Int), i(v) {}
    J(std::string v) : k(Str), s(std::move(v)) {}
    J(const char* v) : k(Str), s(v) {}
    static J arr() { J j; j.k = Arr; return j; }
    static J obj() { J j; j.k = Obj; return j; }
    J& add(J v) { a.push_back(std::move(v)); return *this; }
    J& set(const std::string& key, J v) {
        for (auto& kv : o) if (kv.first == key) { kv.second = std::move(v); return *this; }
        o.emplace_back(key, std::move(v));
        return *this;
    }
};

// Quotes a string the way json.dumps does with ensure_ascii (UTF-8 input, \uXXXX for everything above 0x7e).
std::string jstr(const std::string& s) {
    std::string r = "\"";
    char b[16];
    for (size_t i = 0; i < s.size();) {
        uint32_t c = (unsigned char)s[i];
        size_t n = 1;
        if (c >= 0xf0 && i + 3 < s.size()) { c = (c & 7) << 18 | (s[i + 1] & 0x3f) << 12 | (s[i + 2] & 0x3f) << 6 | (s[i + 3] & 0x3f); n = 4; }
        else if (c >= 0xe0 && i + 2 < s.size()) { c = (c & 15) << 12 | (s[i + 1] & 0x3f) << 6 | (s[i + 2] & 0x3f); n = 3; }
        else if (c >= 0xc0 && i + 1 < s.size()) { c = (c & 31) << 6 | (s[i + 1] & 0x3f); n = 2; }
        i += n;
        if (c == '"') r += "\\\"";
        else if (c == '\\') r += "\\\\";
        else if (c == '\n') r += "\\n";
        else if (c == '\r') r += "\\r";
        else if (c == '\t') r += "\\t";
        else if (c == '\b') r += "\\b";
        else if (c == '\f') r += "\\f";
        else if (c < 0x20 || c > 0x7e) {
            if (c >= 0x10000) {
                uint32_t v = c - 0x10000;
                std::snprintf(b, sizeof b, "\\u%04x\\u%04x", unsigned(0xd800 + (v >> 10)), unsigned(0xdc00 + (v & 0x3ff)));
            } else std::snprintf(b, sizeof b, "\\u%04x", unsigned(c));
            r += b;
        } else r += char(c);
    }
    return r + "\"";
}

// Python json.dumps(v, indent=1): nested values on their own lines, one space per level, "," and ": " separators.
void dump(const J& v, int level, std::string& out) {
    std::string pad(level + 1, ' '), end(level, ' ');
    switch (v.k) {
        case J::Null: out += "null"; break;
        case J::Int: out += std::to_string(v.i); break;
        case J::Str: out += jstr(v.s); break;
        case J::Arr:
            if (v.a.empty()) { out += "[]"; break; }
            out += "[\n";
            for (size_t i = 0; i < v.a.size(); i++) { if (i) out += ",\n"; out += pad; dump(v.a[i], level + 1, out); }
            out += "\n" + end + "]";
            break;
        case J::Obj:
            if (v.o.empty()) { out += "{}"; break; }
            out += "{\n";
            for (size_t i = 0; i < v.o.size(); i++) {
                if (i) out += ",\n";
                out += pad + jstr(v.o[i].first) + ": ";
                dump(v.o[i].second, level + 1, out);
            }
            out += "\n" + end + "}";
            break;
    }
}
std::string dumps(const J& v) { std::string s; dump(v, 0, s); return s; }

// ---------- prepared image (G3PROBE5) ----------
struct Image {
    Bytes image;
    uint64_t entry = 0, size = 0;
    std::vector<std::array<uint64_t, 3>> segs;  // vaddr, length, prot
    std::vector<std::string> names;             // import names "NID#library"
    std::vector<std::array<uint64_t, 4>> recs;  // vaddr, kind, sym, addend
};

// Parses the prepared image: header, module list, blob list, segment table, import names, relocation records, image.
Image parse_image(const Bytes& raw, const std::string& path) {
    if (raw.size() < 8 || std::memcmp(raw.data(), "G3PROBE5", 8) != 0) fail("not a G3PROBE5 prepared image: " + path);
    Image m;
    m.size = rd64(raw, 8);
    m.entry = rd64(raw, 16);
    uint64_t ns = rd64(raw, 24), nr = rd64(raw, 32), ni = rd64(raw, 40);
    uint64_t pos = 96;
    pos += 8 + rd64(raw, pos) * 56;
    pos += 8 + rd64(raw, pos) * 24;
    uint64_t segpos = pos, namespos = segpos + ns * 24, imagepos = namespos + ni * 128 + nr * 32;
    if (imagepos + m.size != raw.size()) fail("invalid prepared image layout");
    for (uint64_t i = 0; i < ns; i++)
        m.segs.push_back({rd64(raw, segpos + i * 24), rd64(raw, segpos + i * 24 + 8), rd64(raw, segpos + i * 24 + 16)});
    for (uint64_t i = 0; i < ni; i++) {
        std::string s(raw.begin() + namespos + i * 128, raw.begin() + namespos + (i + 1) * 128);
        while (!s.empty() && s.back() == 0) s.pop_back();
        m.names.push_back(s);
    }
    for (uint64_t i = 0; i < nr; i++) {
        uint64_t o = namespos + ni * 128 + i * 32;
        m.recs.push_back({rd64(raw, o), rd64(raw, o + 8), rd64(raw, o + 16), rd64(raw, o + 24)});
    }
    m.image.assign(raw.begin() + imagepos, raw.end());
    return m;
}

// ---------- SELF / ELF ----------
struct Ph { uint64_t type, flags, off, vaddr, paddr, filesz, memsz, align; };

// Reads one 56-byte program header.
Ph read_ph(const Bytes& d, uint64_t at) {
    return {rd32(d, at), rd32(d, at + 4), rd64(d, at + 8), rd64(d, at + 16), rd64(d, at + 24), rd64(d, at + 32), rd64(d, at + 40), rd64(d, at + 48)};
}

// Unwraps a SELF into the plain ELF it carries (headers, block-stored segments, raw PT_SCE_VERSION tail) and
// returns its description for the report; a plain ELF is returned as it is with a null description.
std::pair<Bytes, J> unself(const Bytes& d, const std::string& path) {
    if (d.size() >= 4 && std::memcmp(d.data(), "\x7f" "ELF", 4) == 0) return {d, J()};
    if (d.size() < 4 || std::memcmp(d.data(), "\x4f\x15\x3d\x1d", 4) != 0) fail("neither ELF nor SELF: " + path);
    uint32_t keytype = rd32(d, 8);
    uint16_t nent = rd16(d, 0x18), flags = rd16(d, 0x1a);
    std::vector<std::array<uint64_t, 4>> ents;
    for (uint64_t i = 0; i < nent; i++) {
        uint64_t o = 0x20 + i * 32;
        ents.push_back({rd64(d, o), rd64(d, o + 8), rd64(d, o + 16), rd64(d, o + 24)});
    }
    uint64_t eo = 0x20 + uint64_t(nent) * 32;
    need(d.size(), eo, 4, "SELF ELF header");
    if (std::memcmp(d.data() + eo, "\x7f" "ELF", 4) != 0) fail("SELF without embedded ELF header");
    uint64_t phoff = rd64(d, eo + 0x20);
    uint16_t phnum = rd16(d, eo + 0x38);
    std::vector<Ph> ph;
    for (uint64_t i = 0; i < phnum; i++) ph.push_back(read_ph(d, eo + phoff + i * 56));
    uint64_t hdr_len = phoff + uint64_t(phnum) * 56;
    need(d.size(), eo, hdr_len, "SELF ELF headers");
    uint64_t end = 0;
    for (auto& p : ph) end = std::max(end, p.off + p.filesz);
    Bytes elf(std::max(end, hdr_len), 0);
    std::copy(d.begin() + eo, d.begin() + eo + hdr_len, elf.begin());
    uint64_t last = 0;
    for (auto& e : ents) {
        if (!((e[0] >> 11) & 1)) continue;
        uint64_t idx = (e[0] >> 20) & 0xfff;
        if (idx >= ph.size()) fail("SELF entry points past the program headers");
        const Ph& p = ph[idx];
        if (e[2] != p.filesz) fail("SELF entry size differs from phdr " + dec(idx));
        need(d.size(), e[1], e[2], "SELF segment");
        std::copy(d.begin() + e[1], d.begin() + e[1] + e[2], elf.begin() + p.off);
        last = std::max(last, e[1] + e[2]);
    }
    for (auto& p : ph)  // PT_SCE_VERSION is stored raw after the last entry
        if (p.type == PT_SCE_VERSION && p.filesz) {
            need(d.size(), last, p.filesz, "SELF version tail");
            std::copy(d.begin() + last, d.begin() + last + p.filesz, elf.begin() + p.off);
        }
    J info = J::obj();
    info.set("paid", J());
    J je = J::arr();
    for (auto& e : ents) je.add(J::obj().set("props", hex(e[0])).set("off", hex(e[1])).set("filesz", hex(e[2])).set("memsz", hex(e[3])));
    info.set("entries", je).set("key_type", hex(keytype)).set("flags", hex(flags));
    uint64_t ext = align_up(eo + hdr_len, 16);
    info.set("paid", hex(rd64(d, ext))).set("ptype", rd64(d, ext + 8)).set("app_version", hex(rd64(d, ext + 16))).set("fw_version", hex(rd64(d, ext + 24)));
    return {elf, info};
}

struct Elf {
    Bytes d;
    uint16_t e_type = 0, e_machine = 0, phnum = 0;
    uint64_t e_entry = 0, e_phoff = 0;
    uint32_t e_flags = 0;
    std::vector<Ph> ph;
    explicit Elf(Bytes data) : d(std::move(data)) {
        e_type = rd16(d, 16); e_machine = rd16(d, 18); e_entry = rd64(d, 24); e_phoff = rd64(d, 32);
        e_flags = rd32(d, 48); phnum = rd16(d, 56);
        for (uint64_t i = 0; i < phnum; i++) ph.push_back(read_ph(d, e_phoff + i * 56));
    }
    Bytes seg(size_t i) const { return slice(d, ph[i].off, ph[i].off + ph[i].filesz); }
    std::vector<size_t> find(uint64_t t) const { std::vector<size_t> r; for (size_t i = 0; i < ph.size(); i++) if (ph[i].type == t) r.push_back(i); return r; }
};

// Decodes the library part of a symbol name ("NID#lib#module") to its numeric id.
uint64_t nid_lib_id(const std::string& x) {
    uint64_t n = 0;
    for (char ch : x) {
        const char* p = std::strchr(NID_TBL, ch);
        if (!ch || !p) fail("bad character in symbol library id: " + x);
        n = n * 64 + uint64_t(p - NID_TBL);
    }
    return n;
}

struct Tag { uint64_t at, t, v; };
struct Dynlib {
    size_t i_dld = 0, i_dyn = 0;
    uint64_t base = 0, nsym = 0, rela_off = 0, rela_sz = 0, jmprel_off = 0, jmprel_sz = 0;
    std::vector<Tag> tags;
    std::map<std::pair<std::string, std::string>, uint64_t> syms;  // (NID, library) -> symbol index of imports
    std::map<uint64_t, std::string> libs, mods;
};

// Parses .sce_dynlib_data: dynamic tags, string table, symbols, import libraries, rela/jmprel positions.
Dynlib read_dynlib(const Elf& elf) {
    Dynlib dl;
    auto f_dld = elf.find(PT_SCE_DYNLIBDATA), f_dyn = elf.find(PT_DYNAMIC);
    if (f_dld.empty() || f_dyn.empty()) fail("ELF without PT_SCE_DYNLIBDATA / PT_DYNAMIC");
    dl.i_dld = f_dld[0]; dl.i_dyn = f_dyn[0];
    const Ph &dld = elf.ph[dl.i_dld], &dyn = elf.ph[dl.i_dyn];
    if (!(dld.off <= dyn.off && dyn.off + dyn.filesz <= dld.off + dld.filesz)) fail("PT_DYNAMIC not inside PT_SCE_DYNLIBDATA");
    std::map<uint64_t, uint64_t> D;
    for (uint64_t o = dyn.off; o < dyn.off + dyn.filesz; o += 16) {
        Tag t{o, rd64(elf.d, o), rd64(elf.d, o + 8)};
        dl.tags.push_back(t);
        D[t.t] = t.v;
        if (t.t == 0) break;
    }
    auto get = [&](uint64_t t) { auto it = D.find(t); if (it == D.end()) fail("dynamic tag " + hex(t) + " missing"); return it->second; };
    dl.base = dld.off;
    uint64_t str_at = dl.base + get(DT_SCE_STRTAB), str_sz = get(DT_SCE_STRSZ);
    Bytes strtab = slice(elf.d, str_at, str_at + str_sz);
    auto s = [&](uint64_t off) {
        auto e = std::find(strtab.begin() + std::min<uint64_t>(off, strtab.size()), strtab.end(), 0);
        if (off > strtab.size() || e == strtab.end()) fail("string table entry not terminated");
        return std::string(strtab.begin() + off, e);
    };
    for (auto& t : dl.tags) {
        if (t.t == DT_SCE_IMPORT_LIB) dl.libs[t.v >> 48] = s(t.v & 0xffffffff);
        if (t.t == DT_SCE_NEEDED_MODULE) dl.mods[t.v >> 48] = s(t.v & 0xffffffff);
    }
    dl.nsym = get(DT_SCE_SYMTABSZ) / 24;
    uint64_t sym_at = dl.base + get(DT_SCE_SYMTAB);
    for (uint64_t k = 0; k < dl.nsym; k++) {
        uint32_t nm = rd32(elf.d, sym_at + k * 24);
        uint16_t shndx = rd16(elf.d, sym_at + k * 24 + 6);
        if (!nm) continue;
        std::string name = s(nm);
        std::vector<std::string> parts{""};
        for (char c : name) { if (c == '#') parts.emplace_back(); else parts.back() += c; }
        if (parts.size() == 3 && shndx == 0) {
            auto it = dl.libs.find(nid_lib_id(parts[1]));
            dl.syms[{parts[0], it == dl.libs.end() ? "?" : it->second}] = k;
        }
    }
    dl.rela_off = dl.base + get(DT_SCE_RELA); dl.rela_sz = get(DT_SCE_RELASZ);
    dl.jmprel_off = dl.base + get(DT_SCE_JMPREL); dl.jmprel_sz = get(DT_SCE_PLTRELSZ);
    return dl;
}

// Ranges [i, j) inside [lo, hi) where x and y differ.
std::vector<std::pair<uint64_t, uint64_t>> diff_ranges(const Bytes& x, const Bytes& y, uint64_t lo, uint64_t hi) {
    std::vector<std::pair<uint64_t, uint64_t>> out;
    for (uint64_t i = lo; i < hi;) {
        if (x[i] != y[i]) { uint64_t j = i; while (j < hi && x[j] != y[j]) j++; out.push_back({i, j}); i = j; }
        else i++;
    }
    return out;
}

// Targets (as hex strings) of every call / jmp / jcc rel32 found in buf (placed at address `at`) that land in [lo, hi).
std::vector<std::string> rel32_targets(const Bytes& buf, int64_t at, int64_t lo, int64_t hi) {
    std::vector<std::string> hits;
    for (size_t k = 0; k + 4 < buf.size(); k++) {
        if (buf[k] == 0xe8 || buf[k] == 0xe9 || (buf[k] == 0x0f && buf[k + 1] >= 0x80 && buf[k + 1] <= 0x8f)) {
            size_t o = k + (buf[k] != 0x0f ? 1 : 2);
            if (o + 4 > buf.size()) continue;
            int64_t t = at + int64_t(o) + 4 + int32_t(rd32(buf, o));
            if (lo <= t && t < hi) hits.push_back(hexs(t));
        }
    }
    return hits;
}

// Python repr of a list of strings: ['a', 'b'].
std::string repr_list(const std::vector<std::string>& v) {
    std::string r = "[";
    for (size_t i = 0; i < v.size(); i++) r += (i ? ", '" : "'") + v[i] + "'";
    return r + "]";
}

bool is_load(uint64_t t) { return t == PT_LOAD || t == PT_SCE_RELRO; }

struct Seg { uint64_t va, ln, prot; };

// Structural checks of the written ELF; returns the report's "validation" object and sets `ok`.
J validate(const Bytes& d, bool& ok, const std::function<void(const std::string&)>& log) {
    Elf elf(d);
    std::vector<std::string> errs;
    if (elf.e_type != 0xfe10) errs.push_back("e_type");
    std::vector<Ph> loads;
    for (auto& p : elf.ph) {
        if (is_load(p.type)) loads.push_back(p);
        if (p.off + p.filesz > d.size()) errs.push_back("phdr type " + hex(p.type) + " beyond file");
        if (p.type == PT_LOAD && (p.vaddr % 0x4000 || p.off % 0x4000)) errs.push_back("PT_LOAD at " + hex(p.vaddr) + " not 16K aligned");
    }
    std::stable_sort(loads.begin(), loads.end(), [](const Ph& a, const Ph& b) { return a.vaddr < b.vaddr; });
    for (size_t i = 0; i + 1 < loads.size(); i++)
        if (loads[i].vaddr + loads[i].memsz > loads[i + 1].vaddr)
            errs.push_back("vaddr overlap " + hex(loads[i].vaddr) + "-" + hex(loads[i].vaddr + loads[i].memsz) + " / " + hex(loads[i + 1].vaddr));
    const Ph& t = elf.ph.at(0);
    if (!(t.vaddr <= elf.e_entry && elf.e_entry < t.vaddr + t.filesz)) errs.push_back("entry outside text");
    Dynlib dl = read_dynlib(elf);
    Bytes rela = slice(d, dl.rela_off, dl.rela_off + dl.rela_sz);
    std::vector<std::pair<uint64_t, uint64_t>> writable;
    for (auto& p : elf.ph) if (is_load(p.type)) writable.push_back({p.vaddr, p.vaddr + p.memsz});
    uint64_t bad = 0;
    std::vector<std::pair<uint64_t, uint64_t>> types;  // type -> count, in order of first appearance
    for (uint64_t o = 0; o < rela.size(); o += 24) {
        uint64_t off = rd64(rela, o), info = rd64(rela, o + 8);
        uint64_t ty = info & 0xffffffff, sym = info >> 32;
        auto it = std::find_if(types.begin(), types.end(), [&](auto& x) { return x.first == ty; });
        if (it == types.end()) types.push_back({ty, 1}); else it->second++;
        if (!std::any_of(writable.begin(), writable.end(), [&](auto& w) { return w.first <= off && off < w.second; })) bad++;
        if (sym && sym >= dl.nsym) errs.push_back("symbol index " + dec(sym) + " out of range");
    }
    if (bad) errs.push_back(dec(bad) + " relocations outside loadable segments");
    uint64_t jmp_n = slice(d, dl.jmprel_off, dl.jmprel_off + dl.jmprel_sz).size() / 24;
    J phs = J::arr();
    for (auto& p : elf.ph)
        phs.add(J::obj().set("type", hex(p.type)).set("flags", p.flags).set("offset", hex(p.off)).set("vaddr", hex(p.vaddr))
                    .set("filesz", hex(p.filesz)).set("memsz", hex(p.memsz)).set("align", hex(p.align)));
    J jt = J::obj();
    std::string types_repr = "{";
    for (size_t i = 0; i < types.size(); i++) {
        jt.set(dec(types[i].first), types[i].second);
        types_repr += (i ? ", " : "") + dec(types[i].first) + ": " + dec(types[i].second);
    }
    types_repr += "}";
    J je = J::arr();
    for (auto& e : errs) je.add(e);
    J v = J::obj();
    v.set("phnum", elf.phnum).set("program_headers", phs).set("dynamic_tags", uint64_t(dl.tags.size()))
        .set("import_libs", uint64_t(dl.libs.size())).set("needed_modules", uint64_t(dl.mods.size())).set("symbols", dl.nsym)
        .set("rela_entries", uint64_t(rela.size() / 24)).set("rela_types", jt).set("jmprel_entries", jmp_n).set("errors", je);
    log("validation: " + dec(elf.phnum) + " program headers, " + dec(rela.size() / 24) + " RELA (" + types_repr + "), " +
        dec(jmp_n) + " JMPREL, errors: " + (errs.empty() ? std::string("none") : repr_list(errs)));
    ok = errs.empty();
    return v;
}

}  // namespace

Image2ElfResult image2elf(const Image2ElfInputs& in, const std::function<void(const std::string&)>& log) {
    Image B = parse_image(in.build_image, in.build_path), A = parse_image(in.base_image, in.base_path);
    auto [elf_bytes, self_info] = unself(in.game, in.game_path);
    Elf elf(std::move(elf_bytes));
    if (elf.e_type != 0xfe10 || elf.e_machine != 62) fail("not an ET_SCE_DYNEXEC x86-64 ELF");
    if (elf.ph.size() < 2) fail("big3 ELF has too few program headers");
    const Ph text = elf.ph[0];
    size_t i_data = SIZE_MAX;
    for (size_t i = 0; i < elf.ph.size() && i_data == SIZE_MAX; i++) if (elf.ph[i].type == PT_LOAD && (elf.ph[i].flags & 2)) i_data = i;
    if (i_data == SIZE_MAX) fail("big3 ELF without a writable PT_LOAD");
    const Ph data = elf.ph[i_data];
    const uint64_t game_end = data.vaddr + data.memsz;
    // retail memory image of the game range
    Bytes retail(game_end, 0);
    for (size_t i = 0; i < elf.ph.size(); i++) {
        const Ph& p = elf.ph[i];
        if (is_load(p.type) && p.vaddr + p.filesz <= game_end) { Bytes s = elf.seg(i); std::copy(s.begin(), s.end(), retail.begin() + p.vaddr); }
    }
    const Bytes &bi = B.image, &ai = A.image;
    if (ai.size() < game_end || bi.size() < game_end) fail("image smaller than the game range");
    std::vector<std::array<uint64_t, 3>> want = {{text.vaddr, text.filesz, 5}, {elf.ph[1].vaddr, elf.ph[1].memsz, 4}, {data.vaddr, data.memsz, 6}};
    if (A.segs.size() < 3 || !std::equal(want.begin(), want.end(), A.segs.begin()))
        fail("base image segments 0..2 do not match this big3 ELF (different game build/region?)");

    // --- 1. base vs retail: PC-runtime patches we must not carry over
    const uint64_t helper_end = B.size;
    auto base_vs_retail = diff_ranges(ai, retail, 0, game_end);
    std::vector<std::pair<uint64_t, uint64_t>> fsgs, other;
    for (auto& r : base_vs_retail)
        (r.second - r.first == 1 && retail[r.first] == 0x64 && ai[r.first] == 0x65 ? fsgs : other).push_back(r);
    J keep_base = J::arr(), drop_base = J::arr();
    std::vector<std::pair<uint64_t, uint64_t>> keep_ranges, drop_ranges;
    for (auto& [s, e] : other) {
        uint64_t s4 = s >= 4 ? s - 4 : 0;
        auto hits = rel32_targets(slice(ai, s4, e + 4), int64_t(s4), int64_t(HELPER_LO), int64_t(helper_end));
        J jh = J::arr();
        for (auto& h : hits) jh.add(h);
        J item = J::obj().set("at", hex(s)).set("len", e - s).set("retail", hexbytes(slice(retail, s, e))).set("base", hexbytes(slice(ai, s, e))).set("branches_into_helper", jh);
        if (!hits.empty()) { keep_base.add(item); keep_ranges.push_back({s, e}); }
        else { drop_base.add(item); drop_ranges.push_back({s, e}); }
    }
    log("base vs retail: " + dec(fsgs.size()) + " fs->gs rewrites dropped, " + dec(drop_ranges.size()) + " PC-runtime patches dropped, " +
        dec(keep_ranges.size()) + " menu-shell patches kept");

    // --- 2. build vs base inside the game range
    Bytes patched = retail;
    auto build_vs_base = diff_ranges(bi, ai, 0, game_end);
    std::vector<bool> dropped(game_end, false);
    for (auto& r : fsgs) dropped[r.first] = true;
    J overl = J::arr();
    std::vector<std::string> overl_repr;
    std::vector<std::pair<uint64_t, uint64_t>> applied;
    for (auto& [s, e] : build_vs_base) {
        std::copy(bi.begin() + s, bi.begin() + e, patched.begin() + s);  // take the build bytes as the builder wrote them
        applied.push_back({s, e});
        for (auto& [ds, de] : drop_ranges)
            if (s < de && ds < e) {
                overl.add(J::obj().set("patch", hex(s)).set("runtime_patch", hex(ds)));
                overl_repr.push_back("{'patch': '" + hex(s) + "', 'runtime_patch': '" + hex(ds) + "'}");
            }
        for (uint64_t k = s; k < e; k++)  // a build patch re-stating a gs prefix: keep fs
            if (dropped[k] && bi[k] == 0x65 && retail[k] == 0x64) patched[k] = 0x64;
    }
    for (auto& [s, e] : keep_ranges) std::copy(ai.begin() + s, ai.begin() + e, patched.begin() + s);
    if (!overl.a.empty()) {
        std::string r = "[";
        for (size_t i = 0; i < overl_repr.size() && i < 6; i++) r += (i ? ", " : "") + overl_repr[i];
        log("WARNING: " + dec(overl.a.size()) + " build patches overlap PC-runtime patches: " + r + "]");
    }

    // --- 3. new segments (everything at/above HELPER_LO)
    std::vector<Seg> newsegs;
    for (auto& s : B.segs) if (s[0] >= HELPER_LO) newsegs.push_back({s[0], s[1], s[2]});
    if (newsegs.empty()) fail("no helper segments in the build image");
    // references from the game range into the PRX window would break on PS4 (modules load elsewhere)
    std::vector<std::string> prx_refs;
    auto add_refs = [&](const std::vector<std::string>& v) { prx_refs.insert(prx_refs.end(), v.begin(), v.end()); };
    for (auto& [s, e] : applied) { uint64_t s4 = s >= 4 ? s - 4 : 0; add_refs(rel32_targets(slice(bi, s4, e + 4), int64_t(s4), PRX_LO, PRX_HI)); }
    for (auto& g : newsegs) if (g.prot & 1) add_refs(rel32_targets(slice(bi, g.va, g.va + g.ln), int64_t(g.va), PRX_LO, PRX_HI));

    // --- 4. relocations
    Dynlib dl = read_dynlib(elf);
    std::set<std::array<uint64_t, 4>> base_recs(A.recs.begin(), A.recs.end());
    std::vector<std::pair<uint64_t, uint64_t>> rel_new;                // vaddr, target
    struct Imp { uint64_t va, k; std::string name; };
    std::vector<Imp> imp_new;
    struct Unres { uint64_t va; std::string slot, nid, lib; };
    std::vector<Unres> unresolved;
    J skipped = J::arr();
    for (auto& r : B.recs) {
        uint64_t va = r[0], kind = r[1], sym = r[2];
        bool is_new = !base_recs.count(r);
        if (!(va >= HELPER_LO || (is_new && va < game_end))) continue;
        if (kind == 0) {
            if (PRX_LO <= sym && sym < PRX_HI) {
                char b[64]; std::snprintf(b, sizeof b, "ptr@%llx->%llx", (unsigned long long)va, (unsigned long long)sym);
                prx_refs.push_back(b);
                continue;
            }
            rel_new.push_back({va, sym});
        } else if (kind == 1) {
            if (sym >= B.names.size()) fail("import record names a missing import");
            const std::string& name = B.names[sym];
            size_t h = name.find('#');
            if (h == std::string::npos || name.find('#', h + 1) != std::string::npos) fail("import name is not NID#library: " + name);
            std::string nid = name.substr(0, h), lib = name.substr(h + 1);
            auto it = dl.syms.find({nid, lib});
            if (it == dl.syms.end()) unresolved.push_back({va, hex(va), nid, lib});
            else imp_new.push_back({va, it->second, name});
        } else skipped.add(J::obj().set("va", hex(va)).set("kind", kind).set("sym", hex(sym)));
    }
    log("relocations: " + dec(rel_new.size()) + " relative, " + dec(imp_new.size()) + " imports resolved against big3, " +
        dec(unresolved.size()) + " imports for the plat layer (dlsym), " + dec(skipped.a.size()) + " skipped (type 2 = PC TLS)");
    // plat table segment: magic, count, two reserved words, 8 boot pointer slots, then {slot u64, nid[12], lib[20]}
    const uint64_t plat_va = PLAT_TABLE_VA;
    uint64_t seg_top = 0;
    for (auto& g : newsegs) seg_top = std::max(seg_top, g.va + g.ln);
    if (seg_top > plat_va) fail("helper segments reach past PLAT_TABLE_VA " + hex(plat_va));
    Bytes tbl(PLAT_MAGIC, PLAT_MAGIC + 8);
    std::vector<Imp> boot_slots;
    for (size_t b = 0; b < PLAT_BOOT_N; b++) {
        auto it = dl.syms.find({PLAT_BOOT[b].nid, PLAT_BOOT[b].lib});
        if (it == dl.syms.end()) fail(std::string("big3 does not import ") + PLAT_BOOT[b].fn + " (" + PLAT_BOOT[b].nid + ") - the plat layer cannot bootstrap");
        boot_slots.push_back({plat_va + 0x20 + boot_slots.size() * 8, it->second, PLAT_BOOT[b].fn});
    }
    put<uint64_t>(tbl, unresolved.size()); put<uint64_t>(tbl, 0); put<uint64_t>(tbl, 0);
    tbl.resize(tbl.size() + 8 * 8, 0);  // boot function pointers (relocated by the loader) and free slots
    for (auto& u : unresolved) {
        put<uint64_t>(tbl, u.va);
        std::string n = u.nid, l = u.lib;
        if (n.size() < 12) n.resize(12, '\0');
        if (l.size() < 20) l.resize(20, '\0');
        tbl.insert(tbl.end(), n.begin(), n.end());
        tbl.insert(tbl.end(), l.begin(), l.end());
    }
    tbl.resize(align_up(tbl.size(), 16), 0);
    newsegs.push_back({plat_va, tbl.size(), 6});
    for (auto& b : boot_slots) imp_new.push_back(b);

    // --- 5. assemble: original phdrs, dynlibdata with the RELA table moved to its end, new PT_LOADs at the end
    const size_t i_dld = dl.i_dld;
    const Ph dld = elf.ph[i_dld];
    Bytes old_rela = slice(elf.d, dl.rela_off, dl.rela_off + dl.rela_sz);
    Bytes add;
    for (auto& [va, t] : rel_new) { put<uint64_t>(add, va); put<uint64_t>(add, R_X86_64_RELATIVE); put<uint64_t>(add, t); }
    for (auto& m : imp_new) { put<uint64_t>(add, m.va); put<uint64_t>(add, (m.k << 32) | R_X86_64_64); put<uint64_t>(add, 0); }
    Bytes dld_bytes = elf.seg(i_dld);
    dld_bytes.resize(align_up(dld_bytes.size(), 16), 0);
    const uint64_t new_rela_off = dld_bytes.size();
    dld_bytes.insert(dld_bytes.end(), old_rela.begin(), old_rela.end());
    dld_bytes.insert(dld_bytes.end(), add.begin(), add.end());
    const uint64_t dyn_rel = elf.ph[dl.i_dyn].off - dld.off;
    for (auto& t : dl.tags) {  // DT_SCE_RELA / DT_SCE_RELASZ inside the dynamic section (which lies inside dld_bytes)
        uint64_t rel = t.at - dld.off;
        if (t.t == DT_SCE_RELA) { need(dld_bytes.size(), rel + 8, 8, "DT_SCE_RELA"); wr64(dld_bytes, rel + 8, new_rela_off); }
        if (t.t == DT_SCE_RELASZ) { need(dld_bytes.size(), rel + 8, 8, "DT_SCE_RELASZ"); wr64(dld_bytes, rel + 8, old_rela.size() + add.size()); }
    }
    std::vector<Ph> ph = elf.ph;
    const uint64_t phnum = ph.size() + newsegs.size(), phoff = 0x40;
    if (phoff + phnum * 56 > text.off) fail("program header table would overlap the text segment");
    if (text.off < 16) fail("text segment offset below the ELF ident");
    Bytes out(text.off, 0);
    std::copy(elf.d.begin(), elf.d.begin() + 16, out.begin());
    std::map<size_t, Bytes> pieces;  // phdr index -> bytes
    for (size_t i = 0; i < ph.size(); i++) {
        if (ph[i].type == PT_SCE_DYNLIBDATA) pieces[i] = dld_bytes;
        else if (is_load(ph[i].type) || ph[i].type == PT_SCE_COMMENT || ph[i].type == PT_SCE_VERSION) pieces[i] = elf.seg(i);
    }
    for (size_t i = 0; i < ph.size(); i++)  // the game's text/relro/data get the patched bytes
        if (is_load(ph[i].type) && ph[i].vaddr + ph[i].filesz <= game_end) pieces[i] = slice(patched, ph[i].vaddr, ph[i].vaddr + ph[i].filesz);
    std::vector<size_t> order;
    for (auto& kv : pieces) order.push_back(kv.first);
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return ph[a].off < ph[b].off; });
    for (size_t i : order) {
        Ph& p = ph[i];
        uint64_t al = (is_load(p.type) || p.type == PT_SCE_DYNLIBDATA) ? 0x4000 : 16;
        uint64_t cur = align_up(out.size(), al);
        if (p.type == PT_SCE_DYNLIBDATA) { p.off = cur; p.filesz = pieces[i].size(); p.memsz = 0; }
        else if (p.off != cur) {
            if (p.type == PT_SCE_COMMENT || p.type == PT_SCE_VERSION) p.off = cur;
            else fail("unexpected file offset change for phdr " + dec(i));
        }
        out.resize(cur, 0);
        out.insert(out.end(), pieces[i].begin(), pieces[i].end());
    }
    for (auto& p : ph)  // contained phdrs keep their offsets; PT_DYNAMIC moves with dynlibdata
        if (p.type == PT_DYNAMIC) p.off = ph[i_dld].off + dyn_rel;
    for (auto& g : newsegs) {
        uint64_t cur = align_up(out.size(), 0x4000);
        out.resize(cur, 0);
        Bytes blob = g.va == plat_va ? tbl : slice(bi, g.va, g.va + g.ln);
        uint64_t filesz = g.ln;
        if (!(g.prot & 1)) {  // trim trailing zeros of data segments
            uint64_t nz = blob.size();
            while (nz && blob[nz - 1] == 0) nz--;
            filesz = nz ? align_up(nz, 16) : 0;
        }
        out.insert(out.end(), blob.begin(), blob.begin() + std::min<uint64_t>(filesz, blob.size()));
        ph.push_back({PT_LOAD, g.prot, cur, g.va, g.va, filesz, g.ln, 0x4000});
    }
    // ELF header after the ident: type, machine, version 1, entry, phoff, no sections, flags, sizes
    wr16(out, 16, elf.e_type); wr16(out, 18, elf.e_machine); wr32(out, 20, 1); wr64(out, 24, elf.e_entry); wr64(out, 32, phoff);
    wr64(out, 40, 0); wr32(out, 48, elf.e_flags); wr16(out, 52, 0x40); wr16(out, 54, 56); wr16(out, 56, uint16_t(phnum));
    wr16(out, 58, 0); wr16(out, 60, 0); wr16(out, 62, 0);
    for (size_t i = 0; i < ph.size(); i++) {
        uint64_t o = phoff + i * 56;
        const Ph& p = ph[i];
        wr32(out, o, uint32_t(p.type)); wr32(out, o + 4, uint32_t(p.flags)); wr64(out, o + 8, p.off); wr64(out, o + 16, p.vaddr);
        wr64(out, o + 24, p.paddr); wr64(out, o + 32, p.filesz); wr64(out, o + 40, p.memsz); wr64(out, o + 48, p.align);
    }

    // --- report
    J inputs = J::obj();
    inputs.set("build", in.build_path).set("base", in.base_path).set("game", in.game_path).set("retail_self", self_info)
        .set("build_sha256", sha256_hex(bi.data(), bi.size())).set("base_sha256", sha256_hex(ai.data(), ai.size()));
    uint64_t patch_bytes = 0;
    J first = J::arr();
    for (size_t i = 0; i < applied.size(); i++) {
        patch_bytes += applied[i].second - applied[i].first;
        if (i < 40) first.add(J::arr().add(hex(applied[i].first)).add(applied[i].second - applied[i].first));
    }
    J jnew = J::arr();
    for (auto& g : newsegs) jnew.add(J::obj().set("vaddr", hex(g.va)).set("memsz", hex(g.ln)).set("prot", g.prot));
    J jimp = J::arr();
    for (auto& m : imp_new) jimp.add(J::obj().set("slot", hex(m.va)).set("sym", m.k).set("name", m.name));
    J junres = J::arr();
    for (auto& u : unresolved) junres.add(J::obj().set("slot", u.slot).set("nid", u.nid).set("lib", u.lib));
    std::sort(prx_refs.begin(), prx_refs.end());
    prx_refs.erase(std::unique(prx_refs.begin(), prx_refs.end()), prx_refs.end());
    J jprx = J::arr();
    for (auto& r : prx_refs) jprx.add(r);
    J jboot = J::arr();
    for (auto& b : boot_slots) jboot.add(J::obj().set("slot", hex(b.va)).set("fn", b.name));
    J report = J::obj();
    report.set("inputs", inputs).set("game_range", hex(game_end))
        .set("base_vs_retail", J::obj().set("fs_gs_dropped", uint64_t(fsgs.size())).set("pc_runtime_patches_dropped", drop_base).set("menu_shell_patches_kept", keep_base))
        .set("build_vs_base", J::obj().set("patch_ranges", uint64_t(applied.size())).set("bytes", patch_bytes).set("first", first).set("overlaps", overl))
        .set("new_segments", jnew)
        .set("relocations", J::obj().set("relative", uint64_t(rel_new.size())).set("imports_resolved", jimp).set("plat_unresolved", junres)
                                 .set("skipped", skipped).set("rela_moved_to", hex(new_rela_off)).set("rela_entries", uint64_t((old_rela.size() + add.size()) / 24)))
        .set("prx_window_references", jprx)
        .set("plat_table", J::obj().set("vaddr", hex(plat_va)).set("boot", jboot))
        .set("output", J::obj().set("file", in.out_elf_path).set("size", uint64_t(out.size())).set("sha256", sha256_hex(out.data(), out.size())));
    Image2ElfResult res;
    res.plat_json = dumps(J::obj().set("magic", "U3PLAT1").set("vaddr", hex(plat_va)).set("boot", jboot).set("unresolved", junres));
    bool ok = false;
    report.set("validation", validate(out, ok, log));
    res.report_json = dumps(report);
    log("wrote " + in.out_elf_path + " (" + dec(out.size()) + " bytes)");
    // the helper segments must round-trip byte for byte (program headers after the retail 11)
    Elf chk(out);
    for (size_t i = 11; i < chk.ph.size(); i++) {
        const Ph& p = chk.ph[i];
        if (p.vaddr < HELPER_LO || p.vaddr == plat_va) continue;
        if (slice(out, p.off, p.off + p.filesz) != slice(bi, p.vaddr, p.vaddr + p.filesz)) { log("MISMATCH helper segment " + hex(p.vaddr)); ok = false; }
    }
    log(std::string("helper segments round-trip: ") + (ok ? "ok" : "FAILED"));
    res.ok = ok;
    res.elf = std::move(out);
    return res;
}

}  // namespace ps4pkg

namespace ps4pkg {

// The ELF inside a retail SELF (or the plain ELF as it is): what the package maker rebuilds the executable from.
Bytes retail_elf(const Bytes& game, const std::string& path) {
    if (game.size() >= 4 && std::memcmp(game.data(), "\x7f" "ELF", 4) == 0) return game;
    return unself(game, path).first;
}

}  // namespace ps4pkg
