// glue.cpp - the few places where our code meets the game's ABI (assembly inside C++), and the layer header.
//
// Our code is native 64-bit PowerPC, big-endian, ELFv2 ABI: the same registers as the PS3's ABI (r1 stack, r2 TOC,
// r13 thread pointer never touched, r14..r31 / f14..f31 / cr2..cr4 saved by the callee, LR saved at 16(r1) of the
// caller's frame); only pointers are 64-bit instead of the game's 32-bit, and every address we use is below 4 GiB.
// ELFv2 rather than the PS3's ELFv1 flavour because ld.lld does not route `bl` through ELFv1 function descriptors;
// inside our image no descriptors are needed, and at the edges the glue speaks the game's convention (TOC saved at
// 40(r1), 112-byte frames with a parameter save area, 8-byte descriptors {u32 code, u32 toc}):
//   ucmr_hook_common   game -> hook   (see rt_hook.h for the full path and the register block rt::orig uses)
//   ucmr_call8         our code -> a game / system function through its 8-byte descriptor
//   ucmr_sc8           our code -> an lv2 system call
//   ucmr_thread_code   sys_ppu_thread_create -> our thread (entered through a descriptor we fill at run time)
// Why not 32-bit code: the PPU always runs in 64-bit mode, where 32-bit code computes wrong carries (addc/adde of
// uint64_t), wrong record-form results and effective addresses above 4 GiB (a zero-extended negative index).
#include "rt.h"

// ------------------------------------------------------------------------------------------- the layer header
// First bytes of our image (section .ucmr_head, placed first by link.ld). The maker reads it from ps3net.bin.
// All fields u32 big-endian:
//   +0x00 "UCMRNET1"          +0x08 format version (1)     +0x0c image base (start of the RX segment)
//   +0x10 RX end              +0x14 RW start               +0x18 RW end in the file   +0x1c RW end in memory (bss)
//   +0x20 hook records start  +0x24 hook records end       +0x28 hook record size (24, rt_hook.h Rec)
//   +0x2c import table        +0x30 import table capacity  +0x34 rt::Config address  +0x38 sizeof(rt::Config)
//   +0x3c our TOC base (r2)
// Import table: u32 count, u32 0, then `capacity` entries {u32 nid, u32 slot} sorted by nid (the maker writes the
// game's whole import list into it).
#define UCMR_IMPORT_CAP 1024
#define UCMR_CONFIG_SIZE 108
static_assert(sizeof(rt::Config) == UCMR_CONFIG_SIZE, "the maker writes rt::Config with this size");
static_assert(offsetof(rt::Config, title_id) == 4 && offsetof(rt::Config, build) == 14 && offsetof(rt::Config, layer_version) == 30,
              "the maker writes rt::Config at these offsets");
static_assert(sizeof(rt::hook_detail::Rec) == 24, "hook record layout");

struct ImportTable {
    uint32_t count, pad;
    struct { uint32_t nid, slot; } e[UCMR_IMPORT_CAP];
};
extern "C" {
__attribute__((section(".ucmr_imports"), used)) ImportTable ucmr_imports = {};
__attribute__((section(".ucmr_config"), used)) rt::Config ucmr_config = {};
}

#define UCMR_S2(x) #x
#define UCMR_S(x) UCMR_S2(x)
asm(".pushsection .ucmr_head,\"a\",@progbits\n"
    ".p2align 3\n"
    ".globl ucmr_head\n"
    "ucmr_head:\n"
    "  .ascii \"UCMRNET1\"\n"
    "  .long 1, __ucmr_rx_start, __ucmr_rx_end, __ucmr_rw_start, __ucmr_rw_file_end, __ucmr_rw_end\n"
    "  .long __ucmr_hooks_start, __ucmr_hooks_end, 24\n"
    "  .long ucmr_imports, " UCMR_S(UCMR_IMPORT_CAP) ", ucmr_config, " UCMR_S(UCMR_CONFIG_SIZE) "\n"
    "  .long .TOC.\n"
    ".p2align 3\n"
    "ucmr_toc_value:\n"
    "  .quad .TOC.\n"
    ".popsection\n");

