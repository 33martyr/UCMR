// glue_test - runs the hook path of an injected EBOOT on a small 64-bit PowerPC interpreter (host test, not shipped):
//   glue_test <patched EBOOT.BIN> <ps3net layer (.bin/.elf)> [u2|u3]
// It plays the game and the system around our code, exactly at the ABI edges:
//   - "game" calls: r2 = a game TOC, r13 = a thread pointer, r14..r31 / cr2..cr4 = marker values, r3..r10 = 64-bit
//     values with upper halves set, LR = a return marker, a caller frame filled with a pattern; pc = the patched stub
//   - every import slot of the game points at a descriptor {code, toc}; reaching that code is an "import call": the
//     test checks r2 = the import's TOC, the stack alignment and the exact r3..r10, then returns a chosen r3 and
//     clobbers everything a callee may clobber (r0, r2, r4..r12, ctr, cr0/1/5/6/7, CA)
//   - `sc`: TTY writes (403) are collected, time calls answered; clobbers r0, r4..r12, LR, ctr, cr0/1/5/6/7
// After each call it checks r1, r2 (and the TOC slot at 40(r1)), r13, r14..r31, cr2..cr4, the caller's frame above
// its parameter save area, and the result register. Any effective address above 4 GiB, any access outside mapped
// memory and any instruction it does not know stop the test.
#include <array>
#include <cstdio>
#include <cstring>
#include <functional>
#include <fstream>
#include <iterator>
#include <map>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

#include "ps3elf.h"

using namespace ps3pkg;
typedef unsigned __int128 u128;

namespace {

[[noreturn]] void fail(const std::string &m) { throw std::runtime_error(m); }
std::string hx(uint64_t v) {
    char b[24];
    std::snprintf(b, sizeof b, "0x%llx", (unsigned long long)v);
    return b;
}

// ------------------------------------------------------------------------------------------ memory
struct Mem {
    std::unordered_map<uint32_t, std::vector<uint8_t>> pages;   // 4 KiB pages
    void map(uint64_t a, uint64_t n) {
        for (uint64_t p = a >> 12; p <= (a + n - 1) >> 12; ++p)
            if (!pages.count((uint32_t)p)) pages[(uint32_t)p].assign(4096, 0);
    }
    uint8_t *at(uint64_t ea) {
        if (ea >> 32) fail("effective address above 4 GiB: " + hx(ea));
        auto it = pages.find((uint32_t)(ea >> 12));
        if (it == pages.end()) fail("access to unmapped memory " + hx(ea));
        return &it->second[ea & 4095];
    }
    uint64_t rd(uint64_t ea, int n) {
        uint64_t v = 0;
        for (int i = 0; i < n; ++i) v = v << 8 | *at(ea + i);
        return v;
    }
    void wr(uint64_t ea, int n, uint64_t v) {
        for (int i = n - 1; i >= 0; --i, v >>= 8) *at(ea + i) = (uint8_t)v;
    }
};

// ------------------------------------------------------------------------------------------ CPU
struct Cpu {
    uint64_t r[32] = {}, lr = 0, ctr = 0, pc = 0;
    uint32_t cr = 0;
    bool ca = false, resv = false;
    uint64_t resv_addr = 0;
};

uint64_t mask64(unsigned b, unsigned e) {   // IBM bit numbers, bit 0 = most significant
    const uint64_t x = ~0ull >> b, y = ~0ull << (63 - e);
    return b <= e ? (x & y) : (x | y);
}
uint64_t rotl64(uint64_t v, unsigned n) { return n ? (v << n | v >> (64 - n)) : v; }
uint64_t rotl32(uint64_t v, unsigned n) {
    const uint64_t w = (uint32_t)v;
    return rotl64(w << 32 | w, n);
}
int64_t sx16(uint32_t v) { return (int16_t)(uint16_t)v; }

struct Sim {
    Mem m;
    Cpu c;
    std::string tty;
    uint64_t steps = 0;

    void set_cr(int field, uint32_t v4) { c.cr = (c.cr & ~(0xFu << (28 - 4 * field))) | (v4 << (28 - 4 * field)); }
    void cmp_signed(int f, int64_t a, int64_t b) { set_cr(f, a < b ? 8 : a > b ? 4 : 2); }
    void cmp_unsigned(int f, uint64_t a, uint64_t b) { set_cr(f, a < b ? 8 : a > b ? 4 : 2); }
    void rc0(uint64_t v) { cmp_signed(0, (int64_t)v, 0); }
    bool crbit(unsigned b) { return (c.cr >> (31 - b)) & 1; }
    void set_crbit(unsigned b, bool v) { c.cr = (c.cr & ~(1u << (31 - b))) | ((uint32_t)v << (31 - b)); }

