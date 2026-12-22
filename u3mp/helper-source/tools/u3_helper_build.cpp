// u3_helper_build.cpp: the Uncharted 3 multiplayer helper build, in C++ (replaces build_next.py, build_u3_pool_blob.py,
// build_u3_profile_probe.py and build_u3_bootstrap_probe.py; ported directly, output byte-identical for the shipped
// configuration).
//
//   u3_helper_build link [--no-high-bss] [--Os] [--region-d] <source.c> <out.bin>
//       P1: compile the freestanding helper (clang, the same line as before; U3MP_CLANG selects another clang) and
//       split-link the ELF object into the U3HX container <out.bin> and its manifest <out>.json.
//       --Os: compile with -Os instead of -O2 ("all" does that by itself for helpers v7.253 and later, ps3net/SPACE.md).
//       --region-d: link region D, version-2 container ("all": helpers v7.254 and later).
//   u3_helper_build image [--no-high-bss] <ref folder> <helper.bin> <lan loop 0|1|2> <out.bin> [--xp]
//       P2: the multiplayer image by reuse: the frozen reference image of the loop (<ref folder> = the shipped v7.212
//       build: boot-linked.bin / boot-loop-a.bin / boot-loop-b.bin and profile-helper.bin, all sha256-checked) with
//       the helper regions replaced by <helper.bin>'s (see "P2 image, by reuse").
//       --xp: with the PS3 crossplay hooks (add_xp_hooks; "all" adds them by itself for helpers v7.245 and later).
//       --ps3net: also kind 244 subs 26..30 (add_ps3net_hooks; "all": helpers v7.253 and later); implies --xp.
//       --anim16: also kind 244 subs 39 / 40 (add_anim16_hooks; "all": helpers v7.274 and later; needs the D segment).
//       --nmh48: also the Custom Game table with 48 maps per game type (add_nmh48; "all": helpers v7.286 and later).
//       --glass41: also kind 244 sub 41 on the script net event sender (add_glass_hook; "all": v7.287 and later).
//       --latejoin289: also the two late-join repairs of game code (add_late_join_fixes; "all": v7.289 and later).
//       --weaponnum290: also the PS3 weapon numbers in network events (add_weapon_number_fix; "all": v7.290 and later).
//       --legacy294: also legacy and the 1.19 badge mark on the scoreboard as PS3 1.19 (add_legacy_fix; "all": v7.294 and later).
//       A version-2 container (link --region-d) gets the D segment and its x-stub area by itself.
//   u3_helper_build all [--no-high-bss] <src folder> <new folder> [--install]
//       P3: copy the sources from <src folder> (outputs/builds/lan-lobby-v<new>-src) to <new folder>, P1 there, the
//       entry check against <src folder>/profile-helper.bin, then P2 three times from outputs/builds/lan-lobby-v7.212:
//       boot-linked.bin (LAN loop 0), boot-loop-a.bin (1), boot-loop-b.bin (2). --install points the three LAN test
//       launchers (.cmd files in the project folder, three levels above <new folder>) at the new build; it refuses
//       while the game is running.
//   u3_helper_build relink <earlier build folder> <helper.bin> <out folder> <new version>
//       P4: the new helper's build folder (link.json, build.json, menu-shell.json) from an earlier build folder of
//       v7.286 or later (u3mp/patcher/build/v*) and the container of P1, without the game or the reference images (see
//       "P4 relink"); how GitHub builds a helper (tools/ci_build_helper.sh). <out folder> may be the earlier folder
//       itself: everything is read before anything is written.
//   u3_helper_build relink-check <ref folder> <earlier image> <helper.bin>
//       P4 against P2 on the same inputs (test_u3_helper_build.sh, proof 3): <earlier image> relinked with <helper.bin>
//       must be P2's image of <helper.bin> (LAN loop 0, every hook of v7.294 on) byte for byte.
//   u3_helper_build link-game <earlier build folder> <helper.bin> <ref folder> <PS4 game folder> <out folder> <new version>
//       P5, for a helper that needs a new image hook (relink keeps the earlier image's): P2 with the hooks of <new
//       version> from the frozen v7.212 references (<ref folder>), then link.json against the menu shell made from the
//       PS4 game (copies of everything the shell holds), and build.json with the image hash. Needs the game: run by the
//       maintainer (ci_build_helper.sh with GAME and REF set), never on GitHub.
//   u3_helper_build own-bytes <build folder> <PS4 game folder>
//       the short stretches of the game that a build folder's link.json still holds become copies too (link-game does
//       that itself, relink keeps them); the image stays the same.
//
// High BSS (on unless --no-high-bss): P1 links .bss.u3ext.x3x (NOBITS) at rw2+EXT_HIGH_OFF, above everything kept at
// fixed rw2 offsets; P2 grows the rw2 segment to hold it. Without such a section both give the same bytes as before.
//
// Region D (helpers v7.254 on; "all" decides by the version, "link --region-d" by hand; ps3net/IMPL-v7.254-regionD.md):
// one more rx segment at 0x2258000 (rw2 + 0x140000): a second x-stub area (0x8000, 256 slots), then the helper's
// sections .text.d / .rodata.d (and .text.d.* / .rodata.d.*) at 0x2260000, limit 0x40000. High BSS may then grow up to
// the Custom Game table's room below the D segment (0x48000 instead of 0xc000; see add_nmh48). P1 writes a version-2 U3HX container (two more header words: D delta, D
// size; D's bytes last); P2 appends the D segment to the segment table (one entry more) whenever the container is
// version 2. Version-1 containers (every helper before v7.254) build exactly as before.
//
// Only the shipped configuration is built: U3MP_N033=2, U3MP_ONLINE_MM=1 (build.json "env"), LAN loop 0 / 1 / 2. Hard
// checks: X (the first object of .bss.u3ext) at rw2+0 (P1), the first helper code bytes unchanged, the frozen inputs'
// hashes, every region within its limit (A 0xe000, B EXT_CODE_SIZE-0x8000, low C 0x60000, high C 0xc000).
//
// Build (MSYS2 clang64), from the Uncharted_Collection_MP folder: u3mp/helper-source/tools/build_u3_helper_build.sh of the launcher repository
// (the importer's mpimage.cpp gives parse_g3, common.cpp the files, hashes and process runner)
#include "mpimage.hpp"
#include "../../ps4pkg-source/held_runs.h"

#ifdef _WIN32
#include <windows.h>
#endif

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <optional>
#include <regex>
#include <sstream>
#include <tuple>
#include <unordered_map>

#include <zlib.h>

namespace u3hb {

using u3imp::Bytes;
namespace fs = std::filesystem;
using i64 = long long;

[[noreturn]] void fail(const std::string &m) { throw std::runtime_error(m); }
void need(bool c, const std::string &m) {
    if (!c) fail(m);
}
std::string hx(i64 v) {
    char b[32];
    std::snprintf(b, sizeof b, v < 0 ? "-0x%llx" : "0x%llx", (unsigned long long)(v < 0 ? -v : v));
    return b;
}

// ------------------------------------------------------------------------------------------------ bytes
Bytes H(std::string_view hex) {   // bytes.fromhex (spaces ignored)
    Bytes b;
    int hi = -1;
    for (char c : hex) {
        if (c == ' ') continue;
        int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (v < 0) fail("bad hex text");
        if (hi < 0) hi = v;
        else b.push_back(uint8_t(hi << 4 | v)), hi = -1;
    }
    if (hi >= 0) fail("odd hex text");
    return b;
}
Bytes le(uint64_t v, int n) {
    Bytes b(n);
    for (int i = 0; i < n; i++) b[i] = uint8_t(v >> (8 * i));
    return b;
}
Bytes I32(i64 v) {   // struct.pack('<i')
    need(v >= -0x80000000LL && v <= 0x7fffffffLL, "rel32 out of range: " + hx(v));
    return le(uint64_t(v), 4);
}
Bytes U32(i64 v) {   // '<I'
    need(v >= 0 && v <= 0xffffffffLL, "u32 out of range");
    return le(uint64_t(v), 4);
}
Bytes U64(uint64_t v) { return le(v, 8); }   // '<Q'
Bytes operator+(Bytes a, const Bytes &b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}
Bytes &operator+=(Bytes &a, const Bytes &b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}
Bytes slice(const Bytes &b, i64 from, i64 to) {   // b[from:to]
    need(from >= 0 && from <= to && size_t(to) <= b.size(), "slice out of range");
    return Bytes(b.begin() + from, b.begin() + to);
}
void put(Bytes &buf, i64 off, const Bytes &w) {   // buf[off:off+len(w)] = w, inside buf
    need(off >= 0 && size_t(off) + w.size() <= buf.size(), "write out of range at " + hx(off));
    std::copy(w.begin(), w.end(), buf.begin() + off);
}
void pack_i32(Bytes &w, i64 pos, i64 v) { put(w, pos, I32(v)); }   // struct.pack_into('<i')
void pack_u64(Bytes &w, i64 pos, uint64_t v) { put(w, pos, U64(v)); }
uint64_t rd(const Bytes &b, i64 pos, int n) {   // little-endian unsigned read
    need(pos >= 0 && size_t(pos) + n <= b.size(), "read out of range at " + hx(pos));
    uint64_t v = 0;
    for (int i = n - 1; i >= 0; i--) v = v << 8 | b[pos + i];
    return v;
}
i64 rdi32(const Bytes &b, i64 pos) { return i64(int32_t(uint32_t(rd(b, pos, 4)))); }
bool any(const Bytes &buf, i64 o, i64 n) {   // any(buf[o:o+n])
    for (i64 i = o; i < o + n && size_t(i) < buf.size(); i++)
        if (buf[i]) return true;
    return false;
}
std::string tohex(const Bytes &b) {
    static const char *d = "0123456789abcdef";
    std::string s;
    for (uint8_t c : b) s += d[c >> 4], s += d[c & 15];
    return s;
}
// ------------------------------------------------------------------------------------------------ JSON (Python's json.dumps(indent=2) layout)
struct JKV;   // one object member (key, value); a struct, not std::pair, so the vector below may hold it before J is complete (libstdc++ needs that)
struct J {
    enum K { Num, Str, Arr, Obj } k = Num;
    i64 n = 0;
    std::string s;
    std::vector<J> a;
    std::vector<JKV> o;
};
struct JKV {
    std::string first;
    J second;
};
J jn(i64 v) { J j; j.n = v; return j; }
J js(const std::string &v) { J j; j.k = J::Str; j.s = v; return j; }
std::string jstr(const std::string &s) {
    std::string r = "\"";
    for (unsigned char c : s) {
        if (c == '"') r += "\\\"";
        else if (c == '\\') r += "\\\\";
        else if (c == '\n') r += "\\n";
        else if (c == '\r') r += "\\r";
        else if (c == '\t') r += "\\t";
        else if (c < 0x20 || c >= 0x7f) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); r += b; }   // ASCII text only here
        else r += char(c);
    }
    return r + "\"";
}
void jdump(const J &j, int ind, std::string &out, const char *nl) {
    const std::string pad(ind + 2, ' '), end(ind, ' ');
    switch (j.k) {
    case J::Num: out += std::to_string(j.n); break;
    case J::Str: out += jstr(j.s); break;
    case J::Arr:
        if (j.a.empty()) { out += "[]"; break; }
        out += "[";
        for (size_t i = 0; i < j.a.size(); i++) { out += (i ? "," : ""); out += nl + pad; jdump(j.a[i], ind + 2, out, nl); }
        out += nl + end + "]";
        break;
    case J::Obj:
        if (j.o.empty()) { out += "{}"; break; }
        out += "{";
        for (size_t i = 0; i < j.o.size(); i++) {
            out += (i ? "," : "");
            out += nl + pad + jstr(j.o[i].first) + ": ";
            jdump(j.o[i].second, ind + 2, out, nl);
        }
        out += nl + end + "}";
        break;
    }
}

// ------------------------------------------------------------------------------------------------ P1 split link
// Regions: A = .text.entry first, then every other read-only section (flat blob at rx+0x1000, limit 0xe000);
// B = .text.ext* / .rodata.ext* (second code segment rx2, EXT_CODE_DELTA after A); C = writable sections, .bss.u3ext
// first so that X sits at rw2+0 (ext data segment rw2, EXT_DATA_DELTA after A). PC-relative relocations between the
// regions use those fixed deltas (the image build checks them). U3HX container: {"U3HX", u32 version 1, a_size, b_delta,
// b_size, c_delta, c_size, c_init} (32 bytes), A, B, the first c_init bytes of C (the rest of C is zero); version 2
// (region D, v7.254 on): {"U3HX", u32 2, the same six words, d_delta, d_size} (40 bytes), A, B, C's initial bytes, D. Absolute
// relocations (kind 1, writable data only) are helper-relative and listed in the .data.u3fix table for u3_fix_apply().
const i64 EXT_CODE_DELTA = 0x13000;   // rx2 - helper = (rw + 0x4000) - (rx + 0x1000), rw = rx + 0x10000
const i64 EXT_CODE_SIZE = 0xb0000;    // rw2 = image 0x2118000
const i64 EXT_DATA_DELTA = EXT_CODE_DELTA + EXT_CODE_SIZE;   // rw2 = rx2 + EXT_CODE_SIZE
const i64 EXT_DATA_SIZE = 0x60000;    // u3_lan_profiles.c CIN_LIST_OFF must equal this
const i64 HELPER_LIMIT = 0xe000;
// high BSS: .bss.u3ext.x3x (NOBITS) at rw2 + EXT_HIGH_OFF, after everything the image and the helper keep at fixed ext
// offsets (film lists CIN_LIST_OFF..+0x4d000, film buffers ..0xed000, NetMenuHost table 0xed000 (from v7.286 its
// record high bytes; the table itself at NMH_OFF), character-parts maps 0xf0000); region C is then [0, EXT_DATA_SIZE) + [EXT_HIGH_OFF, c_size), c_size = EXT_HIGH_OFF + the high part
const i64 EXT_HIGH_OFF = 0xf4000, EXT_HIGH_SIZE = 0xc000;
// region D (v7.254 on): the D segment at rw2 + D_SEG_OFF (rx) holds the second x-stub area (D_XSTUB bytes), then the
// helper's region D (.text.d / .rodata.d, limit D_SIZE). The room between high C's old limit and the Custom Game
// table below the D segment (NMH_OFF, v7.286 on; add_nmh48) is high C's new limit (EXT_HIGH_SIZE_D), so the rw2 segment
// can grow up to the table and never into it.
const i64 D_SEG_OFF = 0x140000, D_XSTUB = 0x8000, D_SIZE = 0x40000;
const i64 EXT_D_DELTA = EXT_DATA_DELTA + D_SEG_OFF + D_XSTUB;   // region D - helper (0x20b000)
const i64 NMH_OFF = D_SEG_OFF - 0x4000;                         // the Custom Game table T (v7.286 on), 0x4000 bytes
const i64 EXT_HIGH_SIZE_D = NMH_OFF - EXT_HIGH_OFF;             // 0x48000 (0x4c000 before v7.286; no helper used more)
bool d_section(const std::string &n) {   // .text.d, .rodata.d and their .<anything> subsections
    for (const std::string p : {".text.d", ".rodata.d"})
        if (n.compare(0, p.size(), p) == 0 && (n.size() == p.size() || n[p.size()] == '.')) return true;
    return false;
}

struct Reloc {
    i64 offset, target, kind;
    std::string name;
};
struct Linked {
    Bytes blob;
    std::vector<Reloc> relocs;
    i64 a_size = 0, b_size = 0, c_size = 0, d_size = 0, abs_fixups = 0;
    i64 x_offset = -1;   // where .bss.u3ext sits in region C (-1: missing, -2: not in C)
};

