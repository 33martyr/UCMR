// Uncharted 3 1.02: prevent stack buffer overflow when formatting "%s is trying to spawn on you".
//
// PS4 1.02 allocates a 64-byte stack buffer (versus 80 bytes on PS3) before calling sprintf with a
// localized format string and the teammate's name, then copies up to 0x80 bytes to the HUD via
// strncpy. Long UTF-8 localized strings (e.g. Japanese/Greek) plus a username overflow the 64-byte
// buffer and abort in __stack_chk_fail. Format into a larger buffer, store a UTF-8-safe <= 63-byte
// prefix in the stack buffer, and supply the full text to the HUD strncpy.
// GOW3_U3_SPAWN_TEXT_GUARD=0 disables this fix.
#include "u3fix.h"
#include "u3fix_hook.h"

#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace u3fix {

namespace {

// 0x702526: call sprintf; mov edi, 0x3b9a067d; call ...
constexpr unsigned char kSprintfSite[] = {
    0xe8, 0x65, 0xab, 0xc9, 0x00, 0xbf, 0x7d, 0x06, 0x9a, 0x3b, 0xe8, 0xbb, 0x06, 0xaf, 0x00, 0x48};
// 0x7025ec: call strncpy; mov byte ptr [rbx+0x266f], 0; mov dword ptr [rbx+0x2674], ...
constexpr unsigned char kStrncpySite[] = {
    0xe8, 0x4f, 0xa1, 0xc9, 0x00, 0xc6, 0x83, 0x6f, 0x26, 0x00, 0x00, 0x00, 0xc7, 0x83, 0x74, 0x26};

using SprintfFn = int(__attribute__((sysv_abi)) *)(char *, const char *, const char *);
using StrncpyFn = char *(__attribute__((sysv_abi)) *)(char *, const char *, uint64_t);

SprintfFn g_sprintf = nullptr;
StrncpyFn g_strncpy = nullptr;
thread_local char g_full_text[0x100] = {};

__attribute__((sysv_abi)) int safe_spawn_sprintf(char *buf, const char *fmt, const char *name) {
    if (!g_sprintf) return 0;
    g_full_text[0] = '\0';
    char staging[0x400];
    staging[0] = '\0';
    const int n = g_sprintf(staging, fmt, name);
    std::snprintf(g_full_text, sizeof(g_full_text), "%s", staging);
    size_t len = std::strlen(g_full_text);
    if (len > 63) {
        len = 63;
        while (len > 0 && (static_cast<unsigned char>(g_full_text[len]) & 0xc0u) == 0x80u) {
            --len;
        }
    }
    std::memcpy(buf, g_full_text, len);
    buf[len] = '\0';
    return n;
}

__attribute__((sysv_abi)) char *safe_spawn_strncpy(char *dst, const char *src, uint64_t n) {
    if (!g_strncpy) return dst;
    const bool use_full =
        g_full_text[0] != '\0' && src != nullptr && std::strncmp(src, g_full_text, std::strlen(src)) == 0;
    char *const result = g_strncpy(dst, use_full ? g_full_text : src, n);
    g_full_text[0] = '\0';
    return result;
}

bool decode_call_target(const unsigned char *image, uint64_t size, uint64_t call_at, uint64_t &out) {
    int32_t disp = 0;
    std::memcpy(&disp, image + call_at + 1, 4);
    const int64_t target = static_cast<int64_t>(call_at + 5) + disp;
    if (target < 0 || static_cast<uint64_t>(target) >= size) return false;
    out = static_cast<uint64_t>(target);
    return true;
}

void write_abs_jmp(unsigned char *p, const void *fn) {
    static constexpr unsigned char kJmp[] = {0xff, 0x25, 0x00, 0x00, 0x00, 0x00};
    const uint64_t addr = reinterpret_cast<uint64_t>(fn);
    std::memcpy(p, kJmp, sizeof(kJmp));
    std::memcpy(p + sizeof(kJmp), &addr, 8);
}

}  // namespace

bool install_spawn_text_overflow_guard(unsigned char *image, uint64_t size) {
    const char *env = std::getenv("GOW3_U3_SPAWN_TEXT_GUARD");
    if (env && env[0] == '0') return false;

    const uint64_t at_fmt = find_unique(image, size, kSprintfSite, sizeof(kSprintfSite));
    const uint64_t at_cpy = find_unique(image, size, kStrncpySite, sizeof(kStrncpySite));
    if (at_fmt == kNotFound || at_cpy == kNotFound) return false;

    uint64_t fmt_off = 0, cpy_off = 0;
    if (!decode_call_target(image, size, at_fmt, fmt_off) ||
        !decode_call_target(image, size, at_cpy, cpy_off)) {
        return false;
    }

    unsigned char *page = stub_page_near(image, size);
    if (!page) return false;
    unsigned char *t_fmt = page + 0x00;
    unsigned char *t_cpy = page + 0x20;
    const int64_t d_fmt = reinterpret_cast<int64_t>(t_fmt) - reinterpret_cast<int64_t>(image + at_fmt + 5);
    const int64_t d_cpy = reinterpret_cast<int64_t>(t_cpy) - reinterpret_cast<int64_t>(image + at_cpy + 5);
    if (d_fmt < INT32_MIN || d_fmt > INT32_MAX || d_cpy < INT32_MIN || d_cpy > INT32_MAX) return false;

    g_sprintf = reinterpret_cast<SprintfFn>(image + fmt_off);
    g_strncpy = reinterpret_cast<StrncpyFn>(image + cpy_off);
    write_abs_jmp(t_fmt, reinterpret_cast<const void *>(&safe_spawn_sprintf));
    write_abs_jmp(t_cpy, reinterpret_cast<const void *>(&safe_spawn_strncpy));
    if (!finish_stub(page)) return false;

    const int32_t rel_fmt = static_cast<int32_t>(d_fmt);
    const int32_t rel_cpy = static_cast<int32_t>(d_cpy);
    std::memcpy(image + at_fmt + 1, &rel_fmt, 4);
    std::memcpy(image + at_cpy + 1, &rel_cpy, 4);
    std::printf("Uncharted 3: teammate spawn prompt avoids 64-byte stack overflow (%#llx, %#llx; "
                "GOW3_U3_SPAWN_TEXT_GUARD=0: off)\n",
                static_cast<unsigned long long>(at_fmt), static_cast<unsigned long long>(at_cpy));
    std::fflush(stdout);
    return true;
}

}  // namespace u3fix
