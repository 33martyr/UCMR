// Uncharted 3 1.02, 3 Dec 2026: the sound system's own error messages in our log.
//
// The game's sound system reports its problems through one printing function (image 0x210ae0; a printf-style format
// and its arguments), for example "Unable to locate sound reference '%s' across all loaded banks!". The retail game
// keeps them to itself, so a sound that never plays leaves no trace: in co-op the Monastery windows break without their
// glass sound, while the banks and sound names match PS3's (3 Dec 2026). The function's entry now goes through a stub
// that prints the message into our log, then runs the game's function as before. The text is put together here
// (strings and integers; floating-point values shown as '?'), never by handing the game's format to printf; each
// different message is printed at most three times, and at most 2000 lines in all. Found by its bytes.
//
// The same goes for the sound effects an animation asks for that the effect limiter turns down. The game has a message
// for them ("EFF: <sound> '<object>' filtered out due to EFF limiting.") that only a debug switch prints, through the
// system printf; that one message is now always printed, through the same function as the others.
#include "u3fix.h"
#include "u3fix_hook.h"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>

namespace u3fix {

namespace {

constexpr unsigned kSeen = 4096;
std::atomic<uint64_t> g_seen[kSeen];   // hash of each message printed, and how often (low 2 bits)
std::atomic<unsigned> g_lines{0};

std::string text_of(const char *p) {
    char t[121];
    guest_text(p, t, 120);
    return t;
}

__attribute__((sysv_abi)) void sound_error(const char *format, uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e) {
    if (!format || g_lines.load() > 2000) return;
    const uint64_t args[5] = {a, b, c, d, e};
    unsigned next = 0;
    std::string out;
    const std::string f = text_of(format);
    if (f == "(?)") return;
    for (size_t i = 0; i < f.size(); i++) {
        if (f[i] != '%') { out += f[i]; continue; }
        size_t j = i + 1;
        while (j < f.size() && std::strchr("-+ #0123456789.lhzjtL", f[j])) j++;
        if (j >= f.size()) break;
        const char kind = f[j];
        i = j;
        if (kind == '%') { out += '%'; continue; }
        if (kind == 'f' || kind == 'g' || kind == 'e' || kind == 'F' || kind == 'G' || kind == 'E') { out += '?'; continue; }
        if (next >= 5) { out += "..."; continue; }
        const uint64_t v = args[next++];
        char num[32];
        if (kind == 's') out += text_of(reinterpret_cast<const char *>(v));
        else if (kind == 'c') out += static_cast<char>(v);
        else if (kind == 'x' || kind == 'X' || kind == 'p') { std::snprintf(num, sizeof num, "%#llx", static_cast<unsigned long long>(v)); out += num; }
        else if (kind == 'u') { std::snprintf(num, sizeof num, "%llu", static_cast<unsigned long long>(static_cast<uint32_t>(v))); out += num; }
        else { std::snprintf(num, sizeof num, "%lld", static_cast<long long>(static_cast<int32_t>(v))); out += num; }
    }
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
    // the sound library's step-by-step trace of its sound scripts (one line per delay or register write) is not an
    // error and would use up the lines: left out
    const size_t text = out.find_first_not_of(' ');
    if (text != std::string::npos)
        for (const char *trace : {"delay:", "set local reg", "setting local reg", "volume:", "marker", "pitchbend:"})
            if (out.compare(text, std::strlen(trace), trace) == 0) return;
    uint64_t h = 1469598103934665603ull;
    for (char ch : out) h = (h ^ static_cast<unsigned char>(ch)) * 1099511628211ull;
    h &= ~3ull;
    for (unsigned k = 0; k < 16; k++) {   // find or claim its slot, count it, print the first three
        std::atomic<uint64_t> &slot = g_seen[((h >> 2) + k) % kSeen];
        uint64_t seen = slot.load();
        if (seen == 0 && slot.compare_exchange_strong(seen, h)) seen = h;
        if ((seen & ~3ull) != h) continue;
        if ((seen & 3) == 3) return;
        slot.fetch_add(1);
        break;
    }
    ++g_lines;
    std::printf("Uncharted 3 sound: %s\n", out.c_str());
    std::fflush(stdout);
}

// push rbp; mov rbp,rsp; push rbx; sub rsp,0xd8; mov r10,rdi; test al,al; je +0x31; vmovaps [rbp-0xb0],xmm0
constexpr unsigned char kSite[] = {0x55, 0x48, 0x89, 0xe5, 0x53, 0x48, 0x81, 0xec, 0xd8, 0x00, 0x00, 0x00, 0x49, 0x89,
                                   0xfa, 0x84, 0xc0, 0x74, 0x31, 0xc5, 0xf8, 0x29, 0x85, 0x50, 0xff, 0xff, 0xff};
constexpr unsigned kPrologue = 5;   // push rbp; mov rbp,rsp; push rbx

// one printer's entry through a stub that prints the message, then runs the printer
bool route(unsigned char *image, uint64_t size, uint64_t at) {
    unsigned char *stub = stub_page_near(image, size);
    if (!stub) return false;
    unsigned n = 0;
    auto put = [&](std::initializer_list<unsigned char> b) { for (unsigned char ch : b) stub[n++] = ch; };
    // keep every argument register (the function is variadic: al and xmm0-7 too), stack aligned for the call
    put({0x50, 0x57, 0x56, 0x52, 0x51, 0x41, 0x50, 0x41, 0x51, 0x41, 0x52, 0x41, 0x53});   // push rax..r11 (9)
    put({0x48, 0x81, 0xec, 0x80, 0x00, 0x00, 0x00});                                     // sub rsp,0x80
    for (unsigned x = 0; x < 8; x++) put({0xf3, 0x0f, 0x7f, static_cast<unsigned char>(0x44 | (x << 3)), 0x24,
                                          static_cast<unsigned char>(x * 16)});           // movdqu [rsp+16x],xmmx
    put({0x48, 0xb8});                                                                   // mov rax, handler
    const uint64_t handler = reinterpret_cast<uint64_t>(&sound_error);
    std::memcpy(stub + n, &handler, 8);
    n += 8;
    put({0xff, 0xd0});                                                                   // call rax (rdi..r9 as given)
    for (unsigned x = 0; x < 8; x++) put({0xf3, 0x0f, 0x6f, static_cast<unsigned char>(0x44 | (x << 3)), 0x24,
                                          static_cast<unsigned char>(x * 16)});           // movdqu xmmx,[rsp+16x]
    put({0x48, 0x81, 0xc4, 0x80, 0x00, 0x00, 0x00});                                     // add rsp,0x80
    put({0x41, 0x5b, 0x41, 0x5a, 0x41, 0x59, 0x41, 0x58, 0x59, 0x5a, 0x5e, 0x5f, 0x58});   // pop r11..rax
    std::memcpy(stub + n, image + at, kPrologue);                                        // the prologue
    n += kPrologue;
    put({0xff, 0x25, 0, 0, 0, 0});                                                       // jmp [rip]: back
    const uint64_t back = reinterpret_cast<uint64_t>(image + at + kPrologue);
    std::memcpy(stub + n, &back, 8);
    return finish_stub(stub) && jump_to(image, at, kPrologue, stub);
}

// the effect limiter's "filtered out" branch: lea rax,[debug switch]; cmp byte [rax],0; je (skip the message)
constexpr unsigned char kEffSwitch[] = {0x48, 0x8d, 0x05, 0xa4, 0x93, 0x25, 0x01, 0x80, 0x38, 0x00, 0x0f, 0x84, 0xdf,
                                        0x00, 0x00, 0x00};
// lea rdi,[format]; xor r14d,r14d; lea rsi,[rbp-0xb0]; xor eax,eax; mov rdx,r15; call printf
constexpr unsigned char kEffPrint[] = {0x48, 0x8d, 0x3d, 0x4d, 0xec, 0xef, 0x00, 0x45, 0x31, 0xf6, 0x48, 0x8d, 0xb5,
                                       0x50, 0xff, 0xff, 0xff, 0x31, 0xc0, 0x4c, 0x89, 0xfa, 0xe8};
constexpr uint64_t kEffPrintAfterSwitch = 0xd2;   // the print's first byte, from the switch test's first byte

// the "filtered out" message always printed, through sound_error: the switch test's je becomes nops and the call goes
// to a stub that jumps to sound_error (the call is already a SysV call with the format and two strings)
bool route_eff_message(unsigned char *image, uint64_t size) {
    const uint64_t sw = find_unique(image, size, kEffSwitch, sizeof kEffSwitch);
    const uint64_t pr = find_unique(image, size, kEffPrint, sizeof kEffPrint);
    if (sw == kNotFound || pr == kNotFound || pr != sw + kEffPrintAfterSwitch) return false;
    unsigned char *stub = stub_page_near(image, size);
    if (!stub) return false;
    stub[0] = 0x48;   // mov rax, sound_error; jmp rax
    stub[1] = 0xb8;
    const uint64_t handler = reinterpret_cast<uint64_t>(&sound_error);
    std::memcpy(stub + 2, &handler, 8);
    stub[10] = 0xff;
    stub[11] = 0xe0;
    const uint64_t call = pr + sizeof kEffPrint - 1;
    const int64_t delta = static_cast<int64_t>(reinterpret_cast<uintptr_t>(stub)) -
                          static_cast<int64_t>(reinterpret_cast<uintptr_t>(image + call + 5));
    if (delta < INT32_MIN || delta > INT32_MAX || !finish_stub(stub)) return false;
    const int32_t rel = static_cast<int32_t>(delta);
    std::memcpy(image + call + 1, &rel, 4);
    std::memset(image + sw + 10, 0x90, 6);
    return true;
}

}  // namespace

// The sound system has two such printers with the same entry (0x210ae0 with 1069 callers, 0x210be0 with 25): both
// are routed, and only when there are one or two of them.
bool install_sound_errors_log(unsigned char *image, uint64_t size) {
    uint64_t sites[3];
    unsigned found = 0;
    for (uint64_t at = 0; at + sizeof(kSite) <= size && found < 3; at++)
        if (image[at] == kSite[0] && !std::memcmp(image + at, kSite, sizeof(kSite))) sites[found++] = at;
    if (found == 0 || found > 2) return false;
    unsigned routed = 0;
    for (unsigned i = 0; i < found; i++) routed += route(image, size, sites[i]) ? 1 : 0;
    if (!routed) return false;
    const bool eff = route_eff_message(image, size);
    std::printf("Uncharted 3: sound system error messages go to the log (%u printers, %#llx%s%s)\n", routed,
                static_cast<unsigned long long>(sites[0]), found > 1 ? " and the next" : "",
                eff ? "; effect limiter drops too" : "");
    std::fflush(stdout);
    return true;
}

}  // namespace u3fix