// region_d (v7.254 on): .text.d* / .rodata.d* go to region D, high BSS may use EXT_HIGH_SIZE_D, and the container is
// version 2 ({..., c_init, d_delta, d_size}, 40 bytes, then A, B, C's initial bytes, D)
Linked link_object(const Bytes &raw, bool high_bss, bool region_d = false) {
    need(raw.size() >= 64 && std::memcmp(raw.data(), "\x7f" "ELF\x02\x01", 6) == 0, "expected little-endian ELF64 object");
    const i64 shoff = rd(raw, 40, 8);
    const i64 shsize = rd(raw, 58, 2), count = rd(raw, 60, 2), namesindex = rd(raw, 62, 2);
    need(shsize == 64, "unsupported section headers");
    struct Sec { i64 name, type, flags, addr, offset, size, link, info, align, entsize; };
    std::vector<Sec> sec(count);
    for (i64 i = 0; i < count; i++) {
        const i64 p = shoff + i * 64;
        sec[i] = {i64(rd(raw, p, 4)), i64(rd(raw, p + 4, 4)), i64(rd(raw, p + 8, 8)), i64(rd(raw, p + 16, 8)), i64(rd(raw, p + 24, 8)),
                  i64(rd(raw, p + 32, 8)), i64(rd(raw, p + 40, 4)), i64(rd(raw, p + 44, 4)), i64(rd(raw, p + 48, 8)), i64(rd(raw, p + 56, 8))};
    }
    auto data = [&](i64 i) { return slice(raw, sec[i].offset, sec[i].offset + sec[i].size); };
    const Bytes names = data(namesindex);
    auto cstr = [](const Bytes &b, i64 at) {
        std::string s;
        while (size_t(at) < b.size() && b[at]) s += char(b[at++]);
        need(size_t(at) < b.size(), "unterminated name");
        return s;
    };
    auto name = [&](i64 i) { return cstr(names, sec[i].name); };
    std::vector<i64> allocated;
    for (i64 i = 0; i < count; i++)
        if (sec[i].flags & 2 && sec[i].size) allocated.push_back(i);
    std::stable_sort(allocated.begin(), allocated.end(), [&](i64 x, i64 y) {   // .text.entry first, then .bss.u3ext (X at rw2+0)
        auto key = [&](i64 i) { return std::make_tuple(name(i) != ".text.entry", name(i) != ".bss.u3ext", i); };
        return key(x) < key(y);
    });
    need(!allocated.empty() && name(allocated[0]) == ".text.entry", "missing entry section");
    auto region = [&](i64 i) {
        const std::string n = name(i);
        if (sec[i].flags & 1) return high_bss && n == ".bss.u3ext.x3x" && sec[i].type == 8 ? 3 : 2;   // SHF_WRITE -> C (x3x: high C)
        need(sec[i].type == 1, "unexpected NOBITS read-only section " + n);
        if (d_section(n)) {
            need(region_d, "section " + n + " belongs to region D, which helpers v7.254 and later have (link --region-d)");
            return 4;
        }
        return n.rfind(".text.ext", 0) == 0 || n.rfind(".rodata.ext", 0) == 0 ? 1 : 0;
    };
    Bytes blobs[5];
    const i64 base[5] = {0, EXT_CODE_DELTA, EXT_DATA_DELTA, EXT_DATA_DELTA + EXT_HIGH_OFF, EXT_D_DELTA};
    std::map<i64, std::pair<int, i64>> place;
    i64 cinit = 0;
    Linked out;
    for (i64 i : allocated) {
        const int r = region(i);
        Bytes &b = blobs[r];
        const i64 align = std::max<i64>(1, sec[i].align);
        b.resize(b.size() + (align - i64(b.size()) % align) % align, 0);
        place[i] = {r, i64(b.size())};
        if (name(i) == ".bss.u3ext") out.x_offset = r == 2 ? i64(b.size()) : -2;
        if (sec[i].type == 8) b.resize(b.size() + sec[i].size, 0);   // NOBITS: zero fill
        else {
            b += data(i);
            if (r == 2) cinit = i64(b.size());
        }
    }
    std::map<i64, i64> off;
    for (auto &[i, rp] : place) off[i] = base[rp.first] + rp.second;
    std::vector<i64> fixups;
    i64 fix_sec = -1;
    for (i64 i : allocated)
        if (name(i) == ".data.u3fix") { fix_sec = i; break; }
    for (i64 i = 0; i < count; i++) {
        const Sec &s = sec[i];
        if (s.type != 4) continue;
        if (!place.count(s.info)) {
            if (!(sec[s.info].flags & 2)) continue;   // relocations of a non-allocated section
            fail("relocation to unplaced section");
        }
        const Bytes symbols = data(s.link), strings = data(sec[s.link].link), rel = data(i);
        for (i64 p = 0; p < s.size; p += 24) {
            const i64 o = rd(rel, p, 8);
            const uint64_t info = rd(rel, p + 8, 8);
            const i64 addend = i64(rd(rel, p + 16, 8));
            const i64 index = i64(info >> 32), kind = i64(info & 0xffffffff);
            const i64 symname = rd(symbols, index * 24, 4), section = rd(symbols, index * 24 + 6, 2);
            const i64 value = i64(rd(symbols, index * 24 + 8, 8));
            const std::string sym = cstr(strings, symname);
            if (!off.count(section) || (kind != 1 && kind != 2 && kind != 4))
                fail("unsupported or external relocation: kind " + std::to_string(kind) + ", symbol " + sym + ", in " + name(s.info));
            const i64 target = off[section] + value, at = off[s.info] + o;
            auto [r, local] = place[s.info];
            local += o;
            if (kind == 1) {   // R_X86_64_64: helper-relative now, run-time address after u3_fix_apply() (plat.h); writable data only
                if (r != 2) fail("absolute relocation in read-only section " + name(s.info) + " -> " + sym);
                pack_u64(blobs[r], local, uint64_t(target + addend));
                fixups.push_back(at);
            } else pack_i32(blobs[r], local, target + addend - at);
            out.relocs.push_back({at, target, kind, sym});
        }
    }
    if (!fixups.empty()) {
        need(fix_sec >= 0, std::to_string(fixups.size()) + " absolute relocations but no .data.u3fix table (plat.h u3_fix)");
        auto [fr, fo] = place[fix_sec];
        const i64 cap = sec[fix_sec].size / 8 - 1;
        need(i64(fixups.size()) <= cap, std::to_string(fixups.size()) + " absolute relocations, u3_fix holds " + std::to_string(cap));
        pack_u64(blobs[fr], fo, fixups.size());
        std::sort(fixups.begin(), fixups.end());
        for (size_t k = 0; k < fixups.size(); k++) pack_u64(blobs[fr], fo + 8 + i64(k) * 8, uint64_t(fixups[k]));
    } else if (fix_sec >= 0) {
        auto [fr, fo] = place[fix_sec];
        pack_u64(blobs[fr], fo, 0);
    }
    const Bytes &a = blobs[0], &b = blobs[1], &c = blobs[2], &d = blobs[4];
    const i64 high_limit = region_d ? EXT_HIGH_SIZE_D : EXT_HIGH_SIZE;
    out.a_size = i64(a.size()), out.b_size = i64(b.size()), out.d_size = i64(d.size()), out.abs_fixups = i64(fixups.size());
    out.c_size = blobs[3].empty() ? i64(c.size()) : EXT_HIGH_OFF + i64(blobs[3].size());
    need(out.a_size <= HELPER_LIMIT, "helper region A is " + hx(out.a_size) + " bytes, limit " + hx(HELPER_LIMIT));
    need(out.b_size <= EXT_CODE_SIZE, "helper region B is " + hx(out.b_size) + " bytes, limit " + hx(EXT_CODE_SIZE));
    need(i64(c.size()) <= EXT_DATA_SIZE, "helper region C is " + hx(i64(c.size())) + " bytes, limit " + hx(EXT_DATA_SIZE));
    need(i64(blobs[3].size()) <= high_limit, "helper high BSS is " + hx(i64(blobs[3].size())) + " bytes, limit " + hx(high_limit));
    need(out.d_size <= D_SIZE, "helper region D is " + hx(out.d_size) + " bytes, limit " + hx(D_SIZE));
    if (!blobs[3].empty())
        std::fprintf(stderr, "region C: low %s of %s, high %s of %s\n", hx(i64(c.size())).c_str(), hx(EXT_DATA_SIZE).c_str(),
                     hx(i64(blobs[3].size())).c_str(), hx(high_limit).c_str());
    if (region_d) std::fprintf(stderr, "region D: %s of %s\n", hx(out.d_size).c_str(), hx(D_SIZE).c_str());
    if (b.empty() && c.empty() && d.empty()) { out.blob = a; return out; }
    // memory trap (v7.55): X, the first object of .bss.u3ext, must sit at rw2+0, where the image build writes ExtState fields
    need(out.x_offset == 0, "X is not at rw2+0: .bss.u3ext " + std::string(out.x_offset == -1 ? "missing" : "not first in region C"));
    out.blob = H("55334858") + U32(region_d ? 2 : 1) + U32(out.a_size) + U32(EXT_CODE_DELTA) + U32(out.b_size) + U32(EXT_DATA_DELTA) +
               U32(out.c_size) + U32(cinit);
    if (region_d) out.blob += U32(EXT_D_DELTA) + U32(out.d_size);
    out.blob += a + b + slice(c, 0, cinit) + d;
    return out;
}

struct Split {   // split_blob: A, B, B delta, C size, C initial bytes, C delta; version 2: D, D delta
    Bytes a, b;
    i64 b_delta = EXT_CODE_DELTA, c_size = 0;
    Bytes c_init;
    i64 c_delta = EXT_DATA_DELTA;
    i64 version = 0;   // 0: a plain helper blob (A only)
    Bytes d;
    i64 d_delta = 0;
};
Split split_blob(const Bytes &blob) {
    Split s;
    if (blob.size() < 4 || std::memcmp(blob.data(), "U3HX", 4) != 0) { s.a = blob; return s; }
    need(blob.size() >= 32, "bad U3HX helper container");
    const i64 version = rd(blob, 4, 4), na = rd(blob, 8, 4), bd = rd(blob, 12, 4), nb = rd(blob, 16, 4), cd = rd(blob, 20, 4),
              nc = rd(blob, 24, 4), ci = rd(blob, 28, 4);
    need((version == 1 || (version == 2 && blob.size() >= 40)) && ci <= nc, "bad U3HX helper container");
    const i64 h = version == 2 ? 40 : 32, dd = version == 2 ? rd(blob, 32, 4) : 0, nd = version == 2 ? rd(blob, 36, 4) : 0;
    need(i64(blob.size()) == h + na + nb + ci + nd, "bad U3HX helper container");
    s.a = slice(blob, h, h + na), s.b = slice(blob, h + na, h + na + nb), s.c_init = slice(blob, h + na + nb, h + na + nb + ci);
    s.d = slice(blob, h + na + nb + ci, i64(blob.size()));
    s.b_delta = bd, s.c_size = nc, s.c_delta = cd, s.version = version, s.d_delta = dd;
    return s;
}

std::string win_path(std::string p) {   // str(Path(p)) on Windows; unchanged elsewhere
#ifdef _WIN32
    std::replace(p.begin(), p.end(), '/', '\\');
#endif
    return p;
}

// the clang that compiles the helper (U3MP_CLANG, else MSYS2's on Windows and "clang" elsewhere) and the ld.lld beside it
#ifdef _WIN32
constexpr const char *DEFAULT_CLANG = "C:/msys64/clang64/bin/clang.exe", *LLD_NAME = "ld.lld.exe";
#else
constexpr const char *DEFAULT_CLANG = "clang", *LLD_NAME = "ld.lld";
#endif

// compile <source> (relative or absolute, as given) and link it; writes <out>, <out>.json (CRLF, as Python's write_text)
// size = true: -Os (helpers v7.253 on), else -O2 as every older helper; region_d: region D (v7.254 on)
void p1_link(const std::string &source, const std::string &out, const fs::path &cwd, bool high_bss, bool size, bool region_d = false) {
    const char *env_clang = std::getenv("U3MP_CLANG");
    const std::string clang = win_path(env_clang && *env_clang ? env_clang : DEFAULT_CLANG);
    const fs::path outp = cwd / u3imp::P(out);
    fs::create_directories(outp.parent_path());
    const std::string obj = u3imp::S(fs::path(u3imp::P(out)).replace_extension(".o"));
    // a .cpp helper (v7.278 on) is C++; BearSSL (u3_bearssl.inc, third-party C, unchanged) is then its own C unit, and
    // ld.lld -r joins the two objects into the one object the link takes. A .c helper (before) is one C unit.
    const bool cxx = fs::path(source).extension() == ".cpp";
    const std::vector<std::string> flags = {"--target=x86_64-unknown-elf", size ? "-Os" : "-O2", "-ffreestanding", "-fno-builtin", "-fPIC",
                                            "-mno-red-zone", "-mno-sse", "-fno-stack-protector", "-fno-asynchronous-unwind-tables",
                                            "-fno-jump-tables"};
    std::vector<std::string> command;   // the main source's compile line (profile-helper.json)
    auto compile = [&](const std::vector<std::string> &lang, const std::string &in, const std::string &o) {
        std::vector<std::string> line = {clang};
        line.insert(line.end(), lang.begin(), lang.end());
        line.insert(line.end(), flags.begin(), flags.end());
        line.insert(line.end(), {"-c", in, "-o", o});
        if (in == source) command = line;
        const int rc = u3imp::run(line, cwd, {}, [](const std::string &l) { std::fprintf(stderr, "%s\n", l.c_str()); });
        if (rc) fail("compile failed (" + std::to_string(rc) + "): " + in);
    };
    if (!cxx) {
        compile({"-x", "c", "-std=c11"}, source, obj);
    } else {
        const std::string main_o = u3imp::S(fs::path(u3imp::P(out)).replace_extension(".main.o"));
        const std::string bssl_o = u3imp::S(fs::path(u3imp::P(out)).replace_extension(".bearssl.o"));
        // BearSSL's unit as the helper's C file held it: after <stdint.h> / <stddef.h>, size first (plat_tls.inc, v7.106);
        // the unit file goes next to the source, so "u3_bearssl.inc" is found beside it
        const std::string bssl = u3imp::S(fs::path(u3imp::P(source)).parent_path() / "u3_bearssl.unit.c");
        u3imp::write_text(cwd / u3imp::P(bssl), "#include <stdint.h>\n#include <stddef.h>\n"
                                                "#pragma clang attribute push (__attribute__((minsize)), apply_to = function)\n"
                                                "#include \"u3_bearssl.inc\"\n"
                                                "#pragma clang attribute pop\n");
        compile({"-x", "c++", "-std=c++20", "-fno-exceptions", "-fno-rtti", "-fno-threadsafe-statics", "-Wno-deprecated-volatile"}, source,
                main_o);
        compile({"-x", "c", "-std=c11"}, bssl, bssl_o);
        const std::string lld = u3imp::S(fs::path(u3imp::P(clang)).parent_path() / LLD_NAME);
        const int rc = u3imp::run({lld, "-m", "elf_x86_64", "-r", main_o, bssl_o, "-o", obj}, cwd, {}, [](const std::string &l) { std::fprintf(stderr, "%s\n", l.c_str()); });
        if (rc) fail("ld.lld -r failed (" + std::to_string(rc) + ")");
    }
    const Linked L = link_object(u3imp::read_bytes(cwd / u3imp::P(obj)), high_bss, region_d);
    u3imp::write_bytes(outp, L.blob);
    J m;
    m.k = J::Obj;
    m.o.push_back({"source_sha256", js(u3imp::sha256_hex(u3imp::read_bytes(cwd / u3imp::P(source))))});
    m.o.push_back({"blob_sha256", js(u3imp::sha256_hex(L.blob))});
    m.o.push_back({"bytes", jn(i64(L.blob.size()))});
    J reg;
    reg.k = J::Obj;
    reg.o = {{"a_size", jn(L.a_size)}, {"b_size", jn(L.b_size)}, {"c_size", jn(L.c_size)}, {"b_delta", jn(EXT_CODE_DELTA)},
             {"c_delta", jn(EXT_DATA_DELTA)}, {"abs_fixups", jn(L.abs_fixups)}};
    if (region_d) reg.o.insert(reg.o.end(), {{"d_size", jn(L.d_size)}, {"d_delta", jn(EXT_D_DELTA)}});
    m.o.push_back({"regions", reg});
    m.o.push_back({"entry_offset", jn(0)});
    J rl;
    rl.k = J::Arr;
    for (const Reloc &r : L.relocs) {
        J e;
        e.k = J::Obj;
        e.o = {{"offset", jn(r.offset)}, {"target", jn(r.target)}, {"kind", jn(r.kind)}, {"name", js(r.name)}};
        rl.a.push_back(e);
    }
    m.o.push_back({"relocations", rl});
    J cmd;
    cmd.k = J::Arr;
    for (const auto &c : command) cmd.a.push_back(js(c));
    m.o.push_back({"command", cmd});
    std::string text;
    jdump(m, 0, text, "\r\n");
    u3imp::write_text(fs::path(outp).replace_extension(".json"), text);
    J shown = m;
    shown.o.erase(shown.o.begin() + 5);   // printed without the relocation list, as before
    std::string s;
    jdump(shown, 0, s, "\n");
    std::printf("%s\n", s.c_str());
}

// ------------------------------------------------------------------------------------------------ P2 image, by reuse
// The game patches, hooks and stubs of the multiplayer image do not depend on the helper's contents, only on its fixed
// addresses and region limits. So the image is the frozen reference image of the LAN loop (the shipped v7.212 image,
// made by the original builder) with the helper regions replaced: A at helper (rx+0x1000), B at rx2, C at rw2, each
// exactly as P1 linked it (P1 resolves every helper-internal relocation for these fixed addresses; absolute ones are
// helper-relative and fixed at run time by u3_fix_apply()). Inside the helper regions the old builder wrote only a few
// fields of X (rw2+0, .bss.u3ext, zero in every container): their window is found by comparing the reference image
// with the reference container, and kept. Every other byte of the image stays as it is.
//
// G3PROBE5 prepared image: header (size of the flat image at +8, segment count at +24), module and other tables, the
// segment table (u64 va, u64 length, u64 prot per segment), names / imports / relocations, then the flat image itself
// (image offset = va). A segment is grown by its table entry; the flat image grows with zeros when the segment ends
// beyond it.
const char *REF_HELPER_SHA256 = "38f875dc28169b3561eddb668b2af539a30ca4b30b472ea992e4f31ebdb98da1";   // v7.212 profile-helper.bin
const char *REF_IMAGE_SHA256[3] = {"58857d8b1c1d84a57c3939c2784aa582b5fdeb2a62acc7b72fcdbfd422c12dd6",    // boot-linked.bin
                                   "46d4fa4dbf746720345a0280653bf55172e8e7b757fb2b88630099485e6b4fd4",    // boot-loop-a.bin
                                   "631d9470fead27d94db8925ab130ec97886c4f89ae83c317938eafa6acbaef12"};   // boot-loop-b.bin
