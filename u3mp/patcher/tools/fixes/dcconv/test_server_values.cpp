// dcconv/test_server_values.cpp: unit test of the server-values rule (server_values.hpp) on small made-up modules: a
// PS3 base, a server's copy of it with changed values, and a PS4 module made from the base. Exit 0 when every check
// passes. Built and run by tools/build_importers_linux.sh (the Linux and macOS importer CI jobs).
#include "server_values.hpp"

#include <cstdio>
#include <cstring>

using namespace u3;

namespace {

int failed = 0;
void check(bool ok, const char *what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) failed++;
}

// a module: data words after the symbol table, pointer slots, symbols; ps 4 = PS3 (big endian), 8 = PS4
struct Build {
    int ps;
    struct S {
        uint32_t sid, type;
        uint64_t at;   // offset in data
    };
    std::vector<S> syms;
    Bytes data;
    std::vector<uint64_t> slots;   // offsets in data of pointer words
    void u32(uint32_t v) {
        for (int k = 0; k < 4; k++) data.push_back(uint8_t(ps == 4 ? v >> (24 - 8 * k) : v >> (8 * k)));
    }
    void u16(uint16_t v) {
        for (int k = 0; k < 2; k++) data.push_back(uint8_t(ps == 4 ? v >> (8 - 8 * k) : v >> (8 * k)));
    }
    void ptr(uint64_t data_target) {   // a pointer to an offset in data (made absolute in bytes())
        slots.push_back(data.size());
        for (int k = 0; k < ps; k++) data.push_back(uint8_t(data_target >> (8 * k)));   // fixed up below
    }
    uint64_t here() const { return data.size(); }
    Bytes bytes() const {
        const uint64_t table = 0x18 + uint64_t(syms.size()) * (ps == 4 ? 12 : 16), start = (table + 7) / 8 * 8;
        const uint64_t reloc = start + (data.size() + 7) / 8 * 8;
        Bytes d(size_t(reloc), 0);
        std::memcpy(d.data(), ps == 4 ? "DC00" : "00CD", 4);
        auto put = [&](uint64_t o, uint64_t v, int n) {
            for (int k = 0; k < n; k++) d[size_t(o + uint64_t(k))] = uint8_t(ps == 4 ? v >> (8 * (n - 1 - k)) : v >> (8 * k));
        };
        put(8, reloc, ps == 4 ? 4 : 8);
        put(0x14, syms.size(), 4);
        for (size_t i = 0; i < syms.size(); i++) {
            const uint64_t o = 0x18 + i * (ps == 4 ? 12 : 16);
            put(o, syms[i].sid, 4), put(o + 4, syms[i].type, 4), put(o + 8, start + syms[i].at, ps == 4 ? 4 : 8);
        }
        std::copy(data.begin(), data.end(), d.begin() + std::ptrdiff_t(start));
        std::vector<uint8_t> bm(size_t((reloc / uint64_t(ps) + 7) / 8), 0);
        for (uint64_t s : slots) {
            uint64_t t = 0;
            for (int k = 0; k < ps; k++) t |= uint64_t(data[size_t(s + uint64_t(k))]) << (8 * k);
            put(start + s, start + t, ps);
            const uint64_t w = (start + s) / uint64_t(ps);
            bm[size_t(w / 8)] |= uint8_t(1 << (ps == 4 ? 7 - w % 8 : w % 8));
        }
        Bytes n(4);
        for (int k = 0; k < 4; k++) n[size_t(k)] = uint8_t(ps == 4 ? bm.size() >> (24 - 8 * k) : bm.size() >> (8 * k));
        d.insert(d.end(), n.begin(), n.end());
        d.insert(d.end(), bm.begin(), bm.end());
        return d;
    }
};