    bool branch_ok(uint32_t bo, uint32_t bi) {
        if (!(bo & 4)) {
            --c.ctr;
            const bool z = c.ctr == 0;
            if (((bo >> 1) & 1) != z) return false;
        }
        if (!(bo & 16) && crbit(bi) != (bool)((bo >> 3) & 1)) return false;
        return true;
    }

    void step(const std::function<void()> &on_sc) {
        const uint32_t w = (uint32_t)m.rd(c.pc, 4);
        const uint64_t pc = c.pc;
        uint64_t next = pc + 4;
        const unsigned op = w >> 26, rt = (w >> 21) & 31, ra = (w >> 16) & 31, rb = (w >> 11) & 31;
        const bool rc = w & 1;
        uint64_t *R = c.r;
        auto ra0 = [&]() -> uint64_t { return ra ? R[ra] : 0; };
        auto unknown = [&]() { fail("unknown instruction " + hx(w) + " at " + hx(pc)); };
        switch (op) {
        case 2:
        case 3: fail("trap at " + hx(pc));
        case 7: R[rt] = (uint64_t)((int64_t)R[ra] * sx16(w)); break;
        case 8: {
            const u128 s = (u128)(~R[ra]) + (uint64_t)sx16(w) + 1;
            R[rt] = (uint64_t)s;
            c.ca = (s >> 64) != 0;
            break;
        }
        case 10: {
            const bool l = (w >> 21) & 1;
            cmp_unsigned(rt >> 2, l ? R[ra] : (uint32_t)R[ra], w & 0xffff);
            break;
        }
        case 11: {
            const bool l = (w >> 21) & 1;
            cmp_signed(rt >> 2, l ? (int64_t)R[ra] : (int64_t)(int32_t)R[ra], sx16(w));
            break;
        }
        case 12:
        case 13: {
            const u128 s = (u128)R[ra] + (uint64_t)sx16(w);
            R[rt] = (uint64_t)s;
            c.ca = (s >> 64) != 0;
            if (op == 13) rc0(R[rt]);
            break;
        }
        case 14: R[rt] = ra0() + (uint64_t)sx16(w); break;
        case 15: R[rt] = ra0() + ((uint64_t)sx16(w) << 16); break;
        case 16: {
            const uint64_t bd = (uint64_t)(int64_t)(int16_t)(w & 0xfffc);
            if (w & 1) c.lr = pc + 4;
            if (branch_ok(rt, ra)) next = ((w >> 1) & 1) ? bd : pc + bd;
            break;
        }
        case 17: on_sc(); break;
        case 18: {
            int32_t li = (int32_t)(w & 0x03fffffc);
            if (li & 0x02000000) li -= 0x04000000;
            if (w & 1) c.lr = pc + 4;
            next = ((w >> 1) & 1) ? (uint64_t)(int64_t)li : pc + (int64_t)li;
            break;
        }
        case 19: {
            const unsigned xo = (w >> 1) & 0x3ff;
            if (xo == 16 || xo == 528) {   // bclr / bcctr
                const uint64_t target = (xo == 16 ? c.lr : c.ctr) & ~3ull;
                if (xo == 528 && !(rt & 4)) unknown();
                if (branch_ok(rt, ra)) {
                    if (w & 1) c.lr = pc + 4;
                    next = target;
                }
            } else if (xo == 150) {        // isync
            } else if (xo == 0) {          // mcrf
                set_cr(rt >> 2, (c.cr >> (28 - 4 * (ra >> 2))) & 0xf);
            } else {
                const bool a = crbit(ra), b = crbit(rb);
                bool v = false;
                switch (xo) {
                case 257: v = a && b; break;
                case 129: v = a && !b; break;
                case 289: v = a == b; break;
                case 225: v = !(a && b); break;
                case 33: v = !(a || b); break;
                case 449: v = a || b; break;
                case 417: v = a || !b; break;
                case 193: v = a != b; break;
                default: unknown();
                }
                set_crbit(rt, v);
            }
            break;
        }
        case 20:
        case 21:
        case 23: {
            const unsigned sh = op == 23 ? (unsigned)(R[rb] & 31) : rb, mb = (w >> 6) & 31, me = (w >> 1) & 31;
            const uint64_t msk = mask64(mb + 32, me + 32), rot = rotl32(R[rt], sh);
            R[ra] = op == 20 ? ((rot & msk) | (R[ra] & ~msk)) : (rot & msk);
            if (rc) rc0(R[ra]);
            break;
        }
        case 24: R[ra] = R[rt] | (w & 0xffff); break;
        case 25: R[ra] = R[rt] | ((uint64_t)(w & 0xffff) << 16); break;
        case 26: R[ra] = R[rt] ^ (w & 0xffff); break;
        case 27: R[ra] = R[rt] ^ ((uint64_t)(w & 0xffff) << 16); break;
        case 28: R[ra] = R[rt] & (w & 0xffff); rc0(R[ra]); break;
        case 29: R[ra] = R[rt] & ((uint64_t)(w & 0xffff) << 16); rc0(R[ra]); break;
        case 30: {
            const unsigned sh = ((w >> 11) & 31) | ((w >> 1) & 1) << 5, mbe = ((w >> 6) & 31) | ((w >> 5) & 1) << 5;
            const unsigned k = (w >> 2) & 7;
            if (k == 0) R[ra] = rotl64(R[rt], sh) & mask64(mbe, 63);
            else if (k == 1) R[ra] = rotl64(R[rt], sh) & mask64(0, mbe);
            else if (k == 2) R[ra] = rotl64(R[rt], sh) & mask64(mbe, 63 - sh);
            else if (k == 3) {
                const uint64_t msk = mask64(mbe, 63 - sh);
                R[ra] = (rotl64(R[rt], sh) & msk) | (R[ra] & ~msk);
            } else if (((w >> 1) & 15) == 8) R[ra] = rotl64(R[rt], (unsigned)(R[rb] & 63)) & mask64(mbe, 63);
            else if (((w >> 1) & 15) == 9) R[ra] = rotl64(R[rt], (unsigned)(R[rb] & 63)) & mask64(0, mbe);
            else unknown();
            if (rc) rc0(R[ra]);
            break;
        }
        case 31: x31(w, rt, ra, rb, rc, ra0());
            break;
        case 32: R[rt] = m.rd(ra0() + sx16(w), 4); break;
        case 33: R[ra] += sx16(w); R[rt] = m.rd(R[ra], 4); break;
        case 34: R[rt] = m.rd(ra0() + sx16(w), 1); break;
        case 35: R[ra] += sx16(w); R[rt] = m.rd(R[ra], 1); break;
        case 36: m.wr(ra0() + sx16(w), 4, R[rt]); break;
        case 37: m.wr(R[ra] + sx16(w), 4, R[rt]); R[ra] += sx16(w); break;
        case 38: m.wr(ra0() + sx16(w), 1, R[rt]); break;
        case 39: m.wr(R[ra] + sx16(w), 1, R[rt]); R[ra] += sx16(w); break;
        case 40: R[rt] = m.rd(ra0() + sx16(w), 2); break;
        case 41: R[ra] += sx16(w); R[rt] = m.rd(R[ra], 2); break;
        case 42: R[rt] = (uint64_t)(int64_t)(int16_t)m.rd(ra0() + sx16(w), 2); break;
        case 44: m.wr(ra0() + sx16(w), 2, R[rt]); break;
        case 45: m.wr(R[ra] + sx16(w), 2, R[rt]); R[ra] += sx16(w); break;
        case 58: {
            const int64_t ds = (int16_t)(uint16_t)(w & 0xfffc);
            const unsigned k = w & 3;
            if (k == 0) R[rt] = m.rd(ra0() + ds, 8);
            else if (k == 1) { R[ra] += ds; R[rt] = m.rd(R[ra], 8); }
            else if (k == 2) R[rt] = (uint64_t)(int64_t)(int32_t)m.rd(ra0() + ds, 4);
            else unknown();
            break;
        }
        case 62: {
            const int64_t ds = (int16_t)(uint16_t)(w & 0xfffc);
            const unsigned k = w & 3;
            if (k == 0) m.wr(ra0() + ds, 8, R[rt]);
            else if (k == 1) { m.wr(R[ra] + ds, 8, R[rt]); R[ra] += ds; }
            else unknown();
            break;
        }
        default: unknown();
        }
        c.pc = next;
        ++steps;
    }