const char *REF_IMAGE_NAME[3] = {"boot-linked.bin", "boot-loop-a.bin", "boot-loop-b.bin"};
const i64 RX = 0x2054000, RW = RX + 0x10000, HELPER = RX + 0x1000, RX2 = RW + 0x4000, RW2 = RX2 + EXT_CODE_SIZE;
const i64 XSTUB = 0x8000;            // x-stub area: the last XSTUB bytes of the ext code segment (builder stubs, kept)
const i64 B_LIMIT = EXT_CODE_SIZE - XSTUB;
const i64 EXT_SEG = 0xf4000;         // length of the rw2 segment in the reference image
const i64 PAGE = 0x4000;
const i64 D_SEG = RW2 + D_SEG_OFF;   // 0x2258000: the D segment (v7.254 on): x-stub area 2, then region D at D_HELPER
const i64 D_HELPER = D_SEG + D_XSTUB;   // 0x2260000
const i64 SEG_MAX = 64;              // gow3_pc probe.c: at most 64 segments

struct ImageOptions {
    bool high_bss = true;   // allow region C beyond EXT_SEG (high BSS at EXT_HIGH_OFF): grow the rw2 segment
    bool xp_hooks = false;  // v7.245 on: the PS3 crossplay value stubs (add_xp_hooks); older helpers build as before
    bool ps3net_hooks = false;  // v7.253 on: subs 26..29 (add_ps3net_hooks), after the crossplay stubs
    bool anim16_hooks = false;  // v7.274 on: subs 39 / 40 (add_anim16_hooks), D x-stub slots after the v7.254 ones
    bool nmh48 = false;         // v7.286 on: the Custom Game table with 48 maps per game type (add_nmh48)
    bool glass41 = false;       // v7.287 on: sub 41 on the script net event sender (add_glass_hook), D x-stub slot
    bool latejoin289 = false;   // v7.289 on: the late-join player list and kill handler repairs (add_late_join_fixes)
    bool weaponnum290 = false;  // v7.290 on: weapon numbers in network events as PS3 1.19 (add_weapon_number_fix)
    bool legacy294 = false;     // v7.294 on: legacy and the 1.19 badge mark on the scoreboard as PS3 1.19 (add_legacy_fix)
};

struct Seg {
    i64 va, len, prot;
};
std::vector<Seg> segments(const Bytes &raw) {
    const u3imp::G3Layout g = u3imp::parse_g3(raw);
    std::vector<Seg> s;
    for (uint64_t i = 0; i < g.ns; i++) {
        const i64 p = i64(g.segpos + i * 24);
        s.push_back({i64(rd(raw, p, 8)), i64(rd(raw, p + 8, 8)), i64(rd(raw, p + 16, 8))});
    }
    return s;
}
// the flat image covers [0, end): grow it with zeros (never shrinks)
void cover(Bytes &raw, i64 end) {
    const u3imp::G3Layout g = u3imp::parse_g3(raw);
    if (end <= i64(g.size)) return;
    raw.resize(raw.size() + size_t(end - i64(g.size)), 0);
    pack_u64(raw, 8, uint64_t(end));
    u3imp::parse_g3(raw);
}
void no_overlap(const std::vector<Seg> &segs, i64 skip, i64 va, i64 len) {
    for (i64 j = 0; j < i64(segs.size()); j++)
        if (j != skip && segs[j].va < va + len && va < segs[j].va + segs[j].len)
            fail("segment " + hx(va) + "+" + hx(len) + " overlaps segment " + hx(segs[j].va) + "+" + hx(segs[j].len));
}
// grow the segment at va to len bytes (memory = file bytes in this format)
void grow_segment(Bytes &raw, i64 va, i64 len) {
    const std::vector<Seg> segs = segments(raw);
    i64 k = -1;
    for (i64 j = 0; j < i64(segs.size()); j++)
        if (segs[j].va == va) k = j;
    need(k >= 0, "no segment at " + hx(va));
    if (len <= segs[k].len) return;
    no_overlap(segs, k, va, len);
    pack_u64(raw, i64(u3imp::parse_g3(raw).segpos + k * 24 + 8), uint64_t(len));
    cover(raw, va + len);
}
// one more segment {va, len, prot} after the last table entry. The table is read as a stream: the names, relocations
// and the flat image behind it move up by 24 bytes (image offsets = va do not change), the count at +24 grows by one,
// and the flat image grows with zeros to cover the new segment.
void add_segment(Bytes &raw, i64 va, i64 len, i64 prot) {
    const u3imp::G3Layout g = u3imp::parse_g3(raw);
    need(va % PAGE == 0 && len > 0 && len % PAGE == 0 && prot >= 0 && prot <= 7, "bad new segment " + hx(va) + "+" + hx(len));
    need(i64(g.ns) + 1 <= SEG_MAX, "the image would have more than " + std::to_string(SEG_MAX) + " segments");
    no_overlap(segments(raw), -1, va, len);
    const Bytes e = U64(uint64_t(va)) + U64(uint64_t(len)) + U64(uint64_t(prot));
    raw.insert(raw.begin() + std::ptrdiff_t(g.namespos), e.begin(), e.end());
    pack_u64(raw, 24, g.ns + 1);
    cover(raw, va + len);
}
struct Regions {   // a U3HX container's regions as they sit in memory (C zero-extended to c_size)
    Bytes a, b, c;
    i64 c_init = 0;
    bool has_d = false;   // version-2 container (v7.254 on): the image gets the D segment
    Bytes d;
};
Regions regions_of(const Bytes &container) {
    const Split s = split_blob(container);
    need(!s.b.empty() || s.c_size, "the helper is not a U3HX split-link container");
    need(s.b_delta == EXT_CODE_DELTA && s.c_delta == EXT_DATA_DELTA, "helper linked for another segment layout");
    need(s.version != 2 || s.d_delta == EXT_D_DELTA, "helper region D linked for another address");
    Regions r{s.a, s.b, s.c_init, i64(s.c_init.size()), s.version == 2, s.d};
    r.c.resize(size_t(s.c_size), 0);
    return r;
}

// x-stub slots (0x80 bytes each; free = all zero in the image): the rx2 x-stub area from 0x2115c00 on, then the four
// spare slots 0x2115800..0x2115a00 (v7.253 sub 30), then, in images with the D segment (v7.254 on), the 256 slots of
// the D x-stub area 0x2258000..0x2260000. Hooks take them in this order, so every hook keeps its v7.253 address.
struct XSlots {
    const Bytes &img;
    i64 ip;
    bool d;   // the image has the D segment
    i64 next = 0x2115c00, spare = 0x2115800, dn = D_SEG;
    static constexpr i64 AREA_END = 0x2118000, SPARE_END = 0x2115a00;
    i64 take(i64 site) {
        auto first_free = [&](i64 &at, i64 end) {
            while (at + 0x80 <= end && any(img, ip + at, 0x80)) at += 0x80;
            if (at + 0x80 > end) return i64(-1);
            at += 0x80;
            return at - 0x80;
        };
        i64 s = first_free(next, AREA_END);
        if (s < 0) s = first_free(spare, SPARE_END);
        if (s < 0 && d) s = first_free(dn, D_HELPER);
        need(s >= 0, "no free x-stub slot for the hook at " + hx(site));
        return s;
    }
    i64 take_d(const char *what) {   // a slot of the D x-stub area only (v7.254 subs 37 / 38: keep the rx2 spares)
        while (d && dn + 0x80 <= D_HELPER && any(img, ip + dn, 0x80)) dn += 0x80;
        need(d && dn + 0x80 <= D_HELPER, std::string("no free D x-stub slot for ") + what);
        dn += 0x80;
        return dn - 0x80;
    }
    int free_in(i64 from, i64 end) const {   // free slots left in [from, end)
        int n = 0;
        for (i64 at = from; at + 0x80 <= end; at += 0x80) n += !any(img, ip + at, 0x80);
        return n;
    }
};

// v7.222: the geometry-particle submesh draw (PS4 0xf67769, call 0xe99fc0: six register and three stack arguments) is
// wrapped in a new x-stub at 0x2115a00 (a free part of the x-stub area): kind 244 sub 6 before the call (r10 = the
// submesh, rdi), the call itself with its three stack arguments copied, kind 244 sub 7 after it. The ring tint
// (u3x_fixes.cpp) gives ring-type effects their particle colour as vertex input 4 for exactly that draw. The dispatch
// block (save the registers and the FPU state, call the helper entry, restore) is the one of the existing ring stub at
// 0x2113880, with its three rip-relative fields moved to the new place. Every byte replaced is checked first.
void add_submesh_draw_hook(Bytes &img, i64 ip) {
    const i64 SITE = 0xf67769, DRAW = 0xe99fc0, OLD = 0x2113880, STUB = 0x2115a00, BASE_T = 0, PS_T = 0x2064100,
              ENTRY = 0x2055000, BLOCK = 0x58;
    auto p = [&](i64 va) { return img.data() + ip + va; };
    auto get32 = [](const uint8_t *q) { int32_t v; std::memcpy(&v, q, 4); return i64(v); };
    auto put32 = [](uint8_t *q, i64 v) { const int32_t w = int32_t(v); std::memcpy(q, &w, 4); };
    const uint8_t site[5] = {0xe8, 0x52, 0x28, 0xf3, 0xff};   // call 0xe99fc0
    need(!std::memcmp(p(SITE), site, 5), "submesh draw call site differs");
    const uint8_t *blk = p(OLD);
    need(blk[0] == 0x55 && blk[BLOCK - 1] == 0x5d && blk[0x21] == 0x48 && blk[0x31] == 0x48 && blk[0x38] == 0xe8 &&
             OLD + 0x28 + get32(blk + 0x24) == BASE_T && OLD + 0x38 + get32(blk + 0x34) == PS_T &&
             OLD + 0x3d + get32(blk + 0x39) == ENTRY,
         "ring stub at 0x2113880 differs");
    need(!any(img, ip + STUB, 0x100), "x-stub area at 0x2115a00 not free");
    Bytes s;
    auto block = [&]() {
        const i64 here = STUB + i64(s.size());
        const size_t o = s.size();
        s.insert(s.end(), blk, blk + BLOCK);
        put32(&s[o + 0x24], BASE_T - (here + 0x28));
        put32(&s[o + 0x34], PS_T - (here + 0x38));
        put32(&s[o + 0x39], ENTRY - (here + 0x3d));
    };
    s += H("41bb06000000 4989fa");                          // mov r11d, 6; mov r10, rdi
    block();
    s += H("4883ec28");                                     // sub rsp, 0x28: the three stack arguments, aligned
    s += H("4c8b5c2430 4c891c24 4c8b5c2438 4c895c2408 4c8b5c2440 4c895c2410");   // copy [rsp+0x30..0x40] to [rsp..0x10]
    s += H("e8") + I32(DRAW - (STUB + i64(s.size()) + 5));  // call 0xe99fc0
    s += H("4883c428 41bb07000000 4d31d2");                 // add rsp, 0x28; mov r11d, 7; xor r10, r10
    block();
    s += H("c3");                                           // ret
    need(s.size() <= 0x100, "submesh draw stub too long");
    std::copy(s.begin(), s.end(), p(STUB));
    const Bytes call = H("e8") + I32(STUB - (SITE + 5));
    std::copy(call.begin(), call.end(), p(SITE));
}

// v7.225 (issue #58): the guest handlers of the two NPC spawn events, PS4 0x70ca50 (type 0x30) and 0x70c600 (type 0x66),
// are a bare ret followed by 15 bytes of padding. Each ret becomes a jmp to its own x-stub (0x2115b00 / 0x2115b80):
// kind 244 sub 8 / 9 with r10 = the event (rdi), through the dispatch block of the ring stub at 0x2113880, then ret. The
// helper (u3x_npc_spawn_event) spawns the NPC as the PS3 game's handler does. Every byte replaced is checked first.
void add_npc_spawn_hooks(Bytes &img, i64 ip) {
    const i64 OLD = 0x2113880, BASE_T = 0, PS_T = 0x2064100, ENTRY = 0x2055000, BLOCK = 0x58;
    auto p = [&](i64 va) { return img.data() + ip + va; };
    auto put32 = [](uint8_t *q, i64 v) { const int32_t w = int32_t(v); std::memcpy(q, &w, 4); };
    const uint8_t handler[16] = {0xc3, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x2e, 0x0f, 0x1f, 0x84, 0, 0, 0, 0, 0};
    const uint8_t *blk = p(OLD);
    const struct { i64 site, stub; int sub; } hooks[2] = {{0x70ca50, 0x2115b00, 8}, {0x70c600, 0x2115b80, 9}};
    for (const auto &h : hooks) {
        need(!std::memcmp(p(h.site), handler, 16), "NPC spawn handler at " + hx(h.site) + " differs");
        need(!any(img, ip + h.stub, 0x80), "x-stub area at " + hx(h.stub) + " not free");
        Bytes s = H("41bb") + I32(h.sub) + H("4989fa");          // mov r11d, sub; mov r10, rdi (the event)
        const size_t o = s.size();
        s.insert(s.end(), blk, blk + BLOCK);
        const i64 here = h.stub + i64(o);
        put32(&s[o + 0x24], BASE_T - (here + 0x28));
        put32(&s[o + 0x34], PS_T - (here + 0x38));
        put32(&s[o + 0x39], ENTRY - (here + 0x3d));
        s += H("c3");                                           // ret
        need(s.size() <= 0x80, "NPC spawn stub too long");
        std::copy(s.begin(), s.end(), p(h.stub));
        const Bytes jmp = H("e9") + I32(h.stub - (h.site + 5));
        std::copy(jmp.begin(), jmp.end(), p(h.site));
    }
}

// The entry value stub at stub (one 0x80-byte x-stub slot) for the function at site whose first n bytes are a standard
// frame prologue: kind 244 with r11 = sub; the helper gets the saved registers {r11, r10, r9, r8, rdi, rsi, rdx, rcx, rax};
// answer 1 = return at once (rax = the saved rax), 0 = run the function: its moved prologue at stub + 0x64, then a jmp
// back behind it. The site's first n bytes become a jmp to the stub (int3 padding).
void entry_value_stub(Bytes &img, i64 ip, i64 site, i64 n, i64 stub, int sub) {
    const i64 BASE_T = 0, PS_T = 0x2064100, ENTRY = 0x2055000, TRAMP = 0x64;
    uint8_t *f = img.data() + ip + site;
    Bytes s = H("41bb") + I32(sub);                                                  // mov r11d, sub
    s += H("554889e5 50515256574150415141524153 4883e4f0 4881ec00020000 480fae0424");
    s += H("488d3d") + I32(BASE_T - (stub + i64(s.size()) + 7));                    // lea rdi, [image base]
    s += H("488d75b8 baf4000000");                                                  // lea rsi, [rbp-0x48]; mov edx, 244
    s += H("488d0d") + I32(PS_T - (stub + i64(s.size()) + 7));                      // lea rcx, [state]
    s += H("e8") + I32(ENTRY - (stub + i64(s.size()) + 5));                         // call the helper
    s += H("480fae0c24 488d65b8 488945b8 415b415a41594158 5f5e5a5958 5d 4d85db 7401 c3");
    need(i64(s.size()) == TRAMP, "value stub head is not 0x64 bytes");
    s.insert(s.end(), f, f + n);                                                    // the moved prologue
    s += H("e9") + I32(site + n - (stub + i64(s.size()) + 5));                      // back into the function
    need(s.size() <= 0x80, "value stub too long");
    std::copy(s.begin(), s.end(), img.begin() + std::ptrdiff_t(ip + stub));
    Bytes j = H("e9") + I32(stub - (site + 5));
    while (i64(j.size()) < n) j += H("cc");
    std::copy(j.begin(), j.end(), f);
}

