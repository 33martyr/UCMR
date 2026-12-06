// code_emit.h: minimal x86-64 trampoline builder and register-preserving C++ bridge for u3fix hooks.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>

namespace u3fix {

enum class Reg : uint8_t {
    Rax = 0,
    Rcx = 1,
    Rdx = 2,
    Rbx = 3,
    Rsp = 4,
    Rbp = 5,
    Rsi = 6,
    Rdi = 7,
    R8 = 8,
    R9 = 9,
    R10 = 10,
    R11 = 11,
    R12 = 12,
    R13 = 13,
    R14 = 14,
    R15 = 15,
};

// Full guest register snapshot passed to C++ SysV ABI hook callbacks.
// Every field except rsp may be updated by the callback and is restored before resuming guest code.
struct alignas(16) CpuContext {
    float xmm[16][4];   // offset   0..255
    uint64_t rax;       // offset 256
    uint64_t rcx;       // offset 264
    uint64_t rdx;       // offset 272
    uint64_t rsi;       // offset 280
    uint64_t rdi;       // offset 288
    uint64_t r8;        // offset 296
    uint64_t r9;        // offset 304
    uint64_t r10;       // offset 312
    uint64_t r11;       // offset 320
    uint64_t rbx;       // offset 328
    uint64_t r12;       // offset 336
    uint64_t r13;       // offset 344
    uint64_t r14;       // offset 352
    uint64_t r15;       // offset 360
    uint64_t rbp;       // offset 368
    uint64_t rsp;       // offset 376
};

static_assert(sizeof(CpuContext) == 384, "CpuContext must be 16-byte aligned and 384 bytes");
static_assert(offsetof(CpuContext, rax) == 256);
static_assert(offsetof(CpuContext, rbp) == 368);
static_assert(offsetof(CpuContext, rsp) == 376);

using ContextCallback = void(__attribute__((sysv_abi)) *)(CpuContext *ctx);

// Compact x86-64 code emitter writing into a pre-allocated executable stub page.
class StubBuilder {
public:
    StubBuilder(unsigned char *buffer, size_t capacity = 0x1000)
        : base_(buffer), pos_(0), cap_(capacity), failed_(buffer == nullptr) {}

    [[nodiscard]] bool ok() const { return !failed_; }
    [[nodiscard]] size_t size() const { return pos_; }
    [[nodiscard]] unsigned char *cursor() const { return base_ + pos_; }
    [[nodiscard]] unsigned char *data() const { return base_; }

    void emit(uint8_t byte) {
        if (failed_ || pos_ + 1 > cap_) {
            failed_ = true;
            return;
        }
        base_[pos_++] = byte;
    }

    void emit(std::initializer_list<uint8_t> bytes) {
        for (uint8_t b : bytes) emit(b);
    }

    void emit_bytes(const void *src, size_t len) {
        if (failed_ || pos_ + len > cap_) {
            failed_ = true;
            return;
        }
        std::memcpy(base_ + pos_, src, len);
        pos_ += len;
    }

    void emit_u32(uint32_t v) { emit_bytes(&v, 4); }
    void emit_i32(int32_t v) { emit_bytes(&v, 4); }
    void emit_u64(uint64_t v) { emit_bytes(&v, 8); }

    void push(Reg r) {
        if (hi(r)) emit(0x41);
        emit(static_cast<uint8_t>(0x50 | lo(r)));
    }

    void pop(Reg r) {
        if (hi(r)) emit(0x41);
        emit(static_cast<uint8_t>(0x58 | lo(r)));
    }

    void pushfq() { emit(0x9c); }
    void popfq() { emit(0x9d); }
    void ret() { emit(0xc3); }

    void mov_rr(Reg dst, Reg src) {
        emit(rex(true, hi(src), false, hi(dst)));
        emit(0x89);
        emit(modrm(3, lo(src), lo(dst)));
    }

    void mov_ri32(Reg dst, uint32_t imm) {
        if (hi(dst)) emit(0x41);
        emit(static_cast<uint8_t>(0xb8 | lo(dst)));
        emit_u32(imm);
    }

