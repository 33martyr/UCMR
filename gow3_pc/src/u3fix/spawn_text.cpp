// Uncharted 3 1.02, 6 Dec 2026: the teammate spawn prompt is formatted without overrunning its stack buffer.
//
// The multiplayer HUD builds its "spawn on teammate" prompt by formatting the localized text with the player's name into
// a 64-byte stack buffer (sprintf, no bound), then copies that buffer into the HUD's 128-byte text field (strncpy, 0x80;
// the game ends the field at 127 bytes). A long localized text (Japanese, Greek) plus a long name passes 63 bytes, runs
// over the stack guard and the game aborts when the function returns (PS3 used an 80-byte buffer, also without a bound).
// Both calls now go to our functions, with the game's own arguments and return address:
// - the format call formats with the game's own snprintf (its import, so the text comes out exactly as the game formats
//   it) into a 128-byte buffer per thread, cut back to the last whole UTF-8 character within 127 bytes; the stack buffer
//   gets the longest whole-character prefix of at most 63 bytes, always terminated, and its address is remembered;
// - the copy call, when its source is that remembered address, copies the full text from the side buffer (strncpy rules,
//   the game's length) and forgets the address; any other source goes to the game's strncpy import as before.
// So the HUD shows the whole prompt and the stack buffer never gets more than it holds. The first prompt longer than 63
// bytes prints its length (not its text). Found by the bytes of both calls; their targets and the snprintf import must
// be import stubs (jmp [rip+..]), and the function's own snprintf call must reach that snprintf import. Both or neither
// change. UNCHARTED_U3_SPAWN_TEXT=0 leaves them alone.
#include "u3fix.h"
#include "u3fix_hook.h"

#include <atomic>
#include <climits>
#include <cstdio>
#include <cstring>