// v7.245 (PS3 crossplay, u3x_fixes.cpp "v7.245 xp"): value stubs on the entries of the PS4 event functions whose bits
// differ for a PS3 peer: Write / Read of types 2, 8, 9, 24, 58 and 59, the event factory and type 99's Read. Each stub
// (the free 0x80-byte x-stub slots from 0x2115c00 on, in order; the area ends at 0x2118000) is the value stub of the old
// builder with the sub id in r11: kind 244, the helper gets the saved registers {r11, r10, r9, r8, rdi, rsi, rdx, rcx,
// rax}; answer 1 = return (rax = the saved rax), 0 = run the function. The function's own first instructions follow at
// stub + 0x64 and jump back behind them: the helper calls that to run the function itself (it finds the stub through
// the jmp at the entry). Only a standard frame prologue is moved (push rbp; mov rbp, rsp; then push r8..r15, push reg,
// or sub rsp, imm): every byte is checked first. A function that does not start so keeps its code (printed); the
// helper sees no jmp there and leaves that type in the PC layout.
void add_xp_hooks(Bytes &img, i64 ip) {
    const i64 BASE_T = 0, PS_T = 0x2064100, ENTRY = 0x2055000, FIRST = 0x2115c00, AREA_END = 0x2118000;
    auto p = [&](i64 va) { return img.data() + ip + va; };
    const struct { i64 site; int sub; } hooks[] = {
        {0x71c8b0, 10}, {0x71cd80, 11},   // type 2 LoadLevel Write / Read
        {0x6fa1c0, 12}, {0x6facb0, 13},   // type 8 EmitGrenade
        {0x6f7ee0, 14}, {0x6f8cd0, 15},   // type 9 GrenadeExplode
        {0x710af0, 16}, {0x711670, 17},   // type 24 AssignTeamDesc
        {0x709dc0, 18}, {0x70b3c0, 19},   // type 58 Message
        {0x709740, 20}, {0x709890, 21},   // type 59 Event (party / game messages)
        {0x6c2b50, 22},                   // the event factory (type)
        {0x707d40, 23},                   // type 99 SyncPlayers Read
    };
    i64 next = FIRST;
    for (const auto &h : hooks) {
        const uint8_t *f = p(h.site);
        i64 n = 0;
        if (f[0] == 0x55 && f[1] == 0x48 && f[2] == 0x89 && f[3] == 0xe5) {
            if (f[4] == 0x41 && f[5] >= 0x50 && f[5] <= 0x57) n = 6;                    // push r8..r15
            else if (f[4] >= 0x50 && f[4] <= 0x57) n = 5;                              // push reg
            else if (f[4] == 0x48 && f[5] == 0x83 && f[6] == 0xec) n = 8;              // sub rsp, imm8
            else if (f[4] == 0x48 && f[5] == 0x81 && f[6] == 0xec) n = 11;             // sub rsp, imm32
        }
        if (!n) {
            std::fprintf(stderr, "xp hook %s (sub %d): no frame prologue the stub can move, not hooked\n", hx(h.site).c_str(), h.sub);
            continue;
        }
        while (next + 0x80 <= AREA_END && any(img, ip + next, 0x80)) next += 0x80;   // slots other stubs hold
        const i64 stub = next;
        next += 0x80;
        need(stub + 0x80 <= AREA_END && !any(img, ip + stub, 0x80), "no free x-stub slot for xp hook " + hx(h.site));
        entry_value_stub(img, ip, h.site, n, stub, h.sub);
    }
    // type 58 Message: its two entries already hold an older hook, so its PS3 tail is handled at the ends of its Write and
    // Read (SPEC-final 1): an x-stub as add_npc_spawn_hooks makes (kind 244 sub 24 / 25 with r10 = the bit stream, r9 =
    // the event, the dispatch block of the ring stub at 0x2113880), then the moved instructions and a jmp back.
    //   Write 0x70b3b1: pop rbx; pop r12; pop r14 (r12 = stream, r14 = event), back to 0x70b3b6;
    //   Read 0x70c5e4: mov [r14+0x68], bl; pop rbx (r15 = stream, r14 = event), back to 0x70c5e9.
    const i64 OLD = 0x2113880, BLOCK = 0x58;
    auto put32 = [](uint8_t *q, i64 v) { const int32_t w = int32_t(v); std::memcpy(q, &w, 4); };
    auto get32 = [](const uint8_t *q) { int32_t v; std::memcpy(&v, q, 4); return i64(v); };
    const uint8_t *blk = p(OLD);
    need(blk[0] == 0x55 && blk[BLOCK - 1] == 0x5d && OLD + 0x28 + get32(blk + 0x24) == BASE_T &&
             OLD + 0x38 + get32(blk + 0x34) == PS_T && OLD + 0x3d + get32(blk + 0x39) == ENTRY,
         "ring stub at 0x2113880 differs");
    const struct { i64 site; int sub; const char *code, *regs; } tails[2] = {
        {0x70b3b1, 24, "5b415c415e", "4d89e2 4d89f1"},   // mov r10, r12; mov r9, r14
        {0x70c5e4, 25, "41885e685b", "4d89fa 4d89f1"},   // mov r10, r15; mov r9, r14
    };
    for (const auto &t : tails) {
        const Bytes code = H(t.code);
        if (!std::equal(code.begin(), code.end(), p(t.site))) {
            std::fprintf(stderr, "xp hook %s (sub %d): the bytes there differ, not hooked\n", hx(t.site).c_str(), t.sub);
            continue;
        }
        while (next + 0x80 <= AREA_END && any(img, ip + next, 0x80)) next += 0x80;
        const i64 stub = next;
        next += 0x80;
        need(stub + 0x80 <= AREA_END && !any(img, ip + stub, 0x80), "no free x-stub slot for xp hook " + hx(t.site));
        Bytes s = H("41bb") + I32(t.sub) + H(t.regs);
        const size_t o = s.size();
        s.insert(s.end(), blk, blk + BLOCK);
        const i64 here = stub + i64(o);
        put32(&s[o + 0x24], BASE_T - (here + 0x28));
        put32(&s[o + 0x34], PS_T - (here + 0x38));
        put32(&s[o + 0x39], ENTRY - (here + 0x3d));
        s += code;                                                                      // the moved instructions
        s += H("e9") + I32(t.site + i64(code.size()) - (stub + i64(s.size()) + 5));    // back
        need(s.size() <= 0x80, "xp tail stub too long");
        std::copy(s.begin(), s.end(), p(stub));
        const Bytes j = H("e9") + I32(stub - (t.site + 5));
        std::copy(j.begin(), j.end(), p(t.site));
    }
}

// the length of a standard frame prologue at f that a value stub can move (push rbp; mov rbp, rsp; then push r8..r15,
// push reg, or sub rsp, imm), 0 for anything else
i64 frame_prologue(const uint8_t *f) {
    if (f[0] != 0x55 || f[1] != 0x48 || f[2] != 0x89 || f[3] != 0xe5) return 0;
    if (f[4] == 0x41 && f[5] >= 0x50 && f[5] <= 0x57) return 6;
    if (f[4] >= 0x50 && f[4] <= 0x57) return 5;
    if (f[4] == 0x48 && f[5] == 0x83 && f[6] == 0xec) return 8;
    if (f[4] == 0x48 && f[5] == 0x81 && f[6] == 0xec) return 11;
    return 0;
}

// v7.274 (u3x_fixes.cpp anim16): type 16, the player state message, copies its animation bit stream byte by byte in
// memory order, so a PS3 player got every 32-bit word of it turned round. Entry value stubs (entry_value_stub, kind 244
// with r11 = sub) on its Write 0x718a00 (sub 39) and Read 0x71a010 (sub 40), in the next D x-stub slots (after the
// v7.254 ones, so every older hook keeps its address); the helper turns the words for a PS3 connection and runs the
// function itself, or answers 0 (the function runs as it is). A function without a movable prologue stops the build.
void add_anim16_hooks(Bytes &img, i64 ip, bool d_area) {
    need(d_area, "type 16 hooks need the D segment (helpers v7.254 and later)");
    XSlots slots{img, ip, d_area};
    for (const auto &h : {std::pair<i64, int>{0x718a00, 39}, std::pair<i64, int>{0x71a010, 40}}) {
        const i64 n = frame_prologue(img.data() + ip + h.first);
        need(n > 0, "type 16 function at " + hx(h.first) + " has no frame prologue the stub can move");
        entry_value_stub(img, ip, h.first, n, slots.take_d(h.second == 39 ? "sub 39" : "sub 40"), h.second);
    }
}

// v7.287 (u3x_fixes.cpp glass_local, spec coop_mon_glass.md): an entry value stub (kind 244, sub 41) on the script net
// event sender 0x6b8890 (net-send-event / net-send-event-to-host), in the next D x-stub slot (after the type 16 ones, so
// every older hook keeps its address). The helper answers 0 (the function runs as it is) for every call but the co-op
// Monastery glass event to the music object, which it sends on and also delivers locally. A function without a
// movable prologue stops the build.
void add_glass_hook(Bytes &img, i64 ip, bool d_area) {
    need(d_area, "the net event sender hook needs the D segment (helpers v7.254 and later)");
    XSlots slots{img, ip, d_area};
    const i64 site = 0x6b8890, n = frame_prologue(img.data() + ip + site);
    need(n > 0, "the net event sender at " + hx(site) + " has no frame prologue the stub can move");
    entry_value_stub(img, ip, site, n, slots.take_d("sub 41"), 41);
}

// v7.289: two repairs of PS4 game code that a late joiner ran into (a fault in the kill handler, one to two minutes
// after joining a running Custom Game). No helper call: both are a few instructions. Every byte replaced is checked.
//  1. The player list of a late join (process 0x712010, list flag at event + 0x18) leaves a player record that is
//     already there untouched (0x7124d0: "not made now"), so it never gets its team, loadout or score entry. The helper
//     makes the host's record before the list comes (the handshake needs it, with team "none" as PS3 makes it), so on
//     the joiner the host stayed without a team. The 12 bytes at 0x7124d0 become a jmp to a stub in the next D x-stub
//     slot: a record that is there but has no team (+0x21c = -1) counts as made now, every other one as before.
//  2. The kill handler 0x7350c0 compares the leading team (-1 on a tie) with the record's team and, when equal, reads
//     that team's score with the index widened without its sign (0x736cbb mov edx, eax; imul rdx, rdx, 0x130): with
//     -1 the address is 1.3 TB off. PS3 computes it in 32 bits and reads the entry before the table. The 9 bytes become
//     cdqe; imul rdx, rax, 0x130 (the sign kept, as PS3; eax is not read as 64 bits afterwards).
void add_late_join_fixes(Bytes &img, i64 ip, bool d_area) {
    need(d_area, "the late-join repairs need the D segment (helpers v7.254 and later)");
    auto p = [&](i64 va) { return img.data() + ip + va; };
    auto check = [&](i64 va, const Bytes &want, const char *what) {
        need(std::equal(want.begin(), want.end(), p(va)), std::string(what) + " at " + hx(va) + " differs");
    };
    const i64 LIST = 0x7124d0, LIST_ON = 0x7124f8, KILL = 0x736cbb;
    check(LIST, H("31c0 4c8b65c0 4c8b7dd0 eb1c"), "player list: record already there");
    XSlots slots{img, ip, d_area};
    const i64 stub = slots.take_d("the player list repair");
    Bytes s = H("4183bd1c020000ff 0f94c0 0fb6c0");   // cmp dword [r13+0x21c], -1; sete al; movzx eax, al
    s += H("4c8b65c0 4c8b7dd0");                      // mov r12, [rbp-0x40]; mov r15, [rbp-0x30] (the moved instructions)
    s += H("e9") + I32(LIST_ON - (stub + i64(s.size()) + 5));
    std::copy(s.begin(), s.end(), p(stub));
    const Bytes j = H("e9") + I32(stub - (LIST + 5)) + H("cccccccccccccc");
    std::copy(j.begin(), j.end(), p(LIST));
    check(KILL, H("89c2 4869d230010000"), "kill handler: team score index");
    const Bytes k = H("4898 4869d030010000");         // cdqe; imul rdx, rax, 0x130
    std::copy(k.begin(), k.end(), p(KILL));
}

// v7.290: the weapon numbers in network events, as PS3 1.19 numbers them. An event carries a weapon as a 6-bit number:
// the fixed kinds first, then the script's weapon list (symbol 0x9e354807) in its own order. PS4's event code has the
// conversion inline 40 times with 19 fixed kinds (list entry k = 19 + k); PS3 1.19 has 20 (the 20th is 0x2daa4324;
// list entry k = 20 + k). So every weapon of the list arrived one off: a PC player's rifle was the PS3's rocket
// launcher (the list entry before it). Each of the 40 sites looks the list up with mov edi, 0x9e354807;
// call 0x11f2e30: the call now goes to one stub in the next D x-stub slot (the value stub head with sub 42, then a jmp
// to the game's lookup for answer 0). The helper (u3x_fixes.cpp, weapon_numbers) answers with a list that has
// 0x2daa4324 ahead of the script's weapons, so number 19 + k is the PS3's weapon for every k and both directions.
// The two sites outside event code (0x6799c5, 0x7ad3f6: the weapon number of a kill record, never sent) keep the
// game's list, as does everything else that reads it (the per-weapon tables are searched by its order).
void add_weapon_number_fix(Bytes &img, i64 ip, bool d_area) {
    need(d_area, "the weapon number fix needs the D segment (helpers v7.254 and later)");
    const i64 LOOKUP = 0x11f2e30, BASE_T = 0, PS_T = 0x2064100, ENTRY = 0x2055000;
    static const i64 sites[40] = {   // each: mov edi, 0x9e354807 (5 bytes), then the call of LOOKUP
        0x6aba97, 0x6ac149, 0x6ac714, 0x6acf26, 0x6aedc0, 0x6af0d7, 0x6af8cf, 0x6aff5c, 0x6b016e, 0x6b053f,
        0x6b100f, 0x6b38e3, 0x6b3944, 0x6b7971, 0x6ba81f, 0x6c18ff, 0x6c1bc5, 0x6c82d0, 0x6c8650, 0x6cd2df,
        0x6cd782, 0x6dbed7, 0x6e1d1f, 0x6e4a0d, 0x6eb26d, 0x6eefdb, 0x6f098a, 0x6f2833, 0x6f2cfe, 0x6f334c,
        0x6f6f5d, 0x6f7511, 0x6f9cb2, 0x6fb98e, 0x6fbc56, 0x70729f, 0x7075af, 0x714089, 0x71f9cf, 0x71fa19};
    auto p = [&](i64 va) { return img.data() + ip + va; };
    XSlots slots{img, ip, d_area};
    const i64 stub = slots.take_d("the weapon number list");
    Bytes s = H("41bb") + I32(42);                                                   // mov r11d, 42
    s += H("554889e5 50515256574150415141524153 4883e4f0 4881ec00020000 480fae0424");
    s += H("488d3d") + I32(BASE_T - (stub + i64(s.size()) + 7));                    // lea rdi, [image base]
    s += H("488d75b8 baf4000000");                                                  // lea rsi, [rbp-0x48]; mov edx, 244
    s += H("488d0d") + I32(PS_T - (stub + i64(s.size()) + 7));                      // lea rcx, [state]
    s += H("e8") + I32(ENTRY - (stub + i64(s.size()) + 5));                         // call the helper
    s += H("480fae0c24 488d65b8 488945b8 415b415a41594158 5f5e5a5958 5d 4d85db 7401 c3");
    s += H("e9") + I32(LOOKUP - (stub + i64(s.size()) + 5));                        // answer 0: the game's lookup
    need(s.size() <= 0x80, "weapon number stub too long");
    std::copy(s.begin(), s.end(), p(stub));
    for (const i64 site : sites) {
        // two sites keep a register in between (0x6acf2b mov r13, rcx; 0x6af8d4 mov r14, r10): the call is 3 bytes on
        const i64 at = site + (site == 0x6acf26 || site == 0x6af8cf ? 8 : 5);
        const Bytes sym = H("bf0748359e"), want = H("e8") + I32(LOOKUP - (at + 5));
        need(std::equal(sym.begin(), sym.end(), p(site)) && std::equal(want.begin(), want.end(), p(at)),
             "weapon list lookup at " + hx(site) + " differs");
        const Bytes call = H("e8") + I32(stub - (at + 5));
        std::copy(call.begin(), call.end(), p(at));
    }
}

// v7.294: a player's legacy (prestige) on the scoreboard, as PS3 1.19 keeps it (ps3net/SPEC-v7.294-scoreboard-legacy.md).
// The player list message carries one byte per player: legacy in bits 0..2, the 1.19 badge mark in bit 3. PS3 1.19
// stores the two apart in the player record; PS4 has no mark and stores the whole byte as the legacy, so a player with
// the mark (every PS3 1.19 player may have it, and this helper's players) got "legacy 13" and the scoreboard drew the
// plain level badge. Three repairs of game code, no helper call, each a stub in the next D x-stub slot; every byte
// replaced is checked:
//  1. The player list (process 0x712010) at 0x71261c: legacy = byte & 7 to record + 0x208, the mark = bit 3 to
//     record + 0x20a (the byte PS4 leaves unused where PS3 has the mark).
//  2. The score record of a player (0x7a6409; it copies record + 0x208 and + 0x209 to score record + 0xc and + 0xd)
//     also copies record + 0x20a to score record + 0xe, PS3's place for the mark.
//  3. The scoreboard's level cell (0x639f46) puts the mark (score record + 0xe) into bit 30 of the rank value, next to
//     the star in bit 31, as PS3 builds that value. The helper draws the badge from it (rank_icon_as_texture).
void add_legacy_fix(Bytes &img, i64 ip, bool d_area) {
    need(d_area, "the legacy repairs need the D segment (helpers v7.254 and later)");
    auto p = [&](i64 va) { return img.data() + ip + va; };
    XSlots slots{img, ip, d_area};
    auto patch = [&](i64 site, const Bytes &old, Bytes stub_code, const char *what) {
        need(std::equal(old.begin(), old.end(), p(site)), std::string(what) + " at " + hx(site) + " differs");
        const i64 stub = slots.take_d(what);
        stub_code += H("e9") + I32(site + i64(old.size()) - (stub + i64(stub_code.size()) + 5));
        need(stub_code.size() <= 0x80, std::string(what) + ": stub too long");
        std::copy(stub_code.begin(), stub_code.end(), p(stub));
        Bytes j = H("e9") + I32(stub - (site + 5));
        while (j.size() < old.size()) j += H("cc");
        std::copy(j.begin(), j.end(), p(site));
    };
    // mov al, [r12+r15+0x20e]; shr al, 3; and al, 1; mov [r13+0x20a], al;
    // mov al, [r12+r15+0x20e]; and al, 7; mov [r13+0x208], al
    patch(0x71261c, H("438a843c0e020000 41888508020000"),
          H("438a843c0e020000 c0e803 2401 4188850a020000 438a843c0e020000 2407 41888508020000"),
          "player list: legacy byte");
    // the two moved stores (al, ah); ror rax, 16; mov [rcx+rdx+0x50fa], al; rol rax, 16
    patch(0x7a6409, H("888411f8500000 88a411f9500000"),
          H("888411f8500000 88a411f9500000 48c1c810 888411fa500000 48c1c010"), "score record: legacy and star");
    // cmp byte [rsi+rcx+0x50f2], 0; je +5; or eax, 0x40000000; then the moved star test
    patch(0x639f46, H("80bc0ef150000000 b900000080 7502 31c9 09c8"),
          H("80bc0ef250000000 7405 0d00000040 80bc0ef150000000 b900000080 7502 31c9 09c8"),
          "scoreboard level cell: star bit");
}