// ------------------------------------------------------------------------------------------- game -> hook
// Entered from ucmr_hookentry_<fn> (rt_hook.h) with: r12 = the hook's record, the game's r2 already stored at
// 40(r1), LR = the return address into the game, r3..r10 = the game's arguments.
// Frame (192 bytes, 64-bit ABI): 0 back chain, 16 LR (our callee's save slot), 40 TOC save, 48..111 parameter save
// area, 112 marker "UCMRHOOK", 120 record, 128..191 the game's r3..r10. Nonvolatile registers (r14..r31, f14..f31,
// cr2..cr4) are saved by the compiled C++ code itself, as the ABI demands of any callee.
#define UCMR_HOOK_MARK 0x55434d52484f4f4bull   // "UCMRHOOK"
asm(".pushsection .text.ucmr_glue,\"ax\",@progbits\n"
    ".p2align 4\n"
    ".globl ucmr_hook_common\n"
    "ucmr_hook_common:\n"
    "  mflr 0\n"
    "  std 0,16(1)\n"            // LR into the game's frame (the callee's slot of the ABI)
    "  stdu 1,-192(1)\n"
    "  std 3,128(1)\n"
    "  std 4,136(1)\n"
    "  std 5,144(1)\n"
    "  std 6,152(1)\n"
    "  std 7,160(1)\n"
    "  std 8,168(1)\n"
    "  std 9,176(1)\n"
    "  std 10,184(1)\n"
    "  lis 0,0x5543\n"           // marker "UCMR" "HOOK"
    "  ori 0,0,0x4d52\n"
    "  sldi 0,0,32\n"
    "  oris 0,0,0x484f\n"
    "  ori 0,0,0x4f4b\n"
    "  std 0,112(1)\n"
    "  std 12,120(1)\n"
    "  lis 2,ucmr_toc_value@ha\n"   // r2 = our TOC
    "  ld 2,ucmr_toc_value@l(2)\n"
    "  mr 3,12\n"
    "  addi 4,1,128\n"
    "  bl ucmr_hook_dispatch\n"
    "  nop\n"
    "  addi 1,1,192\n"
    "  ld 0,16(1)\n"
    "  mtlr 0\n"
    "  ld 2,40(1)\n"             // the game's TOC back (the caller reloads it from 40(r1) as well)
    "  blr\n"
    ".popsection\n");

// ------------------------------------------------------------------------------------------- our code -> game
// uint64_t ucmr_call8(uint32_t opd, const uint64_t regs[9]): r3..r10 = regs[0..7], r2 = opd->toc, call opd->code;
//   regs[8] is the ninth argument, which the ABI passes on the stack (112(r1), after the parameter save area).
// uint64_t ucmr_sc8(uint32_t num, const uint64_t regs[8]):  r11 = num, r3..r10 = regs, sc (lv2 clobbers LR, r0,
//   r4..r12, ctr, xer, cr0/1/5/6/7; r2 and the nonvolatile registers survive).
// Plain ELFv2 functions for our C++ (they need no TOC, so the global and local entry are the same). Our frame gives
// the callee its parameter save area at 48(r1) and our TOC its save slot at 40(r1) (ucmr_call8: 128 bytes, with the
// ninth argument at 112; ucmr_sc8: 112).
asm(".pushsection .text.ucmr_glue,\"ax\",@progbits\n"
    ".p2align 4\n"
    ".globl ucmr_call8\n"
    ".type ucmr_call8,@function\n"
    "ucmr_call8:\n"
    "  mflr 0\n"
    "  std 0,16(1)\n"
    "  stdu 1,-128(1)\n"
    "  std 2,40(1)\n"
    "  lwz 0,0(3)\n"             // the descriptor: u32 code, u32 toc
    "  lwz 2,4(3)\n"
    "  mtctr 0\n"
    "  mr 12,4\n"
    "  ld 0,64(12)\n"            // the ninth argument
    "  std 0,112(1)\n"
    "  ld 3,0(12)\n"
    "  ld 4,8(12)\n"
    "  ld 5,16(12)\n"
    "  ld 6,24(12)\n"
    "  ld 7,32(12)\n"
    "  ld 8,40(12)\n"
    "  ld 9,48(12)\n"
    "  ld 10,56(12)\n"
    "  bctrl\n"
    "  ld 2,40(1)\n"
    "  addi 1,1,128\n"
    "  ld 0,16(1)\n"
    "  mtlr 0\n"
    "  blr\n"
    ".size ucmr_call8, .-ucmr_call8\n"
    ".p2align 4\n"
    ".globl ucmr_sc8\n"
    ".type ucmr_sc8,@function\n"
    "ucmr_sc8:\n"
    "  mflr 0\n"
    "  std 0,16(1)\n"
    "  stdu 1,-112(1)\n"
    "  std 2,40(1)\n"
    "  mr 11,3\n"
    "  mr 12,4\n"
    "  ld 3,0(12)\n"
    "  ld 4,8(12)\n"
    "  ld 5,16(12)\n"
    "  ld 6,24(12)\n"
    "  ld 7,32(12)\n"
    "  ld 8,40(12)\n"
    "  ld 9,48(12)\n"
    "  ld 10,56(12)\n"
    "  sc\n"
    "  ld 2,40(1)\n"
    "  addi 1,1,112\n"
    "  ld 0,16(1)\n"
    "  mtlr 0\n"
    "  blr\n"
    ".popsection\n");

