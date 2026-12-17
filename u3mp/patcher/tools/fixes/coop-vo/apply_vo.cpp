// The Fort co-op voice entries, part of recipe step coop-voice-all (coop-voice2/apply_coop_vox.cpp): the 84 vox
// entries the PS4 vox-mp.bin lacks, converted from PS3 1.19 (dlc-patch18.psarc dc1/vox-mp.bin) and appended. Their speech
// streams are copy-ps3-speech's (goty-speech-<lang>.psarc, every speech language of the PS4 copy); this only checks them.
// Entry (PS3 0x28 BE -> PS4 0x30 LE, an object with the type word before it): id, two u16 + two u8, flags, tag, a u16
// pair + two u8 (the last = the block count), the blocks {id, 0, u16 + two u8, line count, lines*} and the lines
// {name*, 0, 0, 0, u32, u16 + two u8} (PS4 0x20 bytes). Anything else in an entry stops the step. The PS4 symbol table
// grows (the data moves by 16 bytes per new symbol), the new symbols are sorted in, the relocation bitmap rebuilt.
#include "proc.hpp"
#include "psarc.hpp"
#include "u3fix.hpp"

#include <set>

namespace u3 {
namespace {

const uint32_t VOX = 0xe3825e8d;

struct DcInfo {
    uint64_t reloc;
    struct Sym {
        uint32_t s, t;
        uint64_t o;
    };
    std::vector<Sym> syms;
    std::set<uint64_t> ptrs;
};
uint32_t rd32(const Bytes &d, uint64_t o, bool be) {
    if (o + 4 > d.size()) throw Stop("struct.error: unpack_from requires a buffer of at least 4 bytes");
    return be ? be32(d, size_t(o)) : rd32le(d, size_t(o));
}
uint64_t rd64(const Bytes &d, uint64_t o) {
    if (o + 8 > d.size()) throw Stop("struct.error: unpack_from requires a buffer of at least 8 bytes");
    return rd64le(d, size_t(o));
}
DcInfo read_dc(const Bytes &d, bool be) {
    DcInfo r;
    r.reloc = be ? rd32(d, 8, true) : rd64(d, 8);
    const uint32_t n = rd32(d, 0x14, be);
    uint64_t o = 0x18;
    for (uint32_t i = 0; i < n; i++) {
        if (be) r.syms.push_back({rd32(d, o, true), rd32(d, o + 4, true), rd32(d, o + 8, true)}), o += 12;
        else r.syms.push_back({rd32(d, o, false), rd32(d, o + 4, false), rd64(d, o + 8)}), o += 16;
    }
    const uint32_t cnt = rd32(d, r.reloc, be);
    const int ps = be ? 4 : 8;
    for (uint64_t bi = 0; bi < cnt && r.reloc + 4 + bi < d.size(); bi++) {
        const uint8_t b = d[size_t(r.reloc + 4 + bi)];
        for (int k = 0; k < 8; k++)
            if (b >> k & 1) r.ptrs.insert((bi * 8 + uint64_t(be ? 7 - k : k)) * uint64_t(ps));
    }
    return r;
}
std::string cstr(const Bytes &d, uint64_t o) {
    uint64_t e = o;
    while (e < d.size() && d[size_t(e)]) e++;
    if (e >= d.size()) throw Stop("ValueError: subsection not found");
    return std::string(d.begin() + std::ptrdiff_t(o), d.begin() + std::ptrdiff_t(e));
}
Bytes sub(const Bytes &d, uint64_t a, uint64_t b) {
    a = std::min<uint64_t>(a, d.size());
    b = std::min<uint64_t>(std::max(a, b), d.size());
    return Bytes(d.begin() + std::ptrdiff_t(a), d.begin() + std::ptrdiff_t(b));
}

struct Line {
    std::string name;
    uint32_t ls;
    Bytes lf;
};
struct Block {
    uint32_t sid;
    Bytes bf;
    std::vector<Line> lines;
};
struct Entry {
    uint32_t h, flags, tag;
    Bytes b4, meta;
    std::vector<Block> blocks;
};

// a PS3 big-endian vox entry at o; stops on anything this converter does not handle
Entry conv_entry(const Bytes &a, const std::set<uint64_t> &ap, uint64_t o) {
    auto u = [&](uint64_t p) { return rd32(a, p, true); };
    Entry e;
    e.h = u(o);
    e.b4 = sub(a, o + 4, o + 8);
    if (u(o + 8) || u(o + 0xc) || u(o + 0x10) || u(o + 0x18)) throw Stop(u3::fmt("entry %08x has fields this converter does not handle", e.h));
    e.flags = u(o + 0x14);
    e.tag = u(o + 0x1c);
    e.meta = sub(a, o + 0x20, o + 0x24);
    if (e.meta.size() < 4) throw Stop("IndexError: index out of range");
    const int nblocks = e.meta[3];
    if (!nblocks || !ap.count(o + 0x24)) throw Stop(u3::fmt("entry %08x: no blocks", e.h));
    const uint64_t bp = u(o + 0x24);
    for (int i = 0; i < nblocks; i++) {
        const uint64_t q = bp + uint64_t(i) * 0x18;
        Block b;
        b.sid = u(q);
        const uint32_t zero = u(q + 4);
        b.bf = sub(a, q + 8, q + 0xc);
        const uint32_t count = u(q + 0xc), lp = u(q + 0x10);
        if (zero || !ap.count(q + 0x10)) throw Stop(u3::fmt("entry %08x: block %d layout", e.h, i));
        for (uint32_t k = 0; k < count; k++) {
            const uint64_t l = lp + uint64_t(k) * 0x18;
            if (!ap.count(l) || u(l + 4) || u(l + 8) || u(l + 0xc)) throw Stop(u3::fmt("entry %08x: line %u layout", e.h, k));
            b.lines.push_back({cstr(a, u(l)), u(l + 0x10), sub(a, l + 0x14, l + 0x18)});
        }
        e.blocks.push_back(std::move(b));
    }
    return e;
}
Bytes sw16x(const Bytes &b) {   // swap the first u16, keep bytes 2..3
    if (b.size() < 2) throw Stop("IndexError: index out of range");
    Bytes o{b[1], b[0]};
    o.insert(o.end(), b.begin() + std::min<std::ptrdiff_t>(2, std::ptrdiff_t(b.size())), b.begin() + std::min<std::ptrdiff_t>(4, std::ptrdiff_t(b.size())));
    return o;
}

struct Built {
    Bytes res;
    std::vector<DcInfo::Sym> add;
    std::vector<Entry> entries;
};
Built build(const Bytes &c, const Bytes &a) {
    const DcInfo C = read_dc(c, false), A = read_dc(a, true);
    std::set<uint32_t> have;
    for (const auto &s : C.syms) have.insert(s.s);
    Built B;
    for (const auto &s : A.syms)
        if (!have.count(s.s)) B.add.push_back(s);
    std::string bad;
    for (const auto &s : B.add)
        if (s.t != VOX) bad += (bad.empty() ? "" : ", ") + u3::fmt("'%#x'", s.t);
    if (!bad.empty()) throw Stop("non-vox symbols to add: [" + bad + "]");
    for (const auto &s : B.add) B.entries.push_back(conv_entry(a, A.ptrs, s.o));
    const uint64_t shift = B.add.size() * 16;
    const uint64_t tbl_old_end = 0x18 + C.syms.size() * 16;
    Bytes body = sub(c, tbl_old_end, C.reloc);
    std::set<uint64_t> new_ptrs;
    auto put = [&](uint64_t at, uint64_t v, int n) {
        if (at + uint64_t(n) > body.size()) throw Stop("struct.error: pack_into out of range");
        for (int k = 0; k < n; k++) body[size_t(at) + size_t(k)] = uint8_t(v >> (8 * k));
    };
    for (uint64_t p : C.ptrs)
        if (p >= tbl_old_end) {
            put(p - tbl_old_end, rd64(c, p) + shift, 8);
            new_ptrs.insert(p + shift);
        }
    const uint64_t base = tbl_old_end + shift;
    std::vector<DcInfo::Sym> out_syms;
    for (const auto &s : C.syms) out_syms.push_back({s.s, s.t, s.o + shift});
    auto here = [&] { return base + body.size(); };
    auto pad = [&](uint64_t n) {
        while (here() % n) body.push_back(0);
    };
    std::vector<std::string> order;   // the line names, first use first
    std::map<std::string, uint64_t> strs;
    for (const Entry &e : B.entries)
        for (const Block &b : e.blocks)
            for (const Line &l : b.lines)
                if (!strs.count(l.name)) strs[l.name] = 0, order.push_back(l.name);
    for (const std::string &s : order) {
        strs[s] = here();
        body.insert(body.end(), s.begin(), s.end());
        body.push_back(0);
    }
    auto putq = [&](uint64_t pos, uint64_t v) {
        put(pos - base, v, 8);
        new_ptrs.insert(pos);
    };
    auto setb = [&](uint64_t pos, const Bytes &b) {
        if (pos - base + b.size() > body.size()) throw Stop("slice assignment out of range");
        std::copy(b.begin(), b.end(), body.begin() + std::ptrdiff_t(pos - base));
    };
    for (size_t ei = 0; ei < B.entries.size(); ei++) {
        const Entry &e = B.entries[ei];
        pad(16);
        body.resize(body.size() + 12, 0);   // a 16-byte aligned object with its type just before it
        for (int k = 0; k < 4; k++) body.push_back(uint8_t(VOX >> (8 * k)));
        const uint64_t off = here();
        body.resize(body.size() + 0x28, 0);
        put(off - base, e.h, 4);
        setb(off + 4, sw16x(e.b4));
        put(off - base + 0x18, e.flags, 4);
        put(off - base + 0x20, e.tag, 4);
        setb(off + 0x24, sw16x(e.meta));
        const uint64_t blk_at = here() + 8;
        body.resize(body.size() + 8, 0);
        putq(off + 0x28, blk_at);
        body.resize(body.size() + 0x18 * e.blocks.size(), 0);
        for (size_t i = 0; i < e.blocks.size(); i++) {
            const Block &b = e.blocks[i];
            const uint64_t q = blk_at + i * 0x18;
            put(q - base, b.sid, 4);
            setb(q + 8, sw16x(b.bf));
            put(q - base + 0xc, b.lines.size(), 4);
            const uint64_t la = here();
            body.resize(body.size() + 0x20 * b.lines.size(), 0);
            putq(q + 0x10, la);
            for (size_t k = 0; k < b.lines.size(); k++) {
                const uint64_t l = la + k * 0x20;
                putq(l, strs.at(b.lines[k].name));
                put(l + 0x18 - base, b.lines[k].ls, 4);
                setb(l + 0x1c, sw16x(b.lines[k].lf));
            }
        }
        out_syms.push_back({B.add[ei].s, B.add[ei].t, off});
    }
    std::stable_sort(out_syms.begin(), out_syms.end(), [](const auto &x, const auto &y) { return x.s < y.s; });
    while (here() % 16) body.push_back(0);
    const uint64_t reloc = here();
    Bytes res = sub(c, 0, 0x18);
    for (int k = 0; k < 8; k++) res[8 + size_t(k)] = uint8_t(reloc >> (8 * k));
    for (int k = 0; k < 4; k++) res[0x14 + size_t(k)] = uint8_t(out_syms.size() >> (8 * k));
    for (const auto &s : out_syms) {
        for (int k = 0; k < 4; k++) res.push_back(uint8_t(s.s >> (8 * k)));
        for (int k = 0; k < 4; k++) res.push_back(uint8_t(s.t >> (8 * k)));
        for (int k = 0; k < 8; k++) res.push_back(uint8_t(s.o >> (8 * k)));
    }
    // the symbol table slots are pointer slots in the retail bitmap too, when it marks them
    if (C.ptrs.count(0x20))
        for (size_t i = 0; i < out_syms.size(); i++) new_ptrs.insert(0x18 + i * 16 + 8);
    res.insert(res.end(), body.begin(), body.end());
    const uint64_t nbytes = (reloc + 63) / 64;
    Bytes bm(size_t(nbytes), 0);
    for (uint64_t p : new_ptrs) {
        const uint64_t w = p / 8;
        bm.at(size_t(w / 8)) |= uint8_t(1 << (w % 8));
    }
    for (int k = 0; k < 4; k++) res.push_back(uint8_t(nbytes >> (8 * k)));
    res.insert(res.end(), bm.begin(), bm.end());
    B.res = std::move(res);
    return B;
}

// the old entries unchanged, the new ones in place; the line names in order. An old entry whose first field is a
// pointer must hold the moved pointer (apply_vo.py compared the raw bytes, which fails on such an entry, e.g.
// 87b03989 of the retail vox-mp.bin, although its build equals the reference file)
std::vector<std::string> verify(const Bytes &res, const Bytes &retail, const std::vector<Entry> &entries, uint64_t shift) {
    const DcInfo R = read_dc(res, false), O = read_dc(retail, false);
    std::map<uint32_t, uint64_t> by;
    for (const auto &s : R.syms) by[s.s] = s.o;
    for (size_t i = 0; i + 1 < R.syms.size(); i++)
        if (R.syms[i].s > R.syms[i + 1].s) throw Stop("AssertionError: symbols not sorted");
    int bad = 0;
    for (const auto &s : O.syms) {
        const uint64_t n = by.at(s.s);
        const bool same = O.ptrs.count(s.o) ? R.ptrs.count(n) && rd64(res, n) == rd64(retail, s.o) + shift : sub(retail, s.o, s.o + 8) == sub(res, n, n + 8);
        if (!same) bad++;
    }
    if (bad) throw Stop(u3::fmt("AssertionError: old entries changed: %d", bad));
    std::vector<std::string> lines;
    for (const Entry &e : entries) {
        const uint64_t o = by.at(e.h);
        if (rd32(res, o - 4, false) != VOX) throw Stop("AssertionError: entry type");
        const uint64_t blk = rd64(res, o + 0x28);
        for (size_t i = 0; i < e.blocks.size(); i++) {
            const uint64_t q = blk + i * 0x18;
            if (rd32(res, q, false) != e.blocks[i].sid) throw Stop("AssertionError: block id");
            const uint64_t la = rd64(res, q + 0x10);
            for (size_t k = 0; k < e.blocks[i].lines.size(); k++) {
                const std::string nm = cstr(res, rd64(res, la + k * 0x20));
                if (nm != e.blocks[i].lines[k].name) throw Stop("AssertionError: line name");
                lines.push_back(nm);
            }
        }
    }
    return lines;
}

std::string base_noext(const std::string &n) {   // os.path.basename(n)[:-5]
    const size_t k = n.find_last_of("/\\");
    const std::string b = k == std::string::npos ? n : n.substr(k + 1);
    return b.size() >= 5 ? b.substr(0, b.size() - 5) : "";
}

}  // namespace

Bytes fort_vox_mp(const std::string &ps4, const std::string &ps3_update, const std::string &speech_english) {
    const Bytes c = read_file(upath(ps4 + "/u3data/build/main/dc1/ps4/vox-mp.bin"));
    Psarc p(upath(ps3_update + "/dlc-patch18.psarc"));
    std::optional<Bytes> ps3;
    for (size_t i = 0; i < p.names.size(); i++) {
        const std::string &n = p.names[i];
        if (n.size() >= 14 && n.compare(n.size() - 14, 14, "dc1/vox-mp.bin") == 0) ps3 = p.read(i + 1);
    }
    if (!ps3) throw Stop("PS3 vox-mp.bin not found");
    const Built b = build(c, *ps3);
    const std::vector<std::string> lines = verify(b.res, c, b.entries, b.add.size() * 16);
    // every line the new entries name has its speech stream: in the overlay (copy-ps3-speech copies them, in every
    // speech language) or in the PS4 copy's own english_ps4.psarc
    std::set<std::string> in_ps4;
    {
        Psarc e4(upath(ps4 + "/u3data/build/main/sound1/streams/speech/english_ps4.psarc"));
        for (const std::string &n : e4.names) in_ps4.insert(base_noext(n));
    }
    std::string missing;
    for (const std::string &l : lines)
        if (!in_ps4.count(l) && !fs::exists(upath(speech_english + l + ".xvag"))) missing += (missing.empty() ? "" : ", ") + l;
    if (!missing.empty()) throw Stop("Fort co-op lines without a speech stream (the copy-ps3-speech list lacks them): " + missing);
    std::printf("vox-mp.bin: %zu Fort co-op entries from the PS3 1.19 vox-mp.bin (%zu lines, every one with its speech "
                "stream), %zu -> %zu bytes\n", b.add.size(), lines.size(), c.size(), b.res.size());
    return b.res;
}

// A character voice module (dc1/vox-mp/characters/<name>-event.bin, dc1/vox/characters/<name>.bin) holds one object: a
// word, a map count (1) and a pointer to the map. The map has a slot count, the event ids of its slots and a pointer per
// slot to that event's block (none for an empty slot); a block (an object with its type word before it, like the map)
// has two words, a u16 + two u8, its line count and a pointer to its lines; a line is the line name pointer, three zero
// words, a word and a u16 + two u8 (PS3 0x18 bytes, PS4 0x20). The PS3 module lays them out in that order (lines in
// block order), then the line names. The PS4 module keeps the order, with 8-byte pointers and 8-byte alignment, and the
// name strings byte for byte. Anything else stops the conversion.
namespace {
const uint32_t CHAR_VOX = 0xf72e9cb9;
struct CharVox {
    uint32_t sid = 0, w0 = 0, n = 0, sw10 = 0, map_type = 0, blk_type = 0;
    struct Blk {
        Bytes w;   // the first two words, as stored
        Bytes f;   // u16 + two u8, as stored
        uint32_t count = 0;
        uint64_t lines = 0;   // offset in the source module
    };
    std::vector<uint32_t> keys;
    std::vector<int> slot_blk;   // block index of each slot, -1 for none
    std::vector<Blk> blks;
    struct Line {
        uint64_t name, q;   // name offset in the source module, the u64
        uint32_t w;
        Bytes f;   // u16 + two u8, as stored
    };
    std::vector<std::vector<Line>> lines;   // per block
    uint64_t str_begin = 0, str_end = 0;
};
// parses a PS3 (big endian) or PS4 (little endian) character voice module; ps3: also checks the PS3 layout the PS4 one
// is made from
CharVox parse_char_vox(const Bytes &d) {
    if (d.size() < 0x30) throw Stop("character voice module too short");
    const bool be = d[0] == 'D';
    const int ps = be ? 4 : 8;
    const DcInfo I = read_dc(d, be);
    auto u = [&](uint64_t o) { return rd32(d, o, be); };
    auto p = [&](uint64_t o) -> uint64_t {
        if (!I.ptrs.count(o)) throw Stop(u3::fmt("character voice module: no pointer at %#llx", (unsigned long long)o));
        return be ? u(o) : rd64(d, o);
    };
    if (I.syms.size() != 1 || I.syms[0].t != CHAR_VOX) throw Stop("character voice module: not one voice table");
    CharVox c;
    c.sid = I.syms[0].s;
    c.sw10 = u(0x10);
    const uint64_t t = I.syms[0].o;
    c.w0 = u(t);
    c.n = u(t + 4);   // a word (0 or 1)
    const uint64_t m = p(t + 8), cnt = u(m), kp = p(m + uint64_t(ps)), vp = p(m + 2 * uint64_t(ps));
    c.map_type = u(m - 4);
    for (uint64_t i = 0; i < cnt; i++) c.keys.push_back(u(kp + 4 * i));
    uint64_t at = 0;   // PS3 layout: every part right after the one before
    if (be && (m != t + 0x10 || kp != m + 0xc || vp != kp + 4 * cnt)) throw Stop("character voice module: map layout");
    at = vp + uint64_t(ps) * cnt;
    for (uint64_t i = 0; i < cnt; i++) {
        const uint64_t v = be ? u(vp + 4 * i) : rd64(d, vp + 8 * i);
        if (!v) {
            if (I.ptrs.count(vp + uint64_t(ps) * i)) throw Stop("character voice module: null slot marked as a pointer");
            c.slot_blk.push_back(-1);
            continue;
        }
        p(vp + uint64_t(ps) * i);
        if (be) {
            if (v != at + 4) throw Stop("character voice module: block layout");
            at = v + 0x14;
        }
        if (c.blk_type && u(v - 4) != c.blk_type) throw Stop("character voice module: block types differ");
        c.blk_type = u(v - 4);
        CharVox::Blk b;
        b.w = sub(d, v, v + 8);
        b.f = sub(d, v + 8, v + 0xc);
        b.count = u(v + 0xc);
        b.lines = b.count ? p(v + 0x10) : 0;
        if (!b.count && u(v + 0x10)) throw Stop("character voice module: lines of an empty block");
        c.slot_blk.push_back(int(c.blks.size()));
        c.blks.push_back(b);
    }
    for (const CharVox::Blk &b : c.blks) {
        std::vector<CharVox::Line> ls;
        if (be && b.count) {
            while (at % 8) at++;
            if (b.lines != at) throw Stop("character voice module: line layout");
        }
        const uint64_t ls_size = be ? 0x18 : 0x20;
        for (uint32_t k = 0; k < b.count; k++) {
            const uint64_t l = b.lines + k * ls_size, nm = p(l);
            // PS3 {name, 0, u64, word, u16 + two u8}, PS4 {name, 0, u64, word, u16 + two u8}
            if (u(l + uint64_t(ps)) || (!be && u(l + 0xc))) throw Stop(u3::fmt("character voice module: line fields at %#llx", (unsigned long long)l));
            const uint64_t q = be ? uint64_t(u(l + 8)) << 32 | u(l + 0xc) : rd64(d, l + 0x10);
            ls.push_back({nm, q, u(l + ls_size - 8), sub(d, l + ls_size - 4, l + ls_size)});
        }
        if (be && b.count) at = b.lines + b.count * ls_size;
        c.lines.push_back(std::move(ls));
    }
    c.str_begin = at;
    c.str_end = I.reloc;
    if (be)
        for (const auto &ls : c.lines)
            for (const auto &l : ls)
                if (l.name < c.str_begin || l.name >= c.str_end) throw Stop("character voice module: a line name outside the names");
    return c;
}
}  // namespace

std::vector<std::string> char_vox_lines(const Bytes &d) {
    const CharVox c = parse_char_vox(d);
    std::vector<std::string> r;
    for (const auto &ls : c.lines)
        for (const auto &l : ls) r.push_back(cstr(d, l.name));
    return r;
}

Bytes char_vox_ps4(const Bytes &a) {
    if (a.empty() || a[0] != 'D') throw Stop("not a PS3 module");
    const CharVox c = parse_char_vox(a);
    Bytes o(0x18, 0);
    std::set<uint64_t> ptrs;
    auto w32 = [&](uint64_t at, uint32_t v) { wr32le(&o[size_t(at)], v); };
    auto w64 = [&](uint64_t at, uint64_t v) { wr64le(&o[size_t(at)], v); };
    auto wp = [&](uint64_t at, uint64_t v) { w64(at, v), ptrs.insert(at); };
    auto grow = [&](uint64_t n) { o.resize(o.size() + size_t(n), 0); };
    auto obj = [&](uint32_t type, size_t al, uint64_t size) {   // an object with its type word right before it
        while ((o.size() + 4) % al) o.push_back(0);
        grow(4);
        w32(o.size() - 4, type);
        const uint64_t at = o.size();
        grow(size);
        return at;
    };
    auto swx = [&](uint64_t at, const Bytes &b) { const Bytes s = sw16x(b); std::copy(s.begin(), s.end(), o.begin() + std::ptrdiff_t(at)); };
    w32(0, 0x44433030);
    w32(4, rd32(a, 4, true));
    w32(0x10, c.sw10);
    w32(0x14, 1);
    grow(16);
    w32(0x18, c.sid);
    w32(0x1c, CHAR_VOX);
    const uint64_t t = obj(CHAR_VOX, 16, 0x10);
    wp(0x20, t);
    w32(t, c.w0);
    w32(t + 4, c.n);
    const uint64_t m = obj(c.map_type, 8, 0x18);
    wp(t + 8, m);
    const uint64_t cnt = c.keys.size();
    w32(m, uint32_t(cnt));
    const uint64_t kp = o.size();
    grow(4 * cnt);
    for (uint64_t i = 0; i < cnt; i++) w32(kp + 4 * i, c.keys[i]);
    wp(m + 8, kp);
    while (o.size() % 8) o.push_back(0);
    const uint64_t vp = o.size();
    grow(8 * cnt);
    wp(m + 0x10, vp);
    std::vector<uint64_t> bat;
    for (uint64_t i = 0; i < cnt; i++) {
        if (c.slot_blk[i] < 0) continue;
        const CharVox::Blk &b = c.blks[size_t(c.slot_blk[i])];
        const uint64_t at = obj(c.blk_type, 8, 0x18);
        wp(vp + 8 * i, at);
        w32(at, rd32(b.w, 0, true));
        w32(at + 4, rd32(b.w, 4, true));
        swx(at + 8, b.f);
        w32(at + 0xc, b.count);
        bat.push_back(at);
    }
    // the lines, block by block, then the names as the PS3 module has them
    std::vector<std::pair<uint64_t, uint64_t>> name_slots;   // PS4 slot, PS3 name offset
    for (size_t bi = 0; bi < c.blks.size(); bi++) {
        if (!c.blks[bi].count) continue;
        while (o.size() % 8) o.push_back(0);
        const uint64_t la = o.size();
        grow(0x20 * c.lines[bi].size());
        wp(bat[bi] + 0x10, la);
        for (size_t k = 0; k < c.lines[bi].size(); k++) {
            const uint64_t l = la + 0x20 * k;
            name_slots.push_back({l, c.lines[bi][k].name});
            const CharVox::Line &x = c.lines[bi][k];
            w64(l + 0x10, x.q);
            w32(l + 0x18, x.w);
            swx(l + 0x1c, x.f);
        }
    }
    const uint64_t s4 = o.size();
    // the names without the PS3 padding after the last one (the PS4 module pads to its own 8-byte end)
    Bytes names = sub(a, c.str_begin, c.str_end);
    while (names.size() > 1 && !names[names.size() - 1] && !names[names.size() - 2]) names.pop_back();
    o.insert(o.end(), names.begin(), names.end());
    for (const auto &[slot, n3] : name_slots) wp(slot, s4 + (n3 - c.str_begin));
    while (o.size() % 8) o.push_back(0);
    const uint64_t reloc = o.size();
    w64(8, reloc);
    const uint64_t nbytes = (reloc + 63) / 64;
    Bytes bm(size_t(nbytes), 0);
    for (uint64_t q : ptrs) bm.at(size_t(q / 64)) |= uint8_t(1 << (q / 8 % 8));
    for (int k = 0; k < 4; k++) o.push_back(uint8_t(nbytes >> (8 * k)));
    o.insert(o.end(), bm.begin(), bm.end());
    return o;
}

CharVoxSet char_vox_modules(const std::string &ps4, const std::string &ps3_update, const std::string &speech_english) {
    const std::string ret = ps4 + "/u3data/build/main/dc1/ps4/";
    std::set<std::string> in_ps4;
    {
        Psarc e4(upath(ps4 + "/u3data/build/main/sound1/streams/speech/english_ps4.psarc"));
        for (const std::string &n : e4.names) in_ps4.insert(base_noext(n));
    }
    CharVoxSet r;
    std::set<std::string> seen;
    for (const char *arc : {"dlc-patch18.psarc", "dlc-patch13.psarc"}) {   // the newest copy of a module first
        Psarc p(upath(ps3_update + "/" + arc));
        for (size_t i = 0; i < p.names.size(); i++) {
            const std::string &n = p.names[i];
            if (!r.ps3_modules && n.size() >= 15 && n.compare(n.size() - 15, 15, "dc1/modules.bin") == 0) r.ps3_modules = p.read(i + 1);
            const size_t k = n.find("bin/dc1/");
            if (k == std::string::npos || n.size() < 4 || n.compare(n.size() - 4, 4, ".bin")) continue;
            const std::string rel = n.substr(k + 8, n.size() - k - 12);   // vox-mp/characters/eddie-event
            if ((rel.rfind("vox-mp/characters/", 0) && rel.rfind("vox/characters/", 0)) || !seen.insert(rel).second) continue;
            const Bytes a = p.read(i + 1);
            std::vector<std::string> lines3, lines4;
            try {
                lines3 = char_vox_lines(a);
            } catch (const Stop &e) {
                std::printf("%s (%s): kept as the PS4 copy has it (%s)\n", rel.c_str(), arc, e.what());
                continue;
            }
            const fs::path p4 = upath(ret + rel + ".bin");
            if (fs::exists(p4)) {
                try {
                    lines4 = char_vox_lines(read_file(p4));
                } catch (const Stop &e) {
                    std::printf("%s (%s): kept as the PS4 copy has it (PS4 module: %s)\n", rel.c_str(), arc, e.what());
                    continue;
                }
            }
            const std::set<std::string> have(lines4.begin(), lines4.end());
            size_t extra = 0;
            for (const std::string &l : lines3) extra += !have.count(l);
            if (fs::exists(p4) && !extra) continue;   // PS4 has every line of it: the PS4 module stays
            std::string missing;
            for (const std::string &l : lines3)
                if (!in_ps4.count(l) && !fs::exists(upath(speech_english + l + ".xvag"))) missing += (missing.empty() ? "" : ", ") + l;
            if (!missing.empty()) throw Stop(rel + ": lines without a speech stream (the copy-ps3-speech list lacks them): " + missing);
            Bytes out = char_vox_ps4(a);
            std::printf("%s: from %s, %zu lines (%zu the PS4 copy %s), %zu bytes\n", rel.c_str(), arc, lines3.size(), extra,
                        fs::exists(p4) ? "lacks" : "has no such module", out.size());
            r.modules.push_back({rel, std::move(out)});
        }
    }
    if (!r.ps3_modules) throw Stop("PS3 modules.bin not found in the 1.19 update");
    return r;
}

Bytes modules_with_char_vox(const Bytes &mod4, const CharVoxSet &set) {
    constexpr uint32_t MODULE_LIST = 0x61183179, ARR_T = 0x88e3fe54;
    const Dc m(mod4, "modules.bin"), m3(*set.ps3_modules, "PS3 modules.bin");
    if (m.syms.size() != 1 || m.syms[0].type != MODULE_LIST) throw Stop("modules.bin: not one module list");
    const uint64_t lo = m.syms[0].off, arr = m.ptr(lo + 8);
    const uint32_t n = m.u32(lo);
    std::vector<std::string> names;
    for (uint32_t i = 0; i < n; i++) names.push_back(m.str_or_empty(m.ptr(arr + 0x28ull * i)));
    // a PS3 entry (0x14 bytes: name, id, size, two lists of ids, each an object {count, pointer})
    auto ps3_entry = [&](const std::string &name) {
        for (const Sym &s : m3.syms) {
            if (s.type != MODULE_LIST) continue;
            const uint64_t a3 = m3.ptr(s.off + 4);
            for (uint32_t i = 0; i < m3.u32(s.off); i++)
                if (m3.str_or_empty(m3.ptr(a3 + 0x14ull * i)) == name) return a3 + 0x14ull * i;
        }
        throw Stop("PS3 modules.bin has no entry " + name);
    };
    DcEdit e(mod4, "modules.bin");
    // the size word (u64 at +0x10) of every module this step writes; the new ones also get an entry
    std::map<std::string, uint64_t> size_of;
    for (const auto &[name, data] : set.modules) size_of[name] = data.size();
    auto set_size = [&](uint64_t entry, const std::string &name) {
        const auto it = size_of.find(name);
        if (it == size_of.end()) return;
        e.put32(entry + 0x10, uint32_t(it->second));
        e.put32(entry + 0x14, uint32_t(it->second >> 32));
    };
    std::vector<std::pair<size_t, std::string>> add;   // (insert before this index, name)
    for (const auto &mod : set.modules) {
        const std::string &name = mod.first;
        if (std::find(names.begin(), names.end(), name) != names.end()) continue;
        // the place PS3 gives it: among the modules of its folder, in name order
        const std::string dir = name.substr(0, name.rfind('/') + 1);
        size_t at = names.size(), last = names.size();
        for (size_t i = 0; i < names.size(); i++) {
            if (names[i].rfind(dir, 0) || names[i].find('/', dir.size()) != std::string::npos) continue;
            last = i;
            if (at == names.size() && names[i] > name) at = i;
        }
        if (last == names.size()) throw Stop("modules.bin: no module in " + dir);
        add.push_back({at == names.size() ? last + 1 : at, name});
    }
    if (add.empty()) {
        for (uint32_t i = 0; i < n; i++) set_size(arr + 0x28ull * i, names[i]);
        return e.build();
    }
    std::stable_sort(add.begin(), add.end());
    const uint64_t na = e.alloc(0x28 * (names.size() + add.size()), 16);
    size_t ai = 0, out = 0;
    auto id_list = [&](uint64_t obj3) {   // a PS3 {count, pointer to ids} object as a new PS4 one
        const uint32_t cnt = m3.u32(obj3);
        const uint64_t ids3 = cnt ? m3.ptr(obj3 + 4) : 0;
        const uint64_t o = e.alloc(0x18, 16);   // the type word, then the 16-byte object at +8
        e.raw32(o + 4, ARR_T);
        e.raw32(o + 8, cnt);
        if (cnt) {
            const uint64_t ids = e.alloc(4 * size_t(cnt), 4);
            for (uint32_t k = 0; k < cnt; k++) e.raw32(ids + 4 * k, m3.u32(ids3 + 4 * k));
            e.putptr(o + 0x10, ids);
        }
        return o + 8;
    };
    for (size_t i = 0; i <= names.size(); i++) {
        for (; ai < add.size() && add[ai].first == i; ai++, out++) {
            const std::string &name = add[ai].second;
            const uint64_t e3 = ps3_entry(name), dst = na + 0x28 * out;
            e.putptr(dst, e.add_string(name));
            e.raw32(dst + 8, m3.u32(e3 + 4));
            set_size(dst, name);
            e.putptr(dst + 0x18, id_list(m3.ptr(e3 + 0xc)));
            e.putptr(dst + 0x20, id_list(m3.ptr(e3 + 0x10)));
        }
        if (i < names.size()) {
            e.copy_words(arr + 0x28 * i, na + 0x28 * out, 0x28);
            set_size(na + 0x28 * out++, names[i]);
        }
    }
    e.put32(lo, uint32_t(names.size() + add.size()));
    e.putptr(lo + 8, na);
    return e.build();
}

}  // namespace u3