// v7.286 (u3x_fixes.cpp G37, spec G37_find_game.md 3.3): the Custom Game table T gets PS3 1.19's room of 48 maps per
// game type (PS4's own layout has 32: with the Lab maps, Team Deathmatch lists 34). A game type slot becomes
// 8 + 48 * 0x18 = 0x488 bytes, PS3's stride (PS4: 0x308), so T (8 + 11 slots = 0x31e0 bytes) no longer fits the 0x3000
// at rw2+0xed000, where the hat-row arrays follow at +0xf0000. T moves to rw2+NMH_OFF, the last 0x4000 below the D
// segment (high BSS stops below it, EXT_HIGH_SIZE_D); the rw2 segment grows to hold it. PS4's table code reaches T
// through 11 'lea r, [T]' and the data pointer at 0x16e3140 (a relocation record: its addend), all pointed at the new
// place, and walks it with fixed strides, all of them in 0x7503c0..0x754e10 and changed here:
//   - the 16 'imul r, r, 0x308' and 13 'add r, 0x308' take 0x488;
//   - the static clear of the map counts (0x7511a3..0x7511db: mov byte [rax + 0xc + k * 0x308], 0 for k = 1..9) takes
//     0xc + k * 0x488;
//   - the map-count check of PS4's own info builder 0x7505e0 (0x7506fa cmp eax, 0x21: int 0x41 on the 33rd map; it runs
//     only with the helper's table switched off) takes 0x31, the new room.
// The map slot (0x18 bytes) does not change. Every byte replaced is checked first.
void add_nmh48(Bytes &img) {
    const i64 T = RW2 + NMH_OFF, OLD = RW2 + 0xed000;
    const u3imp::G3Layout g = u3imp::parse_g3(img);
    const i64 ip = i64(g.imagepos);
    auto p = [&](i64 va) { return img.data() + ip + va; };
    auto put32 = [](uint8_t *q, i64 v) { const int32_t w = int32_t(v); std::memcpy(q, &w, 4); };
    auto check = [&](i64 va, const Bytes &want, const char *what) {
        need(std::equal(want.begin(), want.end(), p(va)), std::string(what) + " at " + hx(va) + " differs");
    };
    // the strides: 7-byte instructions with the immediate 0x308 at +3
    const std::pair<i64, const char *> strides[29] = {
        {0x7504a6, "4881c2"}, {0x7504ba, "4869c1"}, {0x750556, "4881c2"}, {0x75056a, "4869c1"}, {0x7508d6, "4881c3"},
        {0x750977, "4881c7"}, {0x750988, "4869f6"}, {0x750a1a, "4d69f2"}, {0x750a73, "4981c1"}, {0x750b95, "4869c0"},
        {0x750d47, "4881c6"}, {0x750d5b, "4869c9"}, {0x750f17, "4881c6"}, {0x750f27, "4c69c9"}, {0x750fe7, "4881c6"},
        {0x750ffb, "4869c9"}, {0x752d4a, "4869c0"}, {0x752dbc, "4869c0"}, {0x752f51, "4981c7"}, {0x7533e7, "4881c2"},
        {0x753440, "4869c9"}, {0x75352c, "4869c9"}, {0x7535c7, "4869c1"}, {0x753927, "4881c2"}, {0x75394e, "4869c9"},
        {0x753a59, "4d69fb"}, {0x753aaf, "4981c1"}, {0x754de7, "4881c2"}, {0x754df7, "4869c1"}};
    for (const auto &s : strides) {
        check(s.first, H(s.second) + I32(0x308), "table stride");
        put32(p(s.first + 3), 0x488);
    }
    for (i64 k = 1; k <= 9; k++) {   // the static clear: mov byte [rax + disp32], 0
        const i64 at = 0x7511a3 + 7 * (k - 1);
        check(at, H("c680") + I32(0xc + k * 0x308) + H("00"), "map count clear");
        put32(p(at + 2), 0xc + k * 0x488);
    }
    check(0x7506fa, H("83f821"), "map count check");
    p(0x7506fa)[2] = 0x31;
    // the 11 lea r, [T] (old builder: [rw2+0xed000])
    const std::pair<i64, const char *> leas[11] = {
        {0x751198, "488d05"}, {0x752d0e, "4c8d3d"}, {0x752e92, "488d3d"}, {0x752eb9, "488d3d"}, {0x753355, "4c8d35"},
        {0x7534df, "488d3d"}, {0x75350d, "488d3d"}, {0x753875, "488d1d"}, {0x753898, "4c8d35"}, {0x753af4, "488d3d"},
        {0x754d53, "4c8d35"}};
    for (const auto &l : leas) {
        check(l.first, H(l.second) + I32(OLD - (l.first + 7)), "table lea");
        put32(p(l.first + 3), T - (l.first + 7));
    }
    // the pointer at 0x16e3140: relocation records are four u64 {offset, 0, addend, 0} after the import names
    const i64 rel = i64(g.namespos + g.ni * 128);
    i64 found = -1;
    for (uint64_t i = 0; i < g.nr; i++) {
        const i64 r = rel + i64(i) * 32;
        if (rd(img, r, 8) == 0x16e3140) {
            need(found < 0, "two relocations of the table pointer 0x16e3140");
            found = r;
        }
    }
    need(found >= 0 && rd(img, found + 16, 8) == uint64_t(OLD), "relocation of the table pointer 0x16e3140 differs");
    pack_u64(img, found + 16, uint64_t(T));
    grow_segment(img, RW2, NMH_OFF + 0x4000);
}

// v7.253 (PS3 netcode batch 1, maintainer-tools/research/ps3net/IMPL-v7.253-builder.md): five more kind-244 hooks (sub 30:
// IMPL-v7.253.md, three slots), each
// in the next free 0x80-byte x-stub slot from 0x2115c00 on (after the crossplay stubs). Every byte replaced is checked
// first; a difference stops the build. A helper answer of 0 keeps the v7.252 behaviour at every site.
//   sub 26 / 27 (SPEC-handshake 5): the Process functions of event types 0 StartConnection (0x71d6b0) and 1 ConnectionDone
//     (0x71d3f0), each a bare ret + 15 padding bytes: empty-handler stubs as add_npc_spawn_hooks (r10 = the event, rdi).
//   sub 28 (SPEC-custom-start H1): the settings-event broadcast sender 0x6aadc0 (push rbp; mov rbp, rsp; push r14): an
//     entry value stub (entry_value_stub); answer 1 = return at once (nothing sent, no local apply), 0 = run it.
//   sub 29 (SPEC-custom-start H2): the owner test of the LoadLevels update, 0x67fa2f..0x67fa4b, as image patch x023 left
//     it in the reference image (the test, its jne to 0x67f9e8 made two nops). It becomes a jmp to a branch stub: push
//     r11; mov r11d, 29; the dispatch block of the ring stub at 0x2113880 (the answer comes back in r11, every other
//     register restored); test r11, r11; pop r11 (flags kept); jnz 0x67f9e8 (answer 1 = hold: the update's common end
//     for this frame, where a guest went before x023); jmp 0x67fa4b (answer 0 = pass: ReadyToStart {start}, WaitReady).
//     The 23 bytes behind the jmp become int3. rax / rcx, which the replaced test used, are written again at both
//     continuations before any read; r11 is kept for the function.
void add_ps3net_hooks(Bytes &img, i64 ip, bool d_area) {
    const i64 BASE_T = 0, PS_T = 0x2064100, ENTRY = 0x2055000, OLD = 0x2113880, BLOCK = 0x58;
    auto p = [&](i64 va) { return img.data() + ip + va; };
    auto put32 = [](uint8_t *q, i64 v) { const int32_t w = int32_t(v); std::memcpy(q, &w, 4); };
    auto get32 = [](const uint8_t *q) { int32_t v; std::memcpy(&v, q, 4); return i64(v); };
    const uint8_t *blk = p(OLD);
    need(blk[0] == 0x55 && blk[BLOCK - 1] == 0x5d && OLD + 0x28 + get32(blk + 0x24) == BASE_T &&
             OLD + 0x38 + get32(blk + 0x34) == PS_T && OLD + 0x3d + get32(blk + 0x39) == ENTRY,
         "ring stub at 0x2113880 differs");
    auto block = [&](Bytes &s, i64 stub) {   // the dispatch block at stub + s.size(), its rip-relative fields moved
        const size_t o = s.size();
        const i64 here = stub + i64(o);
        s.insert(s.end(), blk, blk + BLOCK);
        put32(&s[o + 0x24], BASE_T - (here + 0x28));
        put32(&s[o + 0x34], PS_T - (here + 0x38));
        put32(&s[o + 0x39], ENTRY - (here + 0x3d));
    };
    // the next free slot (XSlots): from 0x2115c00 on; when those are used up (v7.253 sub 30) the four zero slots
    // 0x2115800..0x2115a00 below the submesh stub (zero in the reference image, referenced by nothing; checked free like
    // the others); then (D segment, v7.254 on) the D x-stub area
    XSlots slots{img, ip, d_area};
    auto slot = [&](i64 site) { return slots.take(site); };
    auto place = [&](const Bytes &s, i64 stub, i64 site, const Bytes &jmp_pad) {
        need(s.size() <= 0x80, "stub for " + hx(site) + " too long");
        std::copy(s.begin(), s.end(), p(stub));
        std::copy(jmp_pad.begin(), jmp_pad.end(), p(site));
    };

    // sub 26 / 27: empty handlers
    const uint8_t handler[16] = {0xc3, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x2e, 0x0f, 0x1f, 0x84, 0, 0, 0, 0, 0};
    for (const auto &h : {std::pair<i64, int>{0x71d6b0, 26}, std::pair<i64, int>{0x71d3f0, 27}}) {
        need(!std::memcmp(p(h.first), handler, 16), "handshake Process at " + hx(h.first) + " differs");
        const i64 stub = slot(h.first);
        Bytes s = H("41bb") + I32(h.second) + H("4989fa");   // mov r11d, sub; mov r10, rdi (the event)
        block(s, stub);
        s += H("c3");                                        // ret
        place(s, stub, h.first, H("e9") + I32(stub - (h.first + 5)));
    }

    // sub 28: entry value stub on the settings broadcast sender
    {
        const i64 SITE = 0x6aadc0;
        const Bytes pro = H("554889e5 4156");   // push rbp; mov rbp, rsp; push r14
        need(std::equal(pro.begin(), pro.end(), p(SITE)), "settings broadcast sender 0x6aadc0 differs");
        entry_value_stub(img, ip, SITE, i64(pro.size()), slot(SITE), 28);
    }

    // sub 29: the LoadLevels guest gate (branch stub)
    {
        const i64 SITE = 0x67fa2f, PASS = 0x67fa4b, HOLD = 0x67f9e8;
        // lea rax, [match session]; cmp qword [rax+0x18], 0; je PASS; mov ecx, [rax+0x12e4]; cmp ecx, [rax+0x12e8];
        // nop; nop (x023: the jne HOLD)
        const Bytes test = H("488d05ea691501 4883781800 740e 8b88e4120000 3b88e8120000 9090");
        need(i64(test.size()) == PASS - SITE && std::equal(test.begin(), test.end(), p(SITE)),
             "LoadLevels owner test at 0x67fa2f differs (expected the x023 form)");
        const Bytes pass = H("31ff e8") + I32(0x6ab0b0 - (PASS + 7)), hold = H("488d0591514a01");   // xor edi, edi; call ReadyToStart / lea rax
        need(std::equal(pass.begin(), pass.end(), p(PASS)), "LoadLevels pass path at 0x67fa4b differs");
        need(std::equal(hold.begin(), hold.end(), p(HOLD)), "LoadLevels common end at 0x67f9e8 differs");
        const i64 stub = slot(SITE);
        Bytes s = H("4153 41bb") + I32(29);                                  // push r11; mov r11d, 29
        block(s, stub);
        s += H("4d85db 415b");                                               // test r11, r11; pop r11
        s += H("0f85") + I32(HOLD - (stub + i64(s.size()) + 6));            // jnz HOLD
        s += H("e9") + I32(PASS - (stub + i64(s.size()) + 5));              // jmp PASS
        Bytes j = H("e9") + I32(stub - (SITE + 5));
        while (i64(j.size()) < PASS - SITE) j += H("cc");
        place(s, stub, SITE, j);
    }

    // sub 30 (SPEC-coop 8 R15, IMPL-v7.253-coop.md): the vox controller's speech request, a line per request. Both stubs
    // restore every register they change (the helper's answer is ignored).
    //   entry 0x4af5f0 (push rbp; mov rbp, rsp; push r15): push r11 / r10 / r9; r10 = 0 (phase); r9 = rsp + 0x10 (the
    //     rbp the function will set: the frame key); r11 = 30; dispatch block; pop r9 / r10 / r11; the moved prologue;
    //     jmp 0x4af5f6. rdi (controller), rsi (line id), rcx (category mask) reach the helper unchanged.
    //   common exit 0x4af6c6 (mov rax, [r13]; cmp rax, [rbp-0x30]: no branch, not rip-relative; r14d = code, r12b =
    //     result): push r11 / r10 / r14 / r12; r10 = 1; r11 = 30; dispatch block (its saved registers are followed on
    //     the stack by the saved rbp = the frame key, then r12 and r14: the helper reads r[9], r[10], r[11]); drop the two
    //     copies; pop r10 / r11; the moved instructions (their flags reach the following code); jmp 0x4af6ce. One slot
    //     each (x-stub slots are scarce). The site gets the jmp and 3 int3.
    {
        const i64 SAY_IN = 0x4af5f0, SAY_OUT = 0x4af6c6;
        const Bytes pro = H("554889e5 4157"), tail = H("498b4500 483b45d0");
        need(std::equal(pro.begin(), pro.end(), p(SAY_IN)), "speech request entry 0x4af5f0 differs");
        need(std::equal(tail.begin(), tail.end(), p(SAY_OUT)), "speech request common exit 0x4af6c6 differs");
        const i64 a = slot(SAY_IN);
        Bytes s = H("4153 4152 4151 4531d2 4c8d4c2410 41bb") + I32(30);
        block(s, a);
        s += H("4159 415a 415b") + pro;
        s += H("e9") + I32(SAY_IN + i64(pro.size()) - (a + i64(s.size()) + 5));
        Bytes j = H("e9") + I32(a - (SAY_IN + 5));
        while (j.size() < pro.size()) j += H("cc");
        place(s, a, SAY_IN, j);

        const i64 b = slot(SAY_OUT);
        Bytes t = H("4153 4152 4156 4154 6a01 415a 6a1e 415b");   // push r11, r10, r14, r12; r10 = 1; r11 = 30
        block(t, b);
        t += H("4883c410 415a 415b") + tail;                     // add rsp, 16; pop r10; pop r11; moved instructions
        t += H("e9") + I32(SAY_OUT + i64(tail.size()) - (b + i64(t.size()) + 5));
        Bytes k = H("e9") + I32(b - (SAY_OUT + 5));
        while (k.size() < tail.size()) k += H("cc");
        place(t, b, SAY_OUT, k);
    }

    // v7.254 (region-D images only: version-2 container; ps3net/IMPL-v7.254.md): subs 37 / 38 (IMPL-v7.254-svc.md), the
    // popup page handlers of the services' wait popups (37 the report wait popup 0xceba0940, 38 the network-start wait
    // popup 0x64b1c3be). No game code is replaced: each is a new function in a D x-stub slot that the helper registers as
    // the popup page's handler (u3x_wait_popup). It has the form of the "Joining Party..." handler stub (X.ea[126], kind
    // 68): a 4-word frame {sub, rdi, rsi, rdx} (the handler's three arguments; edi = the page event), kind 244 with
    // rsi = the frame, rax = frame word 0 on return. Its image offset goes to X.ea[150] (37) / X.ea[151] (38), which
    // must be zero (nothing else writes them).
    if (d_area) {
        const i64 EA = RW2 + 0x3c50;
        for (const auto &h : {std::pair<int, int>{37, 150}, std::pair<int, int>{38, 151}}) {
            const i64 field = EA + 4 * h.second;
            need(!any(img, ip + field, 4), "X.ea[" + std::to_string(h.second) + "] (" + hx(field) + ") is not zero");
            const i64 stub = slots.take_d(h.first == 37 ? "sub 37" : "sub 38");
            Bytes s = H("554889e5 4883ec20 48c70424") + I32(h.first);         // push rbp; mov rbp, rsp; sub rsp, 32; [rsp] = sub
            s += H("48897c2408 4889742410 4889542418");                         // [rsp+8] = rdi, [rsp+16] = rsi, [rsp+24] = rdx
            s += H("488d3d") + I32(BASE_T - (stub + i64(s.size()) + 7));       // lea rdi, [image base]
            s += H("4889e6 baf4000000");                                        // mov rsi, rsp; mov edx, 244
            s += H("488d0d") + I32(PS_T - (stub + i64(s.size()) + 7));         // lea rcx, [state]
            s += H("e8") + I32(ENTRY - (stub + i64(s.size()) + 5));            // call the helper
            s += H("488b0424 c9 c3");                                           // mov rax, [rsp]; leave; ret
            need(s.size() <= 0x80, "popup handler stub too long");
            std::copy(s.begin(), s.end(), p(stub));
            const uint32_t v = uint32_t(stub);
            std::memcpy(p(field), &v, 4);
        }
        // v7.254 subs 43 / 44 (ps3net/SPEC-families2.md 7, IMPL-v7.254.md "Final round"): PS4's empty bindings of the
        // loadout Rename action 0x4a698897 (0x672c40, rdi = the action event) and of PAGE_LOADOUTS 0x3192a5ea (0x6705e0,
        // rdi = the page event), each a bare ret + 15 padding bytes: empty-handler stubs as add_npc_spawn_hooks (mov
        // r11d, sub; mov r10, rdi; the dispatch block; ret) in the next D x-stub slots (after 37 / 38).
        for (const auto &h : {std::pair<i64, int>{0x672c40, 43}, std::pair<i64, int>{0x6705e0, 44}}) {
            need(!std::memcmp(p(h.first), handler, 16), "empty binding at " + hx(h.first) + " differs");
            const i64 stub = slots.take_d(h.second == 43 ? "sub 43" : "sub 44");
            Bytes s = H("41bb") + I32(h.second) + H("4989fa");   // mov r11d, sub; mov r10, rdi (the event)
            block(s, stub);
            s += H("c3");                                        // ret
            place(s, stub, h.first, H("e9") + I32(stub - (h.first + 5)));
        }
    }
}