namespace u3fix {

namespace {

// lea rdi,[rbp-0x70]; xor eax,eax; mov rsi,r12; mov rdx,r15; call sprintf
constexpr unsigned char kFormat[] = {0x48, 0x8d, 0x7d, 0x90, 0x31, 0xc0, 0x4c, 0x89, 0xe6,
                                     0x4c, 0x89, 0xfa, 0xe8, 0x65, 0xab, 0xc9, 0x00};
constexpr unsigned kFormatCall = 12;
// lea rdi,[rbx+0x25f0]; lea rsi,[rbp-0x70]; mov edx,0x80; call strncpy
constexpr unsigned char kCopy[] = {0x48, 0x8d, 0xbb, 0xf0, 0x25, 0x00, 0x00, 0x48, 0x8d, 0x75, 0x90,
                                   0xba, 0x80, 0x00, 0x00, 0x00, 0xe8, 0x4f, 0xa1, 0xc9, 0x00};
constexpr unsigned kCopyCall = 16;
constexpr uint64_t kSnprintfBelowSprintf = 0x5e0;   // the snprintf import stub, this far before the sprintf one
// the function calls snprintf itself this far before the format pattern: mov rdi,r12; call rel32
constexpr unsigned char kOwnSnprintf[] = {0x4c, 0x89, 0xe7, 0xe8};
constexpr uint64_t kOwnSnprintfBack = 0x34;

constexpr size_t kSide = 128, kStack = 64;

using Snprintf = int(__attribute__((sysv_abi)) *)(char *, uint64_t, const char *, ...);
using Strncpy = char *(__attribute__((sysv_abi)) *)(char *, const char *, uint64_t);
Snprintf g_snprintf = nullptr;
Strncpy g_strncpy = nullptr;
thread_local char t_side[kSide];
thread_local const char *t_stack = nullptr;
std::atomic<bool> g_long_reported{false};

__attribute__((sysv_abi)) int format_prompt(char *buffer, const char *text, const char *name) {
    t_side[0] = 0;
    const int length = g_snprintf(t_side, kSide, text, name);
    t_side[kSide - 1] = 0;
    const size_t side = utf8_prefix(t_side, std::strlen(t_side), kSide - 1);
    t_side[side] = 0;
    const size_t keep = utf8_prefix(t_side, side, kStack - 1);
    std::memcpy(buffer, t_side, keep);
    buffer[keep] = 0;
    t_stack = buffer;
    if (length > static_cast<int>(kStack - 1) && !g_long_reported.exchange(true)) {
        std::printf("Uncharted 3: a teammate spawn prompt of %d bytes: its stack buffer got the first 63, the HUD up to "
                    "127\n",
                    length);
        std::fflush(stdout);
    }
    return length;
}

__attribute__((sysv_abi)) char *copy_prompt(char *to, const char *from, uint64_t count) {
    if (from && from == t_stack) {
        t_stack = nullptr;
        return std::strncpy(to, t_side, count);
    }
    return g_strncpy(to, from, count);
}

bool import_stub(const unsigned char *image, uint64_t size, int64_t at) {
    return at >= 0 && static_cast<uint64_t>(at) + 2 <= size && image[at] == 0xff && image[at + 1] == 0x25;
}

int64_t call_target(const unsigned char *image, uint64_t call) {
    int32_t rel;
    std::memcpy(&rel, image + call + 1, 4);
    return static_cast<int64_t>(call + 5) + rel;
}

}  // namespace

size_t utf8_prefix(const char *text, size_t length, size_t max) {
    const size_t n = length < max ? length : max;
    size_t start = n;
    for (unsigned back = 0; back < 4 && start > 0; back++) {
        const unsigned char c = static_cast<unsigned char>(text[--start]);
        if ((c & 0xc0) == 0x80) continue;   // a continuation byte: the character began earlier
        const size_t need = c < 0x80 ? 1 : c >= 0xf0 ? 4 : c >= 0xe0 ? 3 : c >= 0xc0 ? 2 : 1;
        return start + need <= n ? n : start;   // the last character whole, or cut off before it
    }
    return n;
}

bool install_spawn_text(unsigned char *image, uint64_t size) {
    const uint64_t format = find_unique(image, size, kFormat, sizeof kFormat);
    const uint64_t copy = find_unique(image, size, kCopy, sizeof kCopy);
    if (format == kNotFound && copy == kNotFound) return false;
    const uint64_t format_call = format + kFormatCall, copy_call = copy + kCopyCall;
    const int64_t sprintf_at = format == kNotFound ? -1 : call_target(image, format_call);
    const int64_t strncpy_at = copy == kNotFound ? -1 : call_target(image, copy_call);
    const int64_t snprintf_at = sprintf_at - static_cast<int64_t>(kSnprintfBelowSprintf);
    // the same function's own snprintf call (mov rdi,r12; call) must reach that import
    const bool own_call = format != kNotFound && format >= kOwnSnprintfBack &&
                          std::memcmp(image + format - kOwnSnprintfBack, kOwnSnprintf, sizeof kOwnSnprintf) == 0 &&
                          call_target(image, format - kOwnSnprintfBack + 3) == snprintf_at;
    if (format == kNotFound || copy == kNotFound || !own_call || !import_stub(image, size, sprintf_at) ||
        !import_stub(image, size, strncpy_at) || !import_stub(image, size, snprintf_at)) {
        bytes_differ("teammate spawn prompt");
        return false;
    }
    if (switched_off("UNCHARTED_U3_SPAWN_TEXT")) return false;
    unsigned char *stub = stub_page_near(image, size);
    if (!stub) return false;
    // two jumps to our functions: jmp [rip], the address follows (the game's calls are patched to reach them)
    const uint64_t to[2] = {reinterpret_cast<uint64_t>(&format_prompt), reinterpret_cast<uint64_t>(&copy_prompt)};
    for (unsigned i = 0; i < 2; i++) {
        const unsigned char jmp[] = {0xff, 0x25, 0, 0, 0, 0};
        std::memcpy(stub + 16 * i, jmp, sizeof jmp);
        std::memcpy(stub + 16 * i + 6, &to[i], 8);
    }
    if (!finish_stub(stub)) return false;
    const uint64_t calls[2] = {format_call, copy_call};
    int32_t rel[2];
    for (unsigned i = 0; i < 2; i++) {
        const int64_t delta = static_cast<int64_t>(reinterpret_cast<uintptr_t>(stub + 16 * i)) -
                              static_cast<int64_t>(reinterpret_cast<uintptr_t>(image + calls[i] + 5));
        if (delta < INT32_MIN || delta > INT32_MAX) return false;
        rel[i] = static_cast<int32_t>(delta);
    }
    g_snprintf = reinterpret_cast<Snprintf>(image + snprintf_at);
    g_strncpy = reinterpret_cast<Strncpy>(image + strncpy_at);
    for (unsigned i = 0; i < 2; i++) std::memcpy(image + calls[i] + 1, &rel[i], 4);   // still a call: the game's frame
    std::printf("Uncharted 3: the teammate spawn prompt is formatted without overrunning its stack buffer (%#llx, %#llx)\n",
                static_cast<unsigned long long>(format_call), static_cast<unsigned long long>(copy_call));
    std::fflush(stdout);
    return true;
}

}  // namespace u3fix