    void x31(uint32_t w, unsigned rt, unsigned ra, unsigned rb, bool rc, uint64_t ra0) {
        uint64_t *R = c.r;
        const unsigned xo = (w >> 1) & 0x3ff, xo9 = (w >> 1) & 0x1ff;
        auto unknown = [&]() { fail("unknown instruction " + hx(w) + " at " + hx(c.pc)); };
        auto addc = [&](uint64_t a, uint64_t b, uint64_t cin) {
            const u128 s = (u128)a + b + cin;
            c.ca = (s >> 64) != 0;
            return (uint64_t)s;
        };
        uint64_t res = 0;
        bool arith = true;
        switch (xo9) {   // XO-form arithmetic (OE ignored; the code never sets it)
        case 266: res = R[ra] + R[rb]; break;
        case 40: res = R[rb] - R[ra]; break;
        case 104: res = 0 - R[ra]; break;
        case 10: res = addc(R[ra], R[rb], 0); break;
        case 8: res = addc(~R[ra], R[rb], 1); break;
        case 138: res = addc(R[ra], R[rb], c.ca); break;
        case 136: res = addc(~R[ra], R[rb], c.ca); break;
        case 202: res = addc(R[ra], 0, c.ca); break;
        case 200: res = addc(~R[ra], 0, c.ca); break;
        case 234: res = addc(R[ra], ~0ull, c.ca); break;
        case 232: res = addc(~R[ra], ~0ull, c.ca); break;
        case 235: res = (uint64_t)((int64_t)(int32_t)R[ra] * (int64_t)(int32_t)R[rb]); break;
        case 233: res = R[ra] * R[rb]; break;
        case 75: res = (uint64_t)(((int64_t)(int32_t)R[ra] * (int64_t)(int32_t)R[rb]) >> 32) & 0xffffffff; break;
        case 11: res = (((uint64_t)(uint32_t)R[ra] * (uint32_t)R[rb]) >> 32); break;
        case 73: res = (uint64_t)(((__int128)(int64_t)R[ra] * (int64_t)R[rb]) >> 64); break;
        case 9: res = (uint64_t)(((u128)R[ra] * R[rb]) >> 64); break;
        case 491: if ((int32_t)R[rb] == 0) fail("divw by 0"); res = (uint32_t)((int32_t)R[ra] / (int32_t)R[rb]); break;
        case 459: if ((uint32_t)R[rb] == 0) fail("divwu by 0"); res = (uint32_t)R[ra] / (uint32_t)R[rb]; break;
        case 489: if (!R[rb]) fail("divd by 0"); res = (uint64_t)((int64_t)R[ra] / (int64_t)R[rb]); break;
        case 457: if (!R[rb]) fail("divdu by 0"); res = R[ra] / R[rb]; break;
        default: arith = false;
        }
        if (arith) {
            if (w & 0x400) unknown();   // OE
            R[rt] = res;
            if (rc) rc0(res);
            return;
        }
        if (((w >> 2) & 0x1ff) == 413) {   // sradi
            const unsigned sh = rb | ((w >> 1) & 1) << 5;
            const int64_t v = (int64_t)R[rt];
            R[ra] = (uint64_t)(v >> sh);
            c.ca = v < 0 && sh && (R[rt] << (64 - sh)) != 0;
            if (rc) rc0(R[ra]);
            return;
        }
        bool logical = true;
        uint64_t s = R[rt], b = R[rb];
        switch (xo) {
        case 28: res = s & b; break;
        case 60: res = s & ~b; break;
        case 444: res = s | b; break;
        case 412: res = s | ~b; break;
        case 316: res = s ^ b; break;
        case 476: res = ~(s & b); break;
        case 124: res = ~(s | b); break;
        case 284: res = ~(s ^ b); break;
        case 954: res = (uint64_t)(int64_t)(int8_t)s; break;
        case 922: res = (uint64_t)(int64_t)(int16_t)s; break;
        case 986: res = (uint64_t)(int64_t)(int32_t)s; break;
        case 26: res = (uint32_t)s ? (uint64_t)__builtin_clz((uint32_t)s) : 32; break;
        case 58: res = s ? (uint64_t)__builtin_clzll(s) : 64; break;
        case 24: res = (b & 32) ? 0 : (uint32_t)((uint32_t)s << (b & 31)); break;
        case 536: res = (b & 32) ? 0 : ((uint32_t)s >> (b & 31)); break;
        case 27: res = (b & 64) ? 0 : s << (b & 63); break;
        case 539: res = (b & 64) ? 0 : s >> (b & 63); break;
        case 792:
        case 824: {   // sraw / srawi
            const unsigned n = xo == 824 ? rb : (unsigned)(b & 63);
            const int32_t v = (int32_t)s;
            const int64_t out = n > 31 ? (v < 0 ? -1 : 0) : (int64_t)(v >> n);
            c.ca = v < 0 && (n > 31 ? true : ((uint32_t)v & ((1u << n) - 1)) != 0);
            res = (uint64_t)out;
            break;
        }
        case 794: {   // srad
            const unsigned n = (unsigned)(b & 127);
            const int64_t v = (int64_t)s;
            res = (uint64_t)(n > 63 ? (v < 0 ? -1 : 0) : v >> n);
            c.ca = v < 0 && (n > 63 ? true : n && (s << (64 - n)) != 0);
            break;
        }
        default: logical = false;
        }
        if (logical) {
            R[ra] = res;
            if (rc) rc0(res);
            return;
        }
        const uint64_t ea = ra0 + R[rb];
        switch (xo) {
        case 0: {   // cmp
            const bool l = (w >> 21) & 1;
            cmp_signed(rt >> 2, l ? (int64_t)R[ra] : (int32_t)R[ra], l ? (int64_t)R[rb] : (int32_t)R[rb]);
            break;
        }
        case 32: {   // cmpl
            const bool l = (w >> 21) & 1;
            cmp_unsigned(rt >> 2, l ? R[ra] : (uint32_t)R[ra], l ? R[rb] : (uint32_t)R[rb]);
            break;
        }
        case 4:
        case 68: fail("trap at " + hx(c.pc));
        case 19: R[rt] = c.cr; break;   // mfcr / mfocrf
        case 144: {                     // mtcrf / mtocrf
            const unsigned fxm = (w >> 12) & 0xff;
            for (int f = 0; f < 8; ++f)
                if (fxm & (0x80 >> f)) set_cr(f, ((uint32_t)R[rt] >> (28 - 4 * f)) & 0xf);
            break;
        }
        case 339:
        case 467: {
            const unsigned spr = ((w >> 16) & 31) | ((w >> 11) & 31) << 5;
            uint64_t *p = spr == 8 ? &c.lr : spr == 9 ? &c.ctr : nullptr;
            if (spr == 1) {   // XER: only CA
                if (xo == 339) R[rt] = (uint64_t)c.ca << 29;
                else c.ca = (R[rt] >> 29) & 1;
                break;
            }
            if (!p) unknown();
            if (xo == 339) R[rt] = *p;
            else *p = R[rt];
            break;
        }
        case 20: R[rt] = m.rd(ea, 4); c.resv = true; c.resv_addr = ea; break;
        case 84: R[rt] = m.rd(ea, 8); c.resv = true; c.resv_addr = ea; break;
        case 150:
        case 214: {
            const bool ok = c.resv && c.resv_addr == ea;
            if (ok) m.wr(ea, xo == 150 ? 4 : 8, R[rt]);
            c.resv = false;
            set_cr(0, ok ? 2 : 0);
            break;
        }
        case 23: R[rt] = m.rd(ea, 4); break;
        case 55: R[ra] = ea; R[rt] = m.rd(ea, 4); break;
        case 87: R[rt] = m.rd(ea, 1); break;
        case 119: R[ra] = ea; R[rt] = m.rd(ea, 1); break;
        case 279: R[rt] = m.rd(ea, 2); break;
        case 343: R[rt] = (uint64_t)(int64_t)(int16_t)m.rd(ea, 2); break;
        case 341: R[rt] = (uint64_t)(int64_t)(int32_t)m.rd(ea, 4); break;
        case 21: R[rt] = m.rd(ea, 8); break;
        case 53: R[ra] = ea; R[rt] = m.rd(ea, 8); break;
        case 151: m.wr(ea, 4, R[rt]); break;
        case 183: m.wr(ea, 4, R[rt]); R[ra] = ea; break;
        case 215: m.wr(ea, 1, R[rt]); break;
        case 247: m.wr(ea, 1, R[rt]); R[ra] = ea; break;
        case 407: m.wr(ea, 2, R[rt]); break;
        case 149: m.wr(ea, 8, R[rt]); break;
        case 181: m.wr(ea, 8, R[rt]); R[ra] = ea; break;
        case 598:   // sync / lwsync
        case 854:   // eieio
        case 86:
        case 278:
        case 246: break;
        default: unknown();
        }
    }
};

// ------------------------------------------------------------------------------------------ the scenario
const uint64_t RET = 0x0fff0000, STACK_TOP = 0xd0100000, STACK_BASE = 0xd0000000, SYS = 0x30000000;
const uint64_t IMPORT_CODE = SYS + 0x10000, IMPORT_DESC = SYS + 0x80000, IMPORT_TOC = SYS + 0xf0000, GAME_TOC = 0x01188000;
const uint64_t TLS = 0x10007030;

struct ImportCall {
    uint32_t nid;
    uint64_t regs[8];
};

int run(const std::string &eboot_path, const std::string &layer_path, bool u2) {
    std::ifstream f(eboot_path, std::ios::binary);
    const Elf e = Elf::parse(Bytes(std::istreambuf_iterator<char>(f), {}), eboot_path);
    std::ifstream lf(layer_path, std::ios::binary);
    const Layer layer = Layer::parse(Bytes(std::istreambuf_iterator<char>(lf), {}), layer_path);
    Sim s;
    for (const Phdr &p : e.ph)
        if (p.type == PT_LOAD && p.memsz) {
            s.m.map(p.vaddr, p.memsz);
            for (uint64_t k = 0; k < p.filesz; ++k) *s.m.at(p.vaddr + k) = e.data[p.offset + k];
        }
    s.m.map(STACK_BASE, STACK_TOP - STACK_BASE);
    s.m.map(SYS, 0x100000);
    // the loader's job: every import slot -> a descriptor {code, toc}
    const std::vector<Import> imports = read_imports(e);
    std::map<uint64_t, uint32_t> code_nid;
    for (size_t i = 0; i < imports.size(); ++i) {
        const uint64_t d = IMPORT_DESC + 8 * i, code = IMPORT_CODE + 16 * i;
        s.m.wr(d, 4, code);
        s.m.wr(d + 4, 4, IMPORT_TOC);
        s.m.wr(imports[i].slot, 4, d);
        code_nid[code] = imports[i].nid;
    }
    // hooked stubs: `b entry` / oris r12,r12,hi / lwz r12,lo(r12) (the injector replaced the first `li r12,0`)
    std::map<uint32_t, uint32_t> slot_stub;
    for (const Phdr &p : e.ph) {
        if (p.type != PT_LOAD || !(p.flags & 1) || p.vaddr >= layer.base) continue;
        for (uint64_t a = p.vaddr; a + 12 <= p.vaddr + p.filesz; a += 4) {
            const uint32_t w0 = (uint32_t)s.m.rd(a, 4), w1 = (uint32_t)s.m.rd(a + 4, 4), w2 = (uint32_t)s.m.rd(a + 8, 4);
            if ((w0 >> 26) == 18 && (w1 & 0xffff0000) == 0x658c0000 && (w2 & 0xffff0000) == 0x818c0000)
                slot_stub[((w1 & 0xffff) << 16) + (uint32_t)(int32_t)(int16_t)(w2 & 0xffff)] = (uint32_t)a;
        }
    }
    std::map<uint32_t, uint32_t> stub_of;
    for (const Import &im : imports)
        if (auto it = slot_stub.find(im.slot); it != slot_stub.end()) stub_of[im.nid] = it->second;
    if (!stub_of.count(0x189a74da) || !stub_of.count(0xa7bff757)) fail("the patched stubs were not found");

    std::vector<ImportCall> calls;
    uint64_t import_result = 0;
    uint64_t clobber = 0xbad0000000000000;
    auto clobber_volatiles = [&](bool lr_too) {
        s.c.r[0] = ++clobber;
        for (int i = 4; i <= 12; ++i) s.c.r[i] = ++clobber;
        s.c.ctr = ++clobber;
        if (lr_too) s.c.lr = ++clobber;
        s.c.cr = (s.c.cr & 0x00fff000) | 0x5a000a5a;   // cr0, cr1, cr5..7 changed; cr2..4 kept
        s.c.ca = !s.c.ca;
    };
    auto on_sc = [&]() {
        const uint64_t n = s.c.r[11];
        uint64_t r3 = 0;
        if (n == 403) {   // sys_tty_write(ch, buf, len, *written)
            for (uint64_t k = 0; k < (uint32_t)s.c.r[5]; ++k) s.tty += (char)*s.m.at(s.c.r[4] + k);
            s.m.wr(s.c.r[6], 4, (uint32_t)s.c.r[5]);
        } else if (n == 145) {
            s.m.wr(s.c.r[3], 8, 1764547200);
            s.m.wr(s.c.r[4], 8, 0);
        } else if (n == 141) {
        } else if (n == 147) {
            r3 = 1000;
        } else {
            r3 = 0x80010003;
        }
        clobber_volatiles(true);
        s.c.r[3] = r3;
    };

    // one call from "game code" into stub `stub` with r3..r10 = args; returns the r3 the game sees
    auto game_call = [&](uint32_t stub, const uint64_t args[8], uint64_t sp) -> uint64_t {
        Cpu before;
        for (int i = 0; i < 32; ++i) before.r[i] = 0x1111000000000000ull | (uint64_t)i << 32 | (uint64_t)i;
        before.r[1] = sp;
        before.r[2] = GAME_TOC;
        before.r[13] = TLS;
        for (int i = 0; i < 8; ++i) before.r[3 + i] = args[i];
        before.cr = 0x24688642;
        before.lr = RET;
        before.pc = stub;
        before.ctr = 0x77;
        s.c = before;
        for (uint64_t k = 0; k < 0x200; ++k) *s.m.at(sp + k) = (uint8_t)(0xa5 ^ k);   // the caller's frame
        s.m.wr(sp, 8, 0);                                                               // back chain: outermost
        const Bytes frame_before = [&] { Bytes b; for (uint64_t k = 0; k < 0x200; ++k) b.push_back(*s.m.at(sp + k)); return b; }();
        while (s.c.pc != RET) {
            if (s.steps > 50000000) fail("runaway");
            if (auto it = code_nid.find(s.c.pc); it != code_nid.end()) {   // an import call
                ImportCall ic;
                ic.nid = it->second;
                for (int i = 0; i < 8; ++i) ic.regs[i] = s.c.r[3 + i];
                calls.push_back(ic);
                if (s.c.r[2] != IMPORT_TOC) fail("import " + hex32(ic.nid) + " called with r2 " + hx(s.c.r[2]));
                if (s.c.r[1] & 15) fail("import " + hex32(ic.nid) + " called with a misaligned stack " + hx(s.c.r[1]));
                if (s.c.r[13] != TLS) fail("r13 changed before an import call");
                uint64_t r3 = 0x80010002;   // "not found" for everything we do not play
                if (ic.nid == 0xa7bff757) {
                    if (s.c.r[3]) s.m.wr(s.c.r[3], 4, 3);
                    r3 = import_result;
                } else if (ic.nid == 0x189a74da) {
                    r3 = 0;
                } else if (ic.nid == 0x8461e528) {
                    r3 = 123456;
                }
                // a callee may write the caller's parameter save area: do it
                for (uint64_t k = 48; k < 112; ++k) *s.m.at(s.c.r[1] + k) = 0xcc;
                clobber_volatiles(false);
                s.c.r[2] = 0x2222222222222222ull;
                s.c.r[3] = r3;
                s.c.pc = s.c.lr;
                continue;
            }
            s.step(on_sc);
        }
        // the game's view after the call
        if (s.c.r[1] != sp) fail("r1 not restored: " + hx(s.c.r[1]));
        if (s.c.r[2] != GAME_TOC) fail("r2 not restored: " + hx(s.c.r[2]));
        if (s.m.rd(sp + 40, 8) != GAME_TOC) fail("the TOC slot 40(r1) does not hold the game's r2: " + hx(s.m.rd(sp + 40, 8)));
        if (s.c.r[13] != TLS) fail("r13 changed");
        for (int i = 14; i < 32; ++i)
            if (s.c.r[i] != before.r[i]) fail("r" + std::to_string(i) + " not preserved: " + hx(s.c.r[i]));
        if ((s.c.cr & 0x00fff000) != (before.cr & 0x00fff000)) fail("cr2..cr4 not preserved");
        for (uint64_t k = 0; k < 0x200; ++k) {
            const bool may = (k >= 8 && k < 24) || (k >= 40 && k < 112);   // CR / LR save, TOC slot, parameter save area
            if (!may && *s.m.at(sp + k) != frame_before[k]) fail("the caller's frame changed at +" + hx(k));
        }
        return s.c.r[3];
    };

    std::printf("glue_test: %s, %zu imports\n", eboot_path.c_str(), imports.size());
    const uint64_t zero[8] = {};
    uint64_t game_args[8];
    for (int i = 0; i < 8; ++i) game_args[i] = 0xdead000000000000ull | (uint64_t)(i + 1) << 32 | (uint64_t)(i + 1);

    // 1. the per-frame hook: starts the layer, runs the frame function, then the original
    calls.clear();
    uint64_t r = game_call(stub_of.at(0x189a74da), game_args, STACK_TOP - 0x1000);
    if (r != 0) fail("cellSysutilCheckCallback result " + hx(r));
    bool orig_seen = false;
    for (const ImportCall &ic : calls)
        if (ic.nid == 0x189a74da) {
            orig_seen = true;
            for (int i = 0; i < 8; ++i)
                if (ic.regs[i] != game_args[i]) {
                    for (int j = 0; j < 8; ++j) std::printf("    r%d = %s\n", 3 + j, hx(ic.regs[j]).c_str());
                    fail("cellSysutilCheckCallback original got r" + std::to_string(3 + i) + " = " + hx(ic.regs[i]));
                }
        }
    if (!orig_seen) fail("the original cellSysutilCheckCallback was not called");
    std::printf("  1. cellSysutilCheckCallback stub %08x: result 0, the original got the game's exact r3..r10 (%zu import calls)\n",
                stub_of.at(0x189a74da), calls.size());

    // 2. sceNpManagerGetStatus(status*), the original returns 0: r3 passed through, r4..r10 untouched 64-bit
    uint64_t status_args[8];
    for (int i = 0; i < 8; ++i) status_args[i] = game_args[i];
    status_args[0] = STACK_BASE + 0x100;   // the s32 the original writes
    import_result = 0;
    calls.clear();
    r = game_call(stub_of.at(0xa7bff757), status_args, STACK_TOP - 0x3000);
    const ImportCall *gs = nullptr;
    for (const ImportCall &ic : calls)
        if (ic.nid == 0xa7bff757) gs = &ic;
    if (!gs) fail("the original sceNpManagerGetStatus was not called");
    for (int i = 0; i < 8; ++i)
        if (gs->regs[i] != status_args[i]) fail("GetStatus original got r" + std::to_string(3 + i) + " = " + hx(gs->regs[i]) + ", game passed " + hx(status_args[i]));
    if (r != 0) fail("GetStatus result " + hx(r));
    std::printf("  2. sceNpManagerGetStatus stub %08x: the original got the game's exact r3..r10 (upper halves too), result 0\n",
                stub_of.at(0xa7bff757));

    // 3. the original returns 0x80010001 zero-extended: the game must see it sign-extended (s32)
    import_result = 0x80010001;
    r = game_call(stub_of.at(0xa7bff757), status_args, STACK_TOP - 0x5000);
    if (r != 0xffffffff80010001ull) fail("GetStatus error result reached the game as " + hx(r));
    std::printf("  3. an s32 error 0x80010001 from the original reaches the game as %s\n", hx(r).c_str());

    // 4. again from a deeper stack, original returns 0
    import_result = 0;
    r = game_call(stub_of.at(0xa7bff757), zero, STACK_TOP - 0x9000 + 0x10);
    (void)r;
    std::printf("  4. a call from another stack depth works (%llu instructions so far)\n", (unsigned long long)s.steps);

    std::printf("TTY:\n%s", s.tty.c_str());
    const char *want[] = {"ps3net smoke: start game=U", "ps3net smoke: first frame", "ps3net smoke: GetStatus #1 -> 0x00000000 status 3",
                          "ps3net smoke: GetStatus #2 -> 0x80010001 status 3"};
    for (const char *w : want)
        if (s.tty.find(w) == std::string::npos) fail(std::string("TTY lacks \"") + w + "\"");
    if (s.tty.find(u2 ? "game=U2 title=NPUA80698" : "game=U3 title=BCES01670") == std::string::npos) fail("TTY: wrong config");
    std::printf("glue_test: PASS\n");
    return 0;
}
}  // namespace

int main(int argc, char **argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: glue_test <patched EBOOT.BIN> <ps3net layer> [u2|u3]\n");
        return 2;
    }
    try {
        return run(argv[1], argv[2], argc > 3 && std::string(argv[3]) == "u2");
    } catch (const std::exception &e) {
        std::printf("glue_test: FAIL: %s\n", e.what());
        return 1;
    }
}