// ref: the frozen reference image of the loop; ref_helper: its helper container; helper: the new container
Bytes build_image(const Bytes &ref, const Bytes &ref_helper, const Bytes &helper, int loop, const ImageOptions &opt) {
    need(loop >= 0 && loop <= 2, "LAN loop must be 0, 1 or 2");
    need(u3imp::sha256_hex(ref) == REF_IMAGE_SHA256[loop], std::string("requires the frozen v7.212 ") + REF_IMAGE_NAME[loop]);
    need(u3imp::sha256_hex(ref_helper) == REF_HELPER_SHA256, "requires the frozen v7.212 profile-helper.bin");
    const u3imp::G3Layout g = u3imp::parse_g3(ref);
    const i64 ip = i64(g.imagepos);
    {   // the layout the helper is linked for
        const std::vector<Seg> s = segments(ref);
        auto has = [&](i64 va, i64 len, i64 prot) {
            for (const Seg &e : s)
                if (e.va == va) return e.len == len && e.prot == prot;
            return false;
        };
        need(has(RX, 0x10000, 5) && has(RW, 0x4000, 6) && has(RX2, EXT_CODE_SIZE, 5) && has(RW2, EXT_SEG, 6) && i64(g.size) == RW2 + EXT_SEG,
             "reference image segment layout");
        need(HELPER - RX == 0x1000 && RX2 - HELPER == EXT_CODE_DELTA && RW2 - HELPER == EXT_DATA_DELTA, "segment deltas");
    }
    const Regions old = regions_of(ref_helper), nw = regions_of(helper);
    auto at = [&](auto &img, i64 va) { return img.begin() + std::ptrdiff_t(ip + va); };

    // the reference pair: A and B sit unchanged, C unchanged outside one window of builder bytes in X, nothing after them
    need(std::equal(old.a.begin(), old.a.end(), at(ref, HELPER)), "reference region A differs");
    need(std::equal(old.b.begin(), old.b.end(), at(ref, RX2)), "reference region B differs");
    i64 w0 = -1, w1 = -1;
    for (i64 i = 0; i < i64(old.c.size()); i++)
        if (*(at(ref, RW2) + i) != old.c[i]) w0 = w0 < 0 ? i : w0, w1 = i + 1;
    need(w0 >= 0, "no builder bytes in X");
    for (i64 i = w0; i < w1; i++) need(old.c[i] == 0, "reference container not zero in the X window");
    need(!any(ref, ip + HELPER + i64(old.a.size()), 0xe000 - i64(old.a.size())), "reference image has bytes after region A");
    need(!any(ref, ip + RX2 + i64(old.b.size()), EXT_CODE_SIZE - XSTUB - i64(old.b.size())), "reference image has bytes after region B");
    need(!any(ref, ip + RW2 + i64(old.c.size()), EXT_SEG - i64(old.c.size())), "reference image has bytes after region C");

    // hard checks on the new helper
    need(nw.a.size() >= 4 && std::equal(old.a.begin(), old.a.begin() + 4, nw.a.begin()),
         "helper entry changed: " + tohex(slice(nw.a, 0, std::min<i64>(4, i64(nw.a.size())))) + " against " + tohex(slice(old.a, 0, 4)) +
             "; something now links ahead of u3_profile_event");
    need(i64(nw.a.size()) <= HELPER_LIMIT, "helper region A is " + hx(i64(nw.a.size())) + " bytes, limit " + hx(HELPER_LIMIT));
    need(i64(nw.b.size()) <= B_LIMIT,
         "helper region B is " + hx(i64(nw.b.size())) + " bytes, limit " + hx(B_LIMIT) + " (the x-stub area takes the last 0x8000)");
    const i64 cs = i64(nw.c.size()), high_limit = nw.has_d ? EXT_HIGH_SIZE_D : EXT_HIGH_SIZE;
    need(nw.c_init <= EXT_DATA_SIZE, "helper region C initial data runs past " + hx(EXT_DATA_SIZE));
    if (cs > EXT_DATA_SIZE) {
        need(opt.high_bss, "helper region C is " + hx(cs) + " bytes, limit " + hx(EXT_DATA_SIZE) + " (high BSS off)");
        need(cs > EXT_HIGH_OFF, "helper region C low part runs past " + hx(EXT_DATA_SIZE));
        need(cs - EXT_HIGH_OFF <= high_limit, "helper high BSS is " + hx(cs - EXT_HIGH_OFF) + " bytes, limit " + hx(high_limit));
    }
    for (i64 i = w0; i < std::min(w1, cs); i++) need(nw.c[i] == 0, "new helper has data in the X window rw2+" + hx(w0) + ".." + hx(w1));
    need(!old.has_d, "the reference helper has region D");
    need(i64(nw.d.size()) <= D_SIZE, "helper region D is " + hx(i64(nw.d.size())) + " bytes, limit " + hx(D_SIZE));

    Bytes img = ref;
    // region D (version-2 container, v7.254 on): the D segment {D_SEG, x-stub area + region D in pages, rx} after the
    // last table entry, before anything else is written (the flat image then starts 24 bytes later in the file)
    if (nw.has_d) {
        need(i64(g.size) <= D_SEG, "the reference image reaches into the D segment");
        add_segment(img, D_SEG, D_XSTUB + ((i64(nw.d.size()) + PAGE - 1) & ~(PAGE - 1)), 5);
    }
    const i64 ipi = i64(u3imp::parse_g3(img).imagepos);   // = ip without region D
    auto ati = [&](i64 va) { return img.begin() + std::ptrdiff_t(ipi + va); };
    auto fill = [&](i64 va, const Bytes &r, i64 area) {   // the area holds the region, then zeros
        need(i64(r.size()) <= area, "region too large");
        std::copy(r.begin(), r.end(), ati(va));
        std::fill(ati(va) + std::ptrdiff_t(r.size()), ati(va) + std::ptrdiff_t(area), uint8_t(0));
    };
    fill(HELPER, nw.a, 0xe000);
    fill(RX2, nw.b, B_LIMIT);
    if (cs > EXT_SEG) grow_segment(img, RW2, (cs + PAGE - 1) & ~(PAGE - 1));
    fill(RW2, nw.c, std::max(cs, i64(old.c.size())));
    std::copy(at(ref, RW2) + w0, at(ref, RW2) + w1, ati(RW2) + w0);   // the builder's X fields
    if (nw.has_d) fill(D_HELPER, nw.d, i64(nw.d.size()));
    add_submesh_draw_hook(img, ipi);
    add_npc_spawn_hooks(img, ipi);
    if (opt.xp_hooks) add_xp_hooks(img, ipi);
    if (opt.ps3net_hooks) add_ps3net_hooks(img, ipi, nw.has_d);
    if (opt.anim16_hooks) add_anim16_hooks(img, ipi, nw.has_d);
    if (opt.glass41) add_glass_hook(img, ipi, nw.has_d);
    if (opt.latejoin289) add_late_join_fixes(img, ipi, nw.has_d);
    if (opt.weaponnum290) add_weapon_number_fix(img, ipi, nw.has_d);
    if (opt.legacy294) add_legacy_fix(img, ipi, nw.has_d);
    if (opt.nmh48) add_nmh48(img);
    if (nw.has_d) {
        const XSlots s{img, ipi, true};
        std::fprintf(stderr, "region D: %s of %s at %s; x-stub slots free: rx2 %d, spare %d, D %d\n", hx(i64(nw.d.size())).c_str(),
                     hx(D_SIZE).c_str(), hx(D_HELPER).c_str(), s.free_in(0x2115c00, XSlots::AREA_END),
                     s.free_in(0x2115800, XSlots::SPARE_END), s.free_in(D_SEG, D_HELPER));
    }
    return img;
}

// ------------------------------------------------------------------------------------------------ P4 relink (no game bytes)
// The released form of an image is its link.json (mpimage.cpp apply_link): ops that copy stretches of the player's menu
// shell, made from the player's own game, and insert the helper build's bytes. P2 changes nothing outside the helper's
// regions that depends on the helper's contents: the hooks, stubs and patches are the same for every helper of a version
// range, and only region D's length moves the D segment's end. So the image of a new helper is the image of an earlier
// one (v7.286 on: the same hooks) with the regions replaced, read and written as ops: relink takes an earlier build's
// link.json and the new container and writes the new link.json, without the game and without the reference images.
// Every byte it writes is the helper's or zero (and two header numbers), and everything else stays the earlier op that
// held it, so the copies of the game still come from the player's shell. That is how a build without the game (GitHub)
// makes a helper. The image's hash is then not known when it is built; the importer checks the link.json's hash
// (build.json "files") and the shell's instead, which fix the image just as well.
//
// What it reads: the header's flat image size (+8; imagepos = output size - size), the segment table entry of rw2 (found
// by its va and protection among the inserted bytes), the va of the entry after it, D's (P2 appends D's entry last), and
// region A's first 4 bytes (the entry check). All of them are the earlier helper build's own bytes, never copies. D's
// entry is written whole: link_delta may have kept its last bytes as a copy, where they matched the shell by chance.
const i64 X_WINDOW0 = 0x3a70, X_WINDOW1 = 0x44f8;   // rw2+: the old builder's fields in X that P2 keeps (from the reference)
const i64 RW2_SEG_NMH = NMH_OFF + 0x4000;           // the rw2 segment's length since v7.286 (add_nmh48 grows it to the table)

struct Piece {   // a stretch of the image: a copy of the shell (src) or inserted bytes (lit)
    i64 len = 0;
    bool copy = false;
    i64 src = 0;
    Bytes lit;
};
struct Ops {
    std::vector<Piece> p;
    i64 size() const {
        i64 n = 0;
        for (const Piece &q : p) n += q.len;
        return n;
    }
    // the bytes [at, at + n) when every one of them is inserted (not a copy of the shell)
    std::optional<Bytes> known(i64 at, i64 n) const {
        Bytes out;
        i64 s = 0;
        for (const Piece &q : p) {
            const i64 e = s + q.len;
            if (e > at && s < at + n) {
                if (q.copy) return std::nullopt;
                const i64 from = std::max(at, s), to = std::min(at + n, e);
                out.insert(out.end(), q.lit.begin() + std::ptrdiff_t(from - s), q.lit.begin() + std::ptrdiff_t(to - s));
            }
            s = e;
        }
        if (i64(out.size()) != n) return std::nullopt;
        return out;
    }
    // [at, at + b.size()) becomes inserted bytes b; the pieces around it are cut
    void put(i64 at, const Bytes &b) {
        if (b.empty()) return;
        const i64 end = at + i64(b.size());
        need(end <= size(), "relink: write past the image end");
        std::vector<Piece> o;
        i64 s = 0;
        bool placed = false;
        auto part = [&](const Piece &q, i64 qs, i64 from, i64 to) {   // q's stretch [from, to) of the image (q starts at qs)
            if (to <= from) return;
            Piece r;
            r.len = to - from;
            r.copy = q.copy;
            if (q.copy) r.src = q.src + (from - qs);
            else r.lit.assign(q.lit.begin() + std::ptrdiff_t(from - qs), q.lit.begin() + std::ptrdiff_t(to - qs));
            o.push_back(std::move(r));
        };
        for (const Piece &q : p) {
            const i64 e = s + q.len;
            if (e <= at || s >= end) {
                if (s >= end && !placed) o.push_back({i64(b.size()), false, 0, b}), placed = true;
                o.push_back(q);
            } else {
                part(q, s, s, at);
                if (!placed) o.push_back({i64(b.size()), false, 0, b}), placed = true;
                part(q, s, end, e);
            }
            s = e;
        }
        if (!placed) o.push_back({i64(b.size()), false, 0, b});
        p = std::move(o);
    }
    void resize(i64 n) {   // cut at n, or grow with zeros
        const i64 cur = size();
        if (n > cur) {
            p.push_back({n - cur, false, 0, Bytes(size_t(n - cur), 0)});
            return;
        }
        std::vector<Piece> o;
        i64 s = 0;
        for (const Piece &q : p) {
            if (s >= n) break;
            Piece r = q;
            if (s + q.len > n) {
                r.len = n - s;
                if (!r.copy) r.lit.resize(size_t(r.len));
            }
            o.push_back(std::move(r));
            s += q.len;
        }
        p = std::move(o);
    }
};

std::string b64_encode(const std::string &s) {
    static const char *T = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string o;
    size_t i = 0;
    for (; i + 2 < s.size(); i += 3) {
        const uint32_t v = uint32_t(uint8_t(s[i])) << 16 | uint32_t(uint8_t(s[i + 1])) << 8 | uint8_t(s[i + 2]);
        for (int k = 18; k >= 0; k -= 6) o += T[(v >> k) & 63];
    }
    if (i + 1 == s.size()) {
        const uint32_t v = uint32_t(uint8_t(s[i])) << 16;
        o += T[v >> 18], o += T[(v >> 12) & 63], o += "==";
    } else if (i + 2 == s.size()) {
        const uint32_t v = uint32_t(uint8_t(s[i])) << 16 | uint32_t(uint8_t(s[i + 1])) << 8;
        o += T[v >> 18], o += T[(v >> 12) & 63], o += T[(v >> 6) & 63], o += '=';
    }
    return o;
}
std::string b64_decode(const std::string &s) {
    std::string out;
    uint32_t acc = 0;
    int bits = 0;
    for (char c : s) {
        const char *T = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        const char *f = c ? std::strchr(T, c) : nullptr;
        if (!f) continue;
        acc = acc << 6 | uint32_t(f - T);
        bits += 6;
        if (bits >= 8) bits -= 8, out += char((acc >> bits) & 0xff);
    }
    return out;
}

Ops parse_ops(const std::string &ops) {
    Ops o;
    auto u64 = [&](size_t at) {
        need(at + 8 <= ops.size(), "link.json ops damaged");
        uint64_t v;
        std::memcpy(&v, &ops[at], 8);
        return i64(v);
    };
    for (size_t at = 0; at < ops.size();) {
        const char t = ops[at++];
        if (t == 'C') {
            o.p.push_back({u64(at + 8), true, u64(at), {}});
            at += 16;
        } else {
            need(t == 'I', "link.json ops damaged");
            const i64 n = u64(at);
            at += 8;
            need(n >= 0 && size_t(n) <= ops.size() - at, "link.json ops damaged");
            o.p.push_back({n, false, 0, Bytes(ops.begin() + std::ptrdiff_t(at), ops.begin() + std::ptrdiff_t(at + size_t(n)))});
            at += size_t(n);
        }
    }
    return o;
}
Ops read_ops(const u3imp::Value &link) {
    const u3imp::Value *z = link.get("ops_zlib_b64");
    need(z && z->kind == u3imp::Value::String, "link.json without ops");
    return parse_ops(u3imp::zlib_inflate(b64_decode(z->s)));
}
std::string write_ops(const Ops &o) {   // adjacent inserts become one, adjacent copies of adjacent shell bytes too
    std::string ops;
    auto u64 = [&](i64 v) { ops.append(reinterpret_cast<const char *>(&v), 8); };
    for (size_t i = 0; i < o.p.size();) {
        if (o.p[i].copy) {
            const i64 src = o.p[i].src;
            i64 n = 0;
            while (i < o.p.size() && o.p[i].copy && o.p[i].src == src + n) n += o.p[i++].len;
            ops += 'C', u64(src), u64(n);
        } else {
            Bytes b;
            while (i < o.p.size() && !o.p[i].copy) b.insert(b.end(), o.p[i].lit.begin(), o.p[i].lit.end()), i++;
            if (b.empty()) continue;
            ops += 'I', u64(i64(b.size()));
            ops.append(reinterpret_cast<const char *>(b.data()), b.size());
        }
    }
    return ops;
}

