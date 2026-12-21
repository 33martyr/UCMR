// rt_hook.h - UCMR_HOOK: point one of the game's imports at a function of ours (included by rt.h).
//
//   extern "C" int32_t np_manager_get_status(uint32_t status_ptr) { ...; return rt::orig(0xa7bff757, status_ptr); }
//   UCMR_HOOK(0xa7bff757, np_manager_get_status)
//
// `fn` must be a plain identifier (not qualified, not overloaded), declared before the macro, with at most 8
// parameters of integral or pointer type and an integral (or void) result. Pointer parameters receive rt::ptr(low
// 32 bits of the register). A 32-bit result is sign-extended into r3 as the game expects of an s32 import.
//
// How a call arrives (PS3 build, see glue.cpp): the game's `bl stub` -> the stub's first instruction, patched by the
// maker to `b ucmr_hookentry_<fn>` -> `std r2,40(r1)` (the stub contract: the caller reloads r2 from there) and
// r12 = this hook's record -> ucmr_hook_common: a 192-byte 64-bit ABI frame that keeps the game's r3..r10 (full
// 64-bit) and a marker, r2 = our TOC -> ucmr_hook_dispatch (runs ps3net_start once) -> ucmr_thunk_<fn>(regs), which
// converts the registers to fn's parameter types and calls fn.
//
// rt::orig(nid, args...) inside fn (or anything fn calls, on the same thread) finds that frame by walking the stack
// back chain, so the original import receives the game's exact registers: every register starts as the game's 64-bit
// value; an argument the hook passes replaces it only when it differs from the low 32 bits the game passed (so
// passing the parameters through unchanged keeps the upper halves, and rt::orig(nid) with no arguments forwards all
// eight registers untouched). Outside a hook (another thread, no matching frame) the given arguments are used as is.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace rt {
void *ptr(uint32_t a);
namespace hook_detail {

// One record per hook, in section .ucmr_hooks (the maker reads and fills it; layout fixed, big-endian on the PS3):
struct Rec {
    uint32_t nid;                              // +0  the import's NID
    uint32_t entry;                            // +4  our entry code (ucmr_hookentry_<fn>), the stub branches here
    uint32_t slot;                             // +8  filled by the maker: the game's stub-table slot for nid, 0 = none
    uint32_t flags;                            // +12 1 = the stub was patched (the maker sets it); 2 = an early hook
    int64_t (*thunk)(const uint64_t *regs);    // +16 the typed caller (64-bit pointer to our function descriptor)
};

template <typename T> struct Arg { static T get(uint64_t v) { return (T)v; } };
template <typename T> struct Arg<T *> { static T *get(uint64_t v) { return (T *)rt::ptr((uint32_t)v); } };

template <typename R> struct Ret { static int64_t put(R r) { return sizeof(R) <= 4 ? (int64_t)(int32_t)r : (int64_t)r; } };

template <size_t... I> struct Seq {};
template <size_t N, size_t... I> struct MakeSeq : MakeSeq<N - 1, N - 1, I...> {};
template <size_t... I> struct MakeSeq<0, I...> { typedef Seq<I...> type; };

template <typename R, typename... A, size_t... I> inline int64_t invoke_i(R (*f)(A...), const uint64_t *r, Seq<I...>) {
    return Ret<R>::put(f(Arg<A>::get(r[I])...));
}
template <typename... A, size_t... I> inline int64_t invoke_i(void (*f)(A...), const uint64_t *r, Seq<I...>) {
    f(Arg<A>::get(r[I])...);
    return 0;
}
template <typename R, typename... A> inline int64_t invoke(R (*f)(A...), const uint64_t *r) {
    static_assert(sizeof...(A) <= 8, "a hooked import takes at most 8 register arguments");
    return invoke_i(f, r, typename MakeSeq<sizeof...(A)>::type());
}

#if !defined(__powerpc64__)
// Host test build: hooks register themselves in a list (static constructors are fine on a PC), so a test can call a
// hook the way the game would: rt::hook_detail::host_call(nid, regs).
struct HostReg {
    uint32_t nid;
    int64_t (*thunk)(const uint64_t *);
    HostReg *next;
    static HostReg *&head() { static HostReg *h = nullptr; return h; }
    HostReg(uint32_t n, int64_t (*t)(const uint64_t *)) : nid(n), thunk(t), next(head()) { head() = this; }
};
inline bool host_call(uint32_t nid, const uint64_t *regs, int64_t *result) {
    for (HostReg *h = HostReg::head(); h; h = h->next)
        if (h->nid == nid) { *result = h->thunk(regs); return true; }
    return false;
}
#endif

}  // namespace hook_detail
}  // namespace rt

#define UCMR_HOOK_STR2(x) #x
#define UCMR_HOOK_STR(x) UCMR_HOOK_STR2(x)

// UCMR_HOOK_EARLY(nid, fn): a hook that is called without starting the layer first (ps3net_start). For an import the
// game calls before its start-up checks and before the network modules are loaded; fn may only log and pass on.
#if defined(__powerpc64__)
#define UCMR_HOOK(nid, fn) UCMR_HOOK_FLAGS(nid, fn, 0)
#define UCMR_HOOK_EARLY(nid, fn) UCMR_HOOK_FLAGS(nid, fn, 2)
#define UCMR_HOOK_FLAGS(nid, fn, flags)                                                                       \
    extern "C" int64_t ucmr_thunk_##fn(const uint64_t *regs) { return rt::hook_detail::invoke(fn, regs); } \
    asm(".pushsection .text.ucmr_hookentry,\"ax\",@progbits\n"                                                \
        ".p2align 2\n"                                                                                          \
        "ucmr_hookentry_" #fn ":\n"                                                                             \
        "  std 2,40(1)\n"                                                                                       \
        "  lis 12,ucmr_hookrec_" #fn "@ha\n"                                                                    \
        "  addi 12,12,ucmr_hookrec_" #fn "@l\n"                                                                 \
        "  b ucmr_hook_common\n"                                                                                \
        ".popsection\n"                                                                                         \
        ".pushsection .ucmr_hooks,\"aw\",@progbits\n"                                                           \
        ".p2align 3\n"                                                                                          \
        "ucmr_hookrec_" #fn ":\n"                                                                               \
        "  .long " UCMR_HOOK_STR(nid) ", ucmr_hookentry_" #fn ", 0, " #flags "\n"                               \
        "  .quad ucmr_thunk_" #fn "\n"                                                                          \
        ".popsection\n");
#else
#define UCMR_HOOK_EARLY(nid, fn) UCMR_HOOK(nid, fn)
#define UCMR_HOOK(nid, fn)                                                                                    \
    extern "C" int64_t ucmr_thunk_##fn(const uint64_t *regs) { return rt::hook_detail::invoke(fn, regs); } \
    static rt::hook_detail::HostReg ucmr_hostreg_##fn((uint32_t)(nid), &ucmr_thunk_##fn);
#endif