    void mov_ri64(Reg dst, uint64_t imm) {
        emit(rex(true, false, false, hi(dst)));
        emit(static_cast<uint8_t>(0xb8 | lo(dst)));
        emit_u64(imm);
    }

    void and_rsp_imm8(int8_t imm) { emit({0x48, 0x83, 0xe4, static_cast<uint8_t>(imm)}); }

    void sub_rsp_imm32(int32_t bytes) {
        emit({0x48, 0x81, 0xec});
        emit_i32(bytes);
    }

    void lea_mem_disp32(Reg dst, Reg base, int32_t disp) {
        emit(rex(true, hi(dst), false, hi(base)));
        emit(0x8d);
        emit_mem_disp32(lo(dst), base, disp);
    }

    void mov_load_mem_disp32(Reg dst, Reg base, int32_t disp) {
        emit(rex(true, hi(dst), false, hi(base)));
        emit(0x8b);
        emit_mem_disp32(lo(dst), base, disp);
    }

    void mov_store_mem_disp32(Reg base, int32_t disp, Reg src) {
        emit(rex(true, hi(src), false, hi(base)));
        emit(0x89);
        emit_mem_disp32(lo(src), base, disp);
    }

    void or_mem8_disp32_imm8(Reg base, int32_t disp, uint8_t imm) {
        if (hi(base)) emit(0x41);
        emit(0x80);
        emit_mem_disp32(1, base, disp);
        emit(imm);
    }

    void test_rr(Reg a, Reg b) {
        emit(rex(true, hi(b), false, hi(a)));
        emit(0x85);
        emit(modrm(3, lo(b), lo(a)));
    }

    void call_reg(Reg target) {
        if (hi(target)) emit(0x41);
        emit(0xff);
        emit(modrm(3, 2, lo(target)));
    }

    void jmp_reg(Reg target) {
        if (hi(target)) emit(0x41);
        emit(0xff);
        emit(modrm(3, 4, lo(target)));
    }

    void jmp_rel32(const unsigned char *target) {
        const int64_t delta = static_cast<int64_t>(reinterpret_cast<uintptr_t>(target)) -
                              static_cast<int64_t>(reinterpret_cast<uintptr_t>(cursor() + 5));
        if (delta < INT32_MIN || delta > INT32_MAX) {
            failed_ = true;
            return;
        }
        emit(0xe9);
        emit_i32(static_cast<int32_t>(delta));
    }

    void jz_rel32(const unsigned char *target) {
        const int64_t delta = static_cast<int64_t>(reinterpret_cast<uintptr_t>(target)) -
                              static_cast<int64_t>(reinterpret_cast<uintptr_t>(cursor() + 6));
        if (delta < INT32_MIN || delta > INT32_MAX) {
            failed_ = true;
            return;
        }
        emit({0x0f, 0x84});
        emit_i32(static_cast<int32_t>(delta));
    }

    // Reserve a short forward jz (2 bytes) and patch it once the label position is reached.
    size_t emit_jz_short_placeholder() {
        const size_t at = pos_;
        emit({0x74, 0x00});
        return at;
    }

    void patch_short_branch(size_t branch_pos) {
        if (failed_) return;
        const int64_t disp = static_cast<int64_t>(pos_) - static_cast<int64_t>(branch_pos + 2);
        if (disp < -128 || disp > 127) {
            failed_ = true;
            return;
        }
        base_[branch_pos + 1] = static_cast<uint8_t>(static_cast<int8_t>(disp));
    }

    // AVX vmovdqu [base + disp32], xmmN (128-bit)
    void vmovdqu_store_mem_disp32(Reg base, int32_t disp, uint8_t xmm) {
        emit_vex3(xmm < 8, true, !hi(base), 0x01, 0x0f, 0x02);
        emit(0x7f);
        emit_mem_disp32(xmm & 7, base, disp);
    }