// symbols: A a scalar {value, header of the next object}; B {count, pointer} -> {u32, u16, u16}; C {0, 0, 0, 0, 1}, its
// changed word a zero among zeros; D a value the PS4 game changed
enum : uint32_t { A = 0xa0000001, B = 0xb0000002, C = 0xc0000003, D = 0xd0000004, T = 0x11110000, HDR3 = 0x22220000, HDR4 = 0x33330000 };

Bytes ps3(bool server) {
    Build m{4, {}, {}, {}};
    m.syms.push_back({A, T, m.here()});
    m.u32(server ? 15 : 1), m.u32(HDR3);
    m.syms.push_back({B, T, m.here()});
    m.u32(2);
    const uint64_t at = m.here() + 4;
    m.ptr(at);
    m.u32(server ? 9 : 7), m.u16(3), m.u16(server ? 5 : 4);
    m.syms.push_back({C, T, m.here()});
    m.u32(0), m.u32(0), m.u32(server ? 5 : 0), m.u32(0), m.u32(1);
    m.syms.push_back({D, T, m.here()});
    m.u32(server ? 30 : 20), m.u32(0x44);
    return m.bytes();
}

Bytes ps4() {
    Build m{8, {}, {}, {}};
    m.syms.push_back({A, T, m.here()});
    m.u32(1), m.u32(0), m.u32(0), m.u32(HDR4);   // the next object's header [0][type], another type id
    m.syms.push_back({B, T, m.here()});
    m.u32(2), m.u32(0);
    const uint64_t at = m.here() + 8;
    m.ptr(at);
    m.u32(7), m.u16(3), m.u16(4);
    m.u32(0);
    m.syms.push_back({C, T, m.here()});
    m.u32(0), m.u32(0), m.u32(0), m.u32(0), m.u32(0), m.u32(1);
    m.syms.push_back({D, T, m.here()});
    m.u32(25), m.u32(0x44);   // the PS4 game's own value
    return m.bytes();
}

uint32_t le32(const Bytes &b, uint64_t o) { return rd32le(&b[size_t(o)]); }

}  // namespace

int main() {
    const Dc base(ps3(false), "base"), server(ps3(true), "server");
    const ServerChanges c = server_changes(base, server);
    check(c.changed == std::vector<uint32_t>{A, B, C, D}, "four symbols changed");
    check(c.reshaped.empty(), "nothing reshaped");
    check(server_changes(base, base).bytes.empty(), "the base against itself: no change");

    Bytes pc = ps4();
    const Bytes before = pc;
    const CarryReport r = carry_server_values(pc, base, c);
    const Dc out(pc, "pc");
    const uint64_t a = out.bysid.at(A).second, b = out.bysid.at(B).second, d = out.bysid.at(D).second;
    check(le32(pc, a) == 15, "a scalar: the server's value, 32 bits little endian");
    check(le32(pc, a + 12) == HDR4, "the PS4 header after it kept");
    const uint64_t arr = out.ptr(b + 8);
    check(le32(pc, arr) == 9 && rd32le(&pc[size_t(arr + 4)]) == (3u | 5u << 16), "through a pointer: a 32-bit and a 16-bit value");
    check(le32(pc, d) == 25, "a value the PS4 game changed: left as it is");
    check(r.carried == std::vector<uint32_t>{A, B}, "carried: the scalar and the table");
    check(r.skipped == std::vector<uint32_t>{C, D}, "skipped: the zero among zeros and the PS4 value");
    check(r.why.count(C) && r.why.at(C).rfind("ambiguous", 0) == 0, "the zero among zeros is ambiguous");
    size_t diff = 0;
    for (size_t i = 0; i < pc.size(); i++) diff += pc[i] != before[i];
    check(diff == 3, "three bytes written, nothing else");

    // the PC file already as the server has it: nothing written
    Bytes again = pc;
    const CarryReport r2 = carry_server_values(again, base, c);
    check(again == pc && r2.words == 0, "a second run writes nothing");
    std::printf("%s\n", failed ? "server values: FAILED" : "server values: all checks passed");
    return failed ? 1 : 0;
}