// the 24-byte segment table entry {va, len, prot} for va, among the inserted bytes of [0, end): its offset
i64 find_segment_entry(const Ops &o, i64 end, i64 va, i64 prot) {
    i64 found = -1, s = 0;
    const Bytes want = U64(uint64_t(va));
    for (const Piece &q : o.p) {
        if (s >= end) break;
        if (!q.copy)
            for (i64 k = 0; k + 24 <= q.len; k++)
                if (std::equal(want.begin(), want.end(), q.lit.begin() + std::ptrdiff_t(k)) && rd(q.lit, k + 16, 8) == uint64_t(prot)) {
                    need(found < 0, "relink: two segment entries for " + hx(va));
                    found = s + k;
                }
        s += q.len;
    }
    need(found >= 0, "relink: no inserted segment entry for " + hx(va));
    return found;
}

// the new helper's image as ops, from an earlier image's (v7.286 on) and the new container
void relink_ops(Ops &o, const Bytes &helper) {
    const std::optional<Bytes> hdr = o.known(0, 16);
    need(hdr && std::memcmp(hdr->data(), "G3PROBE5", 8) == 0, "relink: the image header is not the build's own bytes");
    const i64 flat = i64(rd(*hdr, 8, 8)), ip = o.size() - flat;
    need(ip > 0 && ip < 0x1000000, "relink: bad image layout");
    const i64 rw2e = find_segment_entry(o, ip, RW2, 6), de = rw2e + 24;
    const std::optional<Bytes> dva = o.known(de, 8);
    need(dva && rd(*dva, 0, 8) == uint64_t(D_SEG), "relink: the entry after rw2's is not the D segment's");
    const i64 rw2_len = i64(rd(*o.known(rw2e, 24), 8, 8)), d_len = flat - D_SEG;
    need(rw2_len == RW2_SEG_NMH, "relink: the earlier image is not a v7.286 or later image (rw2 segment " + hx(rw2_len) + ")");
    need(d_len > D_XSTUB && d_len % PAGE == 0, "relink: the earlier image does not end with the D segment");

    const Regions nw = regions_of(helper);
    const std::optional<Bytes> entry = o.known(ip + HELPER, 4);
    need(entry && nw.a.size() >= 4 && std::equal(entry->begin(), entry->end(), nw.a.begin()),
         "helper entry changed: " + tohex(slice(nw.a, 0, std::min<i64>(4, i64(nw.a.size())))) + "; something now links ahead of u3_profile_event");
    need(nw.has_d, "relink needs a version-2 container (region D)");
    need(i64(nw.a.size()) <= HELPER_LIMIT, "helper region A is " + hx(i64(nw.a.size())) + " bytes, limit " + hx(HELPER_LIMIT));
    need(i64(nw.b.size()) <= B_LIMIT, "helper region B is " + hx(i64(nw.b.size())) + " bytes, limit " + hx(B_LIMIT));
    const i64 cs = i64(nw.c.size());
    need(nw.c_init <= EXT_DATA_SIZE, "helper region C initial data runs past " + hx(EXT_DATA_SIZE));
    need(cs <= EXT_DATA_SIZE || (cs > EXT_HIGH_OFF && cs - EXT_HIGH_OFF <= EXT_HIGH_SIZE_D),
         "helper region C is " + hx(cs) + " bytes (low limit " + hx(EXT_DATA_SIZE) + ", high BSS " + hx(EXT_HIGH_SIZE_D) + ")");
    for (i64 i = X_WINDOW0; i < std::min(X_WINDOW1, cs); i++) need(nw.c[size_t(i)] == 0, "new helper has data in the X window");
    need(i64(nw.d.size()) <= D_SIZE, "helper region D is " + hx(i64(nw.d.size())) + " bytes, limit " + hx(D_SIZE));

    // the D segment's length and the flat image's end follow region D
    const i64 nd_len = D_XSTUB + ((i64(nw.d.size()) + PAGE - 1) & ~(PAGE - 1)), nflat = D_SEG + nd_len;
    o.resize(ip + nflat);
    o.put(8, U64(uint64_t(nflat)));
    o.put(de, U64(uint64_t(D_SEG)) + U64(uint64_t(nd_len)) + U64(5));
    // the regions as P2 fills them: each region, then zeros to its area's end; rw2 up to the segment's end except the X
    // window, which keeps the builder's bytes
    auto region = [&](i64 va, const Bytes &r, i64 area) {
        Bytes b = r;
        b.resize(size_t(area), 0);
        o.put(ip + va, b);
    };
    region(HELPER, nw.a, 0xe000);
    region(RX2, nw.b, B_LIMIT);
    Bytes c = nw.c;
    c.resize(size_t(RW2_SEG_NMH), 0);
    o.put(ip + RW2, slice(c, 0, X_WINDOW0));
    o.put(ip + RW2 + X_WINDOW1, slice(c, X_WINDOW1, i64(c.size())));
    region(D_HELPER, nw.d, nd_len - D_XSTUB);
}

std::string pack_ops(const Ops &o) {   // as link.json holds them: zlib, base64
    const std::string ops = write_ops(o);
    uLongf zn = compressBound(uLong(ops.size()));
    std::string z(zn, '\0');
    need(compress2(reinterpret_cast<Bytef *>(z.data()), &zn, reinterpret_cast<const Bytef *>(ops.data()), uLong(ops.size()), 9) == Z_OK,
         "zlib compress failed");
    z.resize(zn);
    return b64_encode(z);
}

// The hooks' stubs run the game's instructions they push aside, and some patches keep a few of the game's bytes: short
// stretches (12 bytes and up) that the search for long copies leaves among the inserted bytes. With the menu shell at
// hand they become copies too, so that a link.json holds the helper build's own bytes only. Left alone: the image header
// and the helper's regions, which relink reads and writes (own bytes; an equal stretch there is chance).
i64 copy_short_runs(Ops &o, const Bytes &shell) {
    const std::optional<Bytes> hdr = o.known(0, 16);
    need(hdr && std::memcmp(hdr->data(), "G3PROBE5", 8) == 0, "the image header is not the build's own bytes");
    const i64 size = o.size(), ip = size - i64(rd(*hdr, 8, 8));
    const std::pair<i64, i64> own[] = {{0, ip}, {ip + HELPER, ip + HELPER + 0xe000}, {ip + RX2, ip + RX2 + B_LIMIT}, {ip + RW2, ip + RW2 + RW2_SEG_NMH}, {ip + D_HELPER, size}};
    Bytes image(size_t(size), 0);
    std::vector<std::pair<size_t, size_t>> ranges;
    i64 at = 0;
    for (const Piece &q : o.p) {
        if (!q.copy) {
            std::copy(q.lit.begin(), q.lit.end(), image.begin() + std::ptrdiff_t(at));
            i64 from = at;
            for (const auto &[a, b] : own) {   // in the image's order
                if (b <= from || a >= at + q.len) continue;
                if (a > from) ranges.push_back({size_t(from), size_t(a)});
                from = b;
            }
            if (from < at + q.len) ranges.push_back({size_t(from), size_t(at + q.len)});
        }
        at += q.len;
    }
    const std::vector<HeldRun> runs = held_runs(shell, image, ranges);
    std::vector<Piece> out;
    size_t r = 0;
    i64 n = 0;
    at = 0;
    for (const Piece &q : o.p) {
        const i64 end = at + q.len;
        if (q.copy) {
            out.push_back(q);
        } else {
            i64 p = at;
            auto insert = [&](i64 to) {
                if (to > p) out.push_back({to - p, false, 0, Bytes(image.begin() + std::ptrdiff_t(p), image.begin() + std::ptrdiff_t(to))});
            };
            for (; r < runs.size() && i64(runs[r].at) < end; r++) {
                insert(i64(runs[r].at));
                out.push_back({i64(runs[r].len), true, i64(runs[r].src), {}});
                p = i64(runs[r].at + runs[r].len), n += i64(runs[r].len);
            }
            insert(end);
        }
        at = end;
    }
    o.p = std::move(out);
    std::printf("short stretches of the game made copies: %zu, %lld bytes\n", runs.size(), (long long)n);
    return n;
}

// the new helper's link.json from an earlier build's (v7.286 on) and the new container
u3imp::Value relink(const u3imp::Value &old_link, const Bytes &helper) {
    Ops o = read_ops(old_link);
    const u3imp::Value *osz = old_link.get("output_size");
    need(osz && osz->i == o.size(), "link.json size differs from its ops");
    relink_ops(o, helper);
    const u3imp::Value *shell = old_link.get("shell_sha256");
    need(shell && shell->kind == u3imp::Value::String, "link.json without shell_sha256");
    return u3imp::obj({{"shell_sha256", u3imp::str(shell->s)}, {"output_size", u3imp::num(o.size())}, {"ops_zlib_b64", u3imp::str(pack_ops(o))}});
}

// ------------------------------------------------------------------------------------------------ P3 driver
bool game_running() {   // the game runtime's process (Uncharted.exe on Windows, Uncharted elsewhere)
    std::string out, err;
#ifdef _WIN32
    u3imp::run_split({"tasklist"}, fs::current_path(), {}, out, err);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return out.find("uncharted.exe") != std::string::npos;
#else
    u3imp::run_split({"ps", "-A", "-o", "comm="}, fs::current_path(), {}, out, err);
    std::istringstream lines(out);   // one command per line: a name on Linux, the full path on macOS
    for (std::string l; std::getline(lines, l);) {
        while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
        if (l == "Uncharted" || (l.size() > 10 && l.compare(l.size() - 10, 10, "/Uncharted") == 0)) return true;
    }
    return false;
#endif
}

std::string version_of(const fs::path &folder) {   // lan-lobby-v<version>
    const std::string n = u3imp::S(folder.filename());
    need(n.rfind("lan-lobby-v", 0) == 0, "build folders are named lan-lobby-v<version>: " + n);
    return n.substr(11);
}

// re.sub with a function, std::regex flavour
std::string sub(const std::string &t, const std::regex &re, const std::function<std::string(const std::smatch &)> &f, int count = 0) {
    std::string r;
    auto it = t.cbegin();
    std::smatch m;
    int n = 0;
    while ((count == 0 || n < count) && std::regex_search(it, t.cend(), m, re)) {
        r.append(it, m[0].first);
        r += f(m);
        it = m[0].second;
        n++;
        if (m[0].length() == 0) {
            if (it == t.cend()) break;
            r += *it++;
        }
    }
    r.append(it, t.cend());
    return r;
}
// the same for a pattern anchored at line starts ((?m)^...): applied to each line
std::string sub_lines(const std::string &t, const std::regex &re, const std::function<std::string(const std::smatch &)> &f, int count = 0) {
    std::string r;
    size_t pos = 0;
    int n = 0;
    while (pos <= t.size()) {
        size_t e = t.find_first_of("\r\n", pos);
        if (e == std::string::npos) e = t.size();
        std::string line = t.substr(pos, e - pos);
        std::smatch m;
        if ((count == 0 || n < count) && std::regex_search(line, m, re, std::regex_constants::match_continuous)) {
            line = f(m) + m.suffix().str();
            n++;
        }
        r += line;
        if (e == t.size()) break;
        size_t e2 = e + 1;
        if (t[e] == '\r' && e2 < t.size() && t[e2] == '\n') e2++;
        r += t.substr(e, e2 - e);
        pos = e2;
    }
    return r;
}

void install(const fs::path &root, const fs::path &newdir, const std::string &ver, const std::map<std::string, std::string> &sha) {
    if (game_running()) fail("game started during build, launchers left alone");
    const std::pair<const char *, const char *> launchers[] = {
        {"boot-linked.bin", "uncharted3_mp.cmd"}, {"boot-loop-a.bin", "uncharted3_mp_lan_test_A.cmd"}, {"boot-loop-b.bin", "uncharted3_mp_lan_test_B.cmd"}};
    for (auto [fn, cmd] : launchers) {
        const fs::path p = root / cmd;
        std::string t = u3imp::read_text(p);
        t = sub(t, std::regex(R"(lan-lobby-v[0-9][^\\"/ ]*)"), [&](const std::smatch &) { return "lan-lobby-v" + ver; });
        t = sub_lines(t, std::regex(R"((title [^\r\n]*? |echo [^\r\n]*?build )v\d+\.\d+[\w.-]*)"),
                      [&](const std::smatch &m) { return m[1].str() + "v" + ver; });
        t = sub(t, std::regex("--expected-sha256 [0-9a-f]{64}"), [&](const std::smatch &) { return "--expected-sha256 " + sha.at(fn); });
        const fs::path shift = newdir / "peek-shift.txt";
        if (fs::exists(shift)) {   // "lo hi delta": --peek addresses in [lo,hi) move by delta, once per launcher
            unsigned long long lo, hi, delta;
            need(std::sscanf(u3imp::read_text(shift).c_str(), "%llx %llx %llx", &lo, &hi, &delta) == 3, "bad peek-shift.txt");
            const std::string tag = "peek-shift v" + ver;
            if (t.find(tag) == std::string::npos) {
                t = sub(t, std::regex(R"((--peek "?[A-Za-z0-9_]+=)([0-9a-f]{6,8}))"), [&](const std::smatch &m) {
                    const unsigned long long v = std::stoull(m[2].str(), nullptr, 16);
                    char b[32];
                    std::snprintf(b, sizeof b, "%llx", v + delta);
                    return m[1].str() + (lo <= v && v < hi ? std::string(b) : m[2].str());
                });
                t = sub_lines(t, std::regex(R"((echo  New:[^\r\n]*))"), [&](const std::smatch &m) { return m[1].str() + " (" + tag + " applied)"; }, 1);
                std::printf("launcher %s: --peek addresses in %llx..%llx shifted by +%llx\n", cmd, lo, hi, delta);
            }
        }
        u3imp::write_text(p, t);
    }
    std::printf("launchers on v%s\n", ver.c_str());
}

// the frozen reference build: <folder>/boot-linked.bin, boot-loop-a.bin, boot-loop-b.bin and profile-helper.bin
Bytes ref_image(const fs::path &ref, int loop) {
    need(loop >= 0 && loop <= 2, "LAN loop must be 0, 1 or 2");
    return u3imp::read_bytes(ref / REF_IMAGE_NAME[loop]);
}

// the image hooks of a helper version: v7.245 on the crossplay hooks; v7.253 on subs 26..30 (a helper version below has
// no answer for their sub ids); then each later hook from its version on
ImageOptions version_options(int major, int minor, ImageOptions o) {
    auto from = [&](int m) { return major > 7 || (major == 7 && minor >= m); };
    o.xp_hooks = from(245);
    o.ps3net_hooks = from(253);
    o.anim16_hooks = from(274);
    o.nmh48 = from(286);
    o.glass41 = from(287);
    o.latejoin289 = from(289);
    o.weaponnum290 = from(290);
    o.legacy294 = from(294);
    return o;
}

void p3_all(const fs::path &src, const fs::path &newdir, bool do_install, const ImageOptions &opt) {
    if (do_install && game_running()) fail("game running, nothing done");
    const fs::path root = fs::absolute(newdir).parent_path().parent_path().parent_path();   // <u3mp-project>/outputs/builds/<new>
    const std::string ver = version_of(newdir);
    fs::create_directories(newdir);
    // the helper's main file: u3_lan_profiles.cpp (C++, v7.278 on) or u3_lan_profiles.c (before)
    const char *main_file = fs::exists(src / "u3_lan_profiles.cpp") ? "u3_lan_profiles.cpp" : "u3_lan_profiles.c";
    for (const char *f : {"agc_port.inc", "kr_port.inc", main_file}) fs::copy_file(src / f, newdir / f, fs::copy_options::overwrite_existing);
    for (const char *f : {"plat.h", "plat_pc.inc", "plat_ps4.inc", "plat_tls.inc", "u3_bearssl.inc", "u3_bearssl.h", "peek-shift.txt"})   // carried along once a build has them
        if (fs::exists(src / f)) fs::copy_file(src / f, newdir / f, fs::copy_options::overwrite_existing);
    int major = 0, minor = 0;
    {
        const size_t dot = ver.find('.');
        major = std::stoi(ver.substr(0, dot));
        minor = dot == std::string::npos ? 0 : std::stoi(ver.substr(dot + 1));
    }
    const bool v7253 = major > 7 || (major == 7 && minor >= 253), v7254 = major > 7 || (major == 7 && minor >= 254);
    // v7.253 on: -Os (ps3net/SPACE.md); v7.254 on: region D (version-2 container, the D segment in the images)
    p1_link(main_file, "profile-helper.bin", newdir, opt.high_bss, v7253, v7254);
    const Bytes helper = u3imp::read_bytes(newdir / "profile-helper.bin");
    auto entry4 = [](const Bytes &container) {   // region A's first 4 bytes (container offset 0x20 / 0x28 by version)
        const Bytes a = split_blob(container).a;
        need(a.size() >= 4, "helper region A is empty");
        return slice(a, 0, 4);
    };
    const Bytes old = entry4(u3imp::read_bytes(src / "profile-helper.bin")), cur = entry4(helper);
    // the first code bytes: a function that takes the .text.entry attribute by accident would change them
    need(old == cur, "helper entry changed: " + tohex(cur) + " against " + tohex(old) + "; something now links ahead of u3_profile_event");
    fs::remove(newdir / "profile-helper.o");
    const fs::path ref = root / "outputs/builds/lan-lobby-v7.212";
    const ImageOptions xopt = version_options(major, minor, opt);
    const Bytes ref_helper = u3imp::read_bytes(ref / "profile-helper.bin");
    std::map<std::string, std::string> sha;
    for (int loop = 0; loop < 3; loop++) {
        const Bytes img = build_image(ref_image(ref, loop), ref_helper, helper, loop, xopt);
        u3imp::write_bytes(newdir / REF_IMAGE_NAME[loop], img);
        sha[REF_IMAGE_NAME[loop]] = u3imp::sha256_hex(img);
        std::printf("%s %s\n", REF_IMAGE_NAME[loop], sha[REF_IMAGE_NAME[loop]].c_str());
    }
    if (do_install) install(root, newdir, ver, sha);
}