    // AVX vmovdqu xmmN, [base + disp32] (128-bit)
    void vmovdqu_load_mem_disp32(uint8_t xmm, Reg base, int32_t disp) {
        emit_vex3(xmm < 8, true, !hi(base), 0x01, 0x0f, 0x02);
        emit(0x6f);
        emit_mem_disp32(xmm & 7, base, disp);
    }

    // AVX vmovss xmmN, dword ptr [base + disp32]
    void vmovss_load_mem_disp32(uint8_t xmm, Reg base, int32_t disp) {
        emit_vex3(xmm < 8, true, !hi(base), 0x01, 0x0f, 0x02);
        emit(0x10);
        emit_mem_disp32(xmm & 7, base, disp);
    }

    // AVX vxorps xmmN, xmmN, xmmN
    void vxorps_zero(uint8_t xmm) {
        const bool lo_reg = xmm < 8;
        emit_vex3(lo_reg, true, lo_reg, 0x01, static_cast<uint8_t>((~xmm) & 0x0f), 0x00);
        emit(0x57);
        emit(modrm(3, xmm & 7, xmm & 7));
    }

    // 12-byte relay to an absolute SysV ABI function pointer (used for guest call rel32 redirections).
    void emit_abs_jump(const void *target) {
        mov_ri64(Reg::Rax, reinterpret_cast<uint64_t>(target));
        jmp_reg(Reg::Rax);
    }

    // Saves full guest state (preserving 128-byte SysV red zone, flags, all 16 XMMs, and all GPRs),
    // aligns stack to 16 bytes, calls fn(&ctx), and restores all registers (including callback edits).
    void emit_context_call(ContextCallback fn) {
        constexpr int32_t kRedZone = 128;
        constexpr int32_t kCtxSize = static_cast<int32_t>(sizeof(CpuContext));

        // Leave guest red zone untouched without clobbering EFLAGS.
        lea_mem_disp32(Reg::Rsp, Reg::Rsp, -kRedZone);
        pushfq();
        push(Reg::Rbp);
        mov_rr(Reg::Rbp, Reg::Rsp);
        and_rsp_imm8(-16);
        sub_rsp_imm32(kCtxSize);

        for (uint8_t x = 0; x < 16; ++x) {
            vmovdqu_store_mem_disp32(Reg::Rsp, static_cast<int32_t>(x * 16), x);
        }

        // Save GPRs (rbp is copied from [rbp], orig rsp is rbp + 16 + kRedZone).
        constexpr struct {
            Reg reg;
            int32_t off;
        } kSavedGprs[] = {
            {Reg::Rax, static_cast<int32_t>(offsetof(CpuContext, rax))},
            {Reg::Rcx, static_cast<int32_t>(offsetof(CpuContext, rcx))},
            {Reg::Rdx, static_cast<int32_t>(offsetof(CpuContext, rdx))},
            {Reg::Rsi, static_cast<int32_t>(offsetof(CpuContext, rsi))},
            {Reg::Rdi, static_cast<int32_t>(offsetof(CpuContext, rdi))},
            {Reg::R8, static_cast<int32_t>(offsetof(CpuContext, r8))},
            {Reg::R9, static_cast<int32_t>(offsetof(CpuContext, r9))},
            {Reg::R10, static_cast<int32_t>(offsetof(CpuContext, r10))},
            {Reg::R11, static_cast<int32_t>(offsetof(CpuContext, r11))},
            {Reg::Rbx, static_cast<int32_t>(offsetof(CpuContext, rbx))},
            {Reg::R12, static_cast<int32_t>(offsetof(CpuContext, r12))},
            {Reg::R13, static_cast<int32_t>(offsetof(CpuContext, r13))},
            {Reg::R14, static_cast<int32_t>(offsetof(CpuContext, r14))},
            {Reg::R15, static_cast<int32_t>(offsetof(CpuContext, r15))},
        };
        for (const auto &g : kSavedGprs) {
            mov_store_mem_disp32(Reg::Rsp, g.off, g.reg);
        }
        mov_load_mem_disp32(Reg::Rax, Reg::Rbp, 0);
        mov_store_mem_disp32(Reg::Rsp, static_cast<int32_t>(offsetof(CpuContext, rbp)), Reg::Rax);
        lea_mem_disp32(Reg::Rax, Reg::Rbp, 16 + kRedZone);
        mov_store_mem_disp32(Reg::Rsp, static_cast<int32_t>(offsetof(CpuContext, rsp)), Reg::Rax);

        // Call C++ SysV ABI callback(CpuContext *ctx).
        mov_rr(Reg::Rdi, Reg::Rsp);
        mov_ri64(Reg::Rax, reinterpret_cast<uint64_t>(fn));
        call_reg(Reg::Rax);

        // Propagate any edits to rbp back into the saved frame slot before restoring GPRs.
        mov_load_mem_disp32(Reg::Rax, Reg::Rsp, static_cast<int32_t>(offsetof(CpuContext, rbp)));
        mov_store_mem_disp32(Reg::Rbp, 0, Reg::Rax);

        for (const auto &g : kSavedGprs) {
            mov_load_mem_disp32(g.reg, Reg::Rsp, g.off);
        }
        for (uint8_t x = 0; x < 16; ++x) {
            vmovdqu_load_mem_disp32(x, Reg::Rsp, static_cast<int32_t>(x * 16));
        }

        mov_rr(Reg::Rsp, Reg::Rbp);
        pop(Reg::Rbp);
        popfq();
        lea_mem_disp32(Reg::Rsp, Reg::Rsp, kRedZone);
    }

private:
    static constexpr bool hi(Reg r) { return (static_cast<uint8_t>(r) & 8) != 0; }
    static constexpr uint8_t lo(Reg r) { return static_cast<uint8_t>(r) & 7; }