// ------------------------------------------------------------------------------------------- new PPU thread
// sys_ppu_thread_create starts this through the 8-byte descriptor rt.cpp fills ({ucmr_thread_code, our TOC}), so r2
// is already ours; r3 = the u64 argument. A fresh frame whose back chain is 0 ends rt::orig's stack walk here.
asm(".pushsection .text.ucmr_glue,\"ax\",@progbits\n"
    ".p2align 4\n"
    ".globl ucmr_thread_code\n"
    "ucmr_thread_code:\n"
    "  clrrdi 1,1,4\n"
    "  li 0,0\n"
    "  stdu 1,-128(1)\n"
    "  std 0,0(1)\n"
    "  bl ucmr_thread_main\n"
    "  nop\n"
    "  trap\n"
    ".popsection\n");

// ------------------------------------------------------------------------------------------- C++ side of the glue
namespace {
volatile uint32_t g_start_state = 0;   // 0 not started, 1 running, 2 done
volatile uint64_t g_start_r13 = 0;     // the thread running ps3net_start (r13 = its TLS pointer, unique per thread)

uint64_t thread_pointer() {
    uint64_t v;
    asm volatile("mr %0,13" : "=r"(v));
    return v;
}
}  // namespace

namespace rt {
namespace glue {
// ps3net_start once, on the first thread that gets here; other threads wait until it returned. The thread running it
// may re-enter a hook (a game callback it calls): that call goes on without waiting.
void start_once() {
    if (__atomic_load_n(&g_start_state, __ATOMIC_ACQUIRE) == 2) return;
    uint32_t expected = 0;
    if (__atomic_compare_exchange_n(&g_start_state, &expected, 1u, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        g_start_r13 = thread_pointer();
        ps3net_start();
        __atomic_store_n(&g_start_state, 2u, __ATOMIC_RELEASE);
        return;
    }
    if (g_start_r13 == thread_pointer()) return;
    while (__atomic_load_n(&g_start_state, __ATOMIC_ACQUIRE) != 2) sleep_us(100);
}

// rt::orig's search: the innermost hook frame (marker at +112, record at +120) of `nid` on this thread's stack.
const uint64_t *hook_regs(uint32_t nid) {
    const uint64_t *fp = (const uint64_t *)__builtin_frame_address(0);
    for (int depth = 0; fp && depth < 256; ++depth) {
        const uint64_t *back = (const uint64_t *)(uintptr_t)fp[0];
        if (!back || back <= fp) break;
        if ((uintptr_t)back - (uintptr_t)fp >= 192 && fp[14] == UCMR_HOOK_MARK) {
            const hook_detail::Rec *r = (const hook_detail::Rec *)(uintptr_t)fp[15];
            if (r && r->nid == nid) return fp + 16;
        }
        fp = back;
    }
    return nullptr;
}

// The game's ninth argument of that hook call (regs = hook_regs): on the game's stack at 112(r1), r1 being the
// game's stack pointer at the hook, 192 bytes above our hook frame, whose regs start at 128.
uint64_t hook_arg9(const uint64_t *regs) { return regs[(192 + 112 - 128) / 8]; }
}  // namespace glue
}  // namespace rt

extern "C" int64_t ucmr_hook_dispatch(const rt::hook_detail::Rec *rec, const uint64_t *regs) {
    if (!(rec->flags & 2)) rt::glue::start_once();   // an early hook (UCMR_HOOK_EARLY) runs before the layer starts
    return rec->thunk(regs);
}