// ------------------------------------------------------------------------------------------------ P5 with the game
// For a helper that needs a new image hook (relink keeps the earlier image's hooks): the release image by P2 (LAN loop
// 0, the hooks of <new version>), then its link.json as the importer reads it: every stretch of 32 bytes or more that
// the player's menu shell holds (made here from the PS4 game, as on the player's PC) becomes a copy, and only the rest,
// the helper build's own bytes, is inserted. Refused when an inserted 32-byte window is in the shell (game bytes).
uint64_t hash32(const uint8_t *w) {
    uint64_t h = 1469598103934665603ull;
    for (int x = 0; x < 32; x++) h = (h ^ w[x]) * 1099511628211ull;
    return h;
}
std::string delta_ops(const Bytes &img, const Bytes &shell) {
    std::unordered_map<uint64_t, uint64_t> index;   // the shell's 32-byte windows at 16-aligned offsets (first occurrence)
    index.reserve(shell.size() / 16 + 1);
    for (uint64_t o = 0; o + 32 <= shell.size(); o += 16) index.emplace(hash32(&shell[o]), o);
    std::string ops;
    auto put = [&](uint64_t v) { ops.append(reinterpret_cast<const char *>(&v), 8); };
    size_t pos = 0, lit = 0;
    int64_t shift = 0;   // the last copy's offset difference: tried first (keeps the image aligned)
    auto match_len = [&](uint64_t s, size_t p) {
        size_t n = 0;
        while (p + n < img.size() && s + n < shell.size() && img[p + n] == shell[s + n]) n++;
        return n;
    };
    auto insert = [&](size_t end) {
        if (end <= lit) return;
        ops += 'I';
        put(end - lit);
        ops.append(reinterpret_cast<const char *>(&img[lit]), end - lit);
        // no 32-byte window of the inserted bytes may be in the shell (a run of one byte value is no game content)
        for (size_t k = lit; k + 32 <= end; k++) {
            bool flat = true;
            for (int q = 1; q < 32; q++) flat = flat && img[k + q] == img[k];
            if (flat) continue;
            auto f = index.find(hash32(&img[k]));
            need(f == index.end() || std::memcmp(&shell[f->second], &img[k], 32) != 0,
                 "inserted bytes at image offset " + hx(i64(k)) + " are also in the menu shell at " + hx(i64(f == index.end() ? 0 : f->second)));
        }
    };
    while (pos + 32 <= img.size()) {
        std::optional<uint64_t> s;
        const int64_t e = int64_t(pos) + shift;
        if (e >= 0 && uint64_t(e) + 48 <= shell.size() && match_len(uint64_t(e), pos) >= 32) s = uint64_t(e);
        if (!s) {
            auto f = index.find(hash32(&img[pos]));
            if (f != index.end() && match_len(f->second, pos) >= 32) {
                uint64_t so = f->second;   // back up to where the match starts, within the pending insert
                size_t po = pos;
                while (po > lit && so > 0 && img[po - 1] == shell[so - 1]) po--, so--;
                if (match_len(so, po) >= 32) pos = po, s = so;
            }
        }
        if (!s) {
            pos++;
            continue;
        }
        const size_t n = match_len(*s, pos);
        insert(pos);
        ops += 'C';
        put(*s);
        put(n);
        shift = int64_t(*s) - int64_t(pos);
        pos += n;
        lit = pos;
    }
    insert(img.size());
    return ops;
}

// the menu shell a build folder's link.json copies from, made from the PS4 game as on the player's PC
Bytes shell_from_game(const u3imp::BuildInfo &b, const std::string &shell_text, const fs::path &game) {
    const fs::path work = fs::temp_directory_path() / "u3hb-link-game";
    fs::create_directories(work);
    const Bytes raw = u3imp::prepare_base(game, work, b, [](const std::string &l) { std::printf("%s\n", l.c_str()); }, std::nullopt);
    u3imp::Value shell_delta;
    need(json::parse(shell_text, shell_delta), "menu-shell.json is not JSON");
    Bytes shell = u3imp::apply_menu_shell(raw, shell_delta);
    u3imp::rmtree(work);
    return shell;
}

// A build folder whose link.json still holds short stretches of the game (every build up to v7.329): they become copies.
// The image stays the same; link.json and its hash in build.json change. relink keeps the copies from then on.
void own_bytes(const fs::path &folder, const fs::path &game) {
    const u3imp::BuildInfo b = u3imp::build_info(folder.parent_path().parent_path(), u3imp::S(folder.filename()).substr(1));
    const Bytes shell = shell_from_game(b, u3imp::read_text(folder / "menu-shell.json"), game);
    u3imp::Value link;
    need(json::parse(u3imp::read_text(folder / "link.json"), link), "link.json is not JSON");
    const Bytes before = u3imp::apply_link(shell, link);
    Ops o = read_ops(link);
    copy_short_runs(o, shell);
    link.set("ops_zlib_b64", u3imp::str(pack_ops(o)));
    need(u3imp::apply_link(shell, link) == before, "the image changed: nothing written");
    const std::string link_text = u3imp::dump_indent1(link) + "\n";
    u3imp::Value info = b.info, files = u3imp::Value::object();
    files.set("link.json", u3imp::str(u3imp::sha256_hex(link_text)));
    info.set("files", files);
    u3imp::write_text(folder / "link.json", link_text);
    u3imp::write_text(folder / "build.json", u3imp::dump_indent1(info) + "\n");
    std::printf("%s: same image %s, link.json %s\n", u3imp::S(folder).c_str(), u3imp::sha256_hex(before).c_str(), u3imp::sha256_hex(link_text).c_str());
}

// the new helper's build folder from an earlier one (for its build.json and menu shell), the container, the frozen v7.212
// references of P2 and the PS4 game
void link_game(const fs::path &from, const Bytes &helper, const fs::path &ref, const fs::path &game, const fs::path &to, const std::string &ver) {
    const size_t dot = ver.find('.');
    need(dot != std::string::npos, "bad version " + ver);
    const ImageOptions o = version_options(std::stoi(ver.substr(0, dot)), std::stoi(ver.substr(dot + 1)), ImageOptions{});
    const Bytes img = build_image(ref_image(ref, 0), u3imp::read_bytes(ref / "profile-helper.bin"), helper, 0, o);
    const std::string old_ver = u3imp::S(from.filename()).substr(1);   // v<version>
    const u3imp::BuildInfo b = u3imp::build_info(from.parent_path().parent_path(), old_ver);
    const std::string shell_text = u3imp::read_text(from / "menu-shell.json");
    const Bytes shell = shell_from_game(b, shell_text, game);
    Ops ops = parse_ops(delta_ops(img, shell));
    copy_short_runs(ops, shell);
    const std::string want = u3imp::sha256_hex(img);
    const u3imp::Value link = u3imp::obj({{"shell_sha256", u3imp::str(u3imp::sha256_hex(shell))},
                                          {"output_sha256", u3imp::str(want)},
                                          {"output_size", u3imp::num((long long)img.size())},
                                          {"ops_zlib_b64", u3imp::str(pack_ops(ops))}});
    need(u3imp::sha256_hex(u3imp::apply_link(shell, link)) == want, "link.json round trip failed");
    const std::string link_text = u3imp::dump_indent1(link) + "\n";
    // build.json: the earlier one with the new version, image hash (after menu_shell_sha256) and link.json hash
    u3imp::Value info = u3imp::Value::object();
    for (const auto &[k, v] : b.info.fields) {
        if (k == "image_sha256") continue;
        info.set(k, k == "version" ? u3imp::str(ver) : v);
        if (k == "menu_shell_sha256") info.set("image_sha256", u3imp::str(want));
    }
    u3imp::Value files = u3imp::Value::object();
    files.set("link.json", u3imp::str(u3imp::sha256_hex(link_text)));
    info.set("files", files);
    fs::create_directories(to);
    u3imp::write_text(to / "link.json", link_text);
    u3imp::write_text(to / "menu-shell.json", shell_text);
    u3imp::write_text(to / "build.json", u3imp::dump_indent1(info) + "\n");
    std::printf("%s: v%s, image %s, link.json %s\n", u3imp::S(to).c_str(), ver.c_str(), want.c_str(), u3imp::sha256_hex(link_text).c_str());
}

int main_utf8(std::vector<std::string> a) {
    ImageOptions opt;
    bool do_install = false;
    for (auto it = a.begin(); it != a.end();) {   // options, anywhere after the command
        if (it != a.begin() && (*it == "--no-high-bss" || *it == "--install")) {
            (*it == "--no-high-bss" ? opt.high_bss : do_install) = *it == "--install";
            it = a.erase(it);
        } else ++it;
    }
    bool size = false, region_d = false;   // link --Os: -Os instead of -O2; --region-d: region D ("all" decides both by the version)
    if (!a.empty() && a[0] == "link")
        for (auto it = a.begin() + 1; it != a.end();) {
            if (*it == "--Os" || *it == "--region-d") {
                (*it == "--Os" ? size : region_d) = true;
                it = a.erase(it);
            } else ++it;
        }
    if (a.size() == 3 && a[0] == "link" && !do_install) {
        p1_link(a[1], a[2], fs::current_path(), opt.high_bss, size, region_d);
        return 0;
    }
    if (!a.empty() && a[0] == "image")   // --xp: helpers v7.245 on; --ps3net: v7.253 on (implies --xp)
        for (auto it = a.begin() + 1; it != a.end();) {
            if (*it == "--xp" || *it == "--ps3net" || *it == "--anim16") {
                opt.xp_hooks = true;
                opt.ps3net_hooks = opt.ps3net_hooks || *it == "--ps3net" || *it == "--anim16";
                opt.anim16_hooks = opt.anim16_hooks || *it == "--anim16";
                it = a.erase(it);
            } else if (*it == "--glass41") {   // helpers v7.287 on
                opt.glass41 = true;
                it = a.erase(it);
            } else if (*it == "--latejoin289") {   // helpers v7.289 on
                opt.latejoin289 = true;
                it = a.erase(it);
            } else if (*it == "--legacy294") {   // helpers v7.294 on
                opt.legacy294 = true;
                it = a.erase(it);
            } else if (*it == "--weaponnum290") {   // helpers v7.290 on
                opt.weaponnum290 = true;
                it = a.erase(it);
            } else if (*it == "--nmh48") {   // helpers v7.286 on
                opt.nmh48 = true;
                it = a.erase(it);
            } else ++it;
        }
    if (a.size() == 5 && a[0] == "image" && !do_install) {
        const fs::path ref = u3imp::P(a[1]);
        const int loop = std::stoi(a[3]);
        const Bytes img = build_image(ref_image(ref, loop), u3imp::read_bytes(ref / "profile-helper.bin"), u3imp::read_bytes(u3imp::P(a[2])), loop, opt);
        u3imp::write_bytes(u3imp::P(a[4]), img);
        std::printf("%s\n", u3imp::sha256_hex(img).c_str());
        return 0;
    }
    if (a.size() == 5 && a[0] == "relink") {   // relink <earlier build folder> <helper.bin> <out folder> <new version>
        const fs::path from = u3imp::P(a[1]), to = u3imp::P(a[3]);
        const u3imp::Value old_info = u3imp::load_json(from / "build.json");
        const std::string shell = u3imp::read_text(from / "menu-shell.json");
        const u3imp::Value link = relink(u3imp::load_json(from / "link.json"), u3imp::read_bytes(u3imp::P(a[2])));
        const std::string link_text = u3imp::dump_indent1(link) + "\n";
        // build.json: the earlier one with the new version and link.json hash, and no image hash (unknown without the game)
        u3imp::Value info = u3imp::Value::object();
        for (const auto &[k, v] : old_info.fields)
            if (k != "image_sha256") info.set(k, v);
        info.set("version", u3imp::str(a[4]));
        u3imp::Value files = u3imp::Value::object();
        files.set("link.json", u3imp::str(u3imp::sha256_hex(link_text)));
        info.set("files", files);
        fs::create_directories(to);
        u3imp::write_text(to / "link.json", link_text);
        u3imp::write_text(to / "menu-shell.json", shell);
        u3imp::write_text(to / "build.json", u3imp::dump_indent1(info) + "\n");
        std::printf("%s: v%s, %lld bytes of image, link.json %s\n", a[3].c_str(), a[4].c_str(), link.get("output_size")->i,
                    u3imp::sha256_hex(link_text).c_str());
        return 0;
    }
    if (a.size() == 7 && a[0] == "link-game") {   // link-game <earlier build folder> <helper.bin> <ref folder> <PS4 game> <out folder> <new version>
        link_game(u3imp::P(a[1]), u3imp::read_bytes(u3imp::P(a[2])), u3imp::P(a[3]), u3imp::P(a[4]), u3imp::P(a[5]), a[6]);
        return 0;
    }
    if (a.size() == 3 && a[0] == "own-bytes") {   // own-bytes <build folder v<version>> <PS4 game>
        own_bytes(u3imp::P(a[1]), u3imp::P(a[2]));
        return 0;
    }
    if (a.size() == 4 && a[0] == "relink-check") {   // relink-check <ref folder> <earlier image> <helper.bin>
        // P4 against P2 on the same inputs: the earlier image (every byte inserted) relinked with <helper.bin> must be
        // the image P2 builds from the frozen references for it (LAN loop 0, every hook of v7.294 and later)
        const fs::path ref = u3imp::P(a[1]);
        const Bytes helper = u3imp::read_bytes(u3imp::P(a[3]));
        ImageOptions o = opt;
        o.xp_hooks = o.ps3net_hooks = o.anim16_hooks = o.nmh48 = o.glass41 = o.latejoin289 = o.weaponnum290 = o.legacy294 = true;
        const Bytes p2 = build_image(ref_image(ref, 0), u3imp::read_bytes(ref / "profile-helper.bin"), helper, 0, o);
        Ops ops;
        Bytes earlier = u3imp::read_bytes(u3imp::P(a[2]));
        ops.p.push_back({i64(earlier.size()), false, 0, std::move(earlier)});
        relink_ops(ops, helper);
        const std::optional<Bytes> p4 = ops.known(0, ops.size());
        const bool same = p4 && *p4 == p2;
        std::printf("%s: relink %s P2 (%zu bytes)\n", a[3].c_str(), same ? "=" : "DIFFERS FROM", p2.size());
        return same ? 0 : 1;
    }
    if (a.size() == 3 && a[0] == "all") {
        p3_all(u3imp::P(a[1]), u3imp::P(a[2]), do_install, opt);
        return 0;
    }
    std::fprintf(stderr, "usage: u3_helper_build link [--no-high-bss] [--Os] [--region-d] <source.c> <out.bin>\n"
                         "       u3_helper_build image [--no-high-bss] <ref folder> <helper.bin> <lan loop 0|1|2> <out.bin> [--xp | --ps3net | --anim16] [--nmh48] [--glass41] [--latejoin289] [--weaponnum290] [--legacy294]\n"
                         "       u3_helper_build all [--no-high-bss] <src folder> <new folder> [--install]\n"
                         "       u3_helper_build relink <earlier build folder> <helper.bin> <out folder> <new version>\n"
                         "       u3_helper_build relink-check <ref folder> <earlier image> <helper.bin>\n"
                         "       u3_helper_build link-game <earlier build folder> <helper.bin> <ref folder> <PS4 game folder> <out folder> <new version>\n"
                         "       u3_helper_build own-bytes <build folder> <PS4 game folder>\n");
    return 2;
}

}  // namespace u3hb

#ifdef _WIN32
int wmain(int argc, wchar_t **argv) {
    std::vector<std::string> a;
    for (int i = 1; i < argc; i++) {
        const int n = WideCharToMultiByte(CP_UTF8, 0, argv[i], -1, nullptr, 0, nullptr, nullptr);
        std::string s(n > 0 ? n - 1 : 0, '\0');
        if (n > 1) WideCharToMultiByte(CP_UTF8, 0, argv[i], -1, s.data(), n, nullptr, nullptr);
        a.push_back(s);
    }
#else
int main(int argc, char **argv) {   // Linux and macOS: the arguments are UTF-8 already
    std::vector<std::string> a(argv + 1, argv + argc);
#endif
    try {
        return u3hb::main_utf8(a);
    } catch (const std::exception &e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
}