    static constexpr uint8_t rex(bool w, bool r, bool x, bool b) {
        return static_cast<uint8_t>(0x40 | (w ? 8 : 0) | (r ? 4 : 0) | (x ? 2 : 0) | (b ? 1 : 0));
    }

    static constexpr uint8_t modrm(uint8_t mod, uint8_t reg, uint8_t rm) {
        return static_cast<uint8_t>(((mod & 3) << 6) | ((reg & 7) << 3) | (rm & 7));
    }

    void emit_mem_disp32(uint8_t reg_field, Reg base, int32_t disp) {
        emit(modrm(2, reg_field, lo(base)));
        if (lo(base) == 4) emit(0x24);  // SIB required for RSP / R12
        emit_i32(disp);
    }

    void emit_vex3(bool r_inv, bool x_inv, bool b_inv, uint8_t mmmmm, uint8_t vvvv_inv, uint8_t pp) {
        emit(0xc4);
        emit(static_cast<uint8_t>((r_inv ? 0x80 : 0) | (x_inv ? 0x40 : 0) | (b_inv ? 0x20 : 0) | (mmmmm & 0x1f)));
        emit(static_cast<uint8_t>(((vvvv_inv & 0x0f) << 3) | (pp & 0x03)));
    }

    unsigned char *base_;
    size_t pos_;
    size_t cap_;
    bool failed_;
};

// Patches a 5-byte `call rel32` instruction in-place so it invokes `target`.
inline bool patch_call_rel32(unsigned char *image, uint64_t at, const unsigned char *target) {
    if (!image || !target || image[at] != 0xe8) return false;
    const int64_t delta = static_cast<int64_t>(reinterpret_cast<uintptr_t>(target)) -
                          static_cast<int64_t>(reinterpret_cast<uintptr_t>(image + at + 5));
    if (delta < INT32_MIN || delta > INT32_MAX) return false;
    const int32_t rel = static_cast<int32_t>(delta);
    std::memcpy(image + at + 1, &rel, 4);
    return true;
}

// Decodes the target of a `call rel32` or `jmp rel32` instruction at `image + at`.
inline unsigned char *decode_rel32_target(unsigned char *image, uint64_t at) {
    int32_t rel = 0;
    std::memcpy(&rel, image + at + 1, 4);
    return image + at + 5 + rel;
}

}  // namespace u3fix
