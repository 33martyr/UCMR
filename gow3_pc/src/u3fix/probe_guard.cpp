// Uncharted 3 1.02, 6 Dec 2026: the collision probe skips an object without a probe part.
//
// A virtual function shared by many game-object classes builds a probe request on its stack and hands it to the
// object's probe part (the pointer at object +0x148) through two of the part's virtual functions. It never tests that
// pointer, although the game's own relocation code treats a missing part as normal: an object without one made the game
// fault (a Sanctuary match). When the pointer is null the function now leaves through its own "probe found nothing"
// exit (stack check, epilogue, return) without calling anything; with a part everything runs as before.
//
// Diagnostic for the cause: each skip is counted; the first skip of each class prints its vtable (as an image offset)
// and the object, then a count at most once a minute while skips go on. With that class the level's object can be
// compared with its PS3 data, in case the converted level lost what creates the part.
//
// Found by its bytes; the exit is checked by its bytes too. UNCHARTED_U3_PROBE_GUARD=0 leaves it alone.
#include "u3fix.h"
#include "u3fix_hook.h"

#include <cstdio>
#include <cstring>
#include <mutex>

namespace u3fix {

namespace {

// mov rdi,[rbx+0x148]; mov rax,[rdi]; lea r8,[rbx+0x2f8]
constexpr unsigned char kSite[] = {0x48, 0x8b, 0xbb, 0x48, 0x01, 0x00, 0x00, 0x48, 0x8b,
                                   0x07, 0x4c, 0x8d, 0x83, 0xf8, 0x02, 0x00, 0x00};
constexpr unsigned kReplaced = 10;   // the two loads
// the exit: mov rax,[r14]; cmp rax,[rsp+0x1b8]; jne +9; lea rsp,[rbp-0x10]; pop rbx; pop r14; pop rbp; ret
constexpr unsigned char kExit[] = {0x49, 0x8b, 0x06, 0x48, 0x3b, 0x84, 0x24, 0xb8, 0x01, 0x00, 0x00,
                                   0x75, 0x09, 0x48, 0x8d, 0x65, 0xf0, 0x5b, 0x41, 0x5e, 0x5d, 0xc3};
constexpr uint64_t kExitFromSite = 0x7b;

const unsigned char *g_image = nullptr;
EventCount g_skips;
std::mutex g_lock;
constexpr unsigned kClasses = 64;
uint64_t g_classes[kClasses];   // vtables already reported
unsigned g_class_count = 0;

__attribute__((sysv_abi)) void probe_skipped(const unsigned char *object) {
    bool line_due = false;
    const uint64_t total = g_skips.add(&line_due);
    uint64_t vtable;
    std::memcpy(&vtable, object, 8);
    bool first = false;
    {
        std::lock_guard<std::mutex> hold(g_lock);
        bool seen = false;
        for (unsigned i = 0; i < g_class_count && !seen; i++) seen = g_classes[i] == vtable;
        if (!seen && g_class_count < kClasses) {
            g_classes[g_class_count++] = vtable;
            first = true;
        }
    }
    if (first)
        std::printf("Uncharted 3: collision probe skipped an object without a probe part (class vtable image+%#llx, "
                    "object %p)\n",
                    static_cast<unsigned long long>(vtable - reinterpret_cast<uint64_t>(g_image)),
                    static_cast<const void *>(object));
    if (line_due)
        std::printf("Uncharted 3: collision probe skips so far: %llu\n", static_cast<unsigned long long>(total));
    if (first || line_due) std::fflush(stdout);
}

}  // namespace

uint64_t probe_skips() { return g_skips.total.load(std::memory_order_relaxed); }

bool install_probe_guard(unsigned char *image, uint64_t size) {
    const uint64_t at = find_unique(image, size, kSite, sizeof kSite);
    if (at == kNotFound) return false;
    if (at + kExitFromSite + sizeof kExit > size || std::memcmp(image + at + kExitFromSite, kExit, sizeof kExit) != 0) {
        bytes_differ("collision probe guard");
        return false;
    }
    if (switched_off("UNCHARTED_U3_PROBE_GUARD")) return false;
    g_image = image;
    // the skip: the counting call, then the function's exit
    const unsigned char *skip = call_stub(image, size, {0x48, 0x89, 0xdf} /* mov rdi,rbx */,
                                          reinterpret_cast<uint64_t>(&probe_skipped), nullptr, 0, at + kExitFromSite);
    unsigned char *stub = skip ? stub_page_near(image, size) : nullptr;
    if (!stub) return false;
    const unsigned char code[] = {
        0x48, 0x8b, 0xbb, 0x48, 0x01, 0x00, 0x00,   // mov rdi,[rbx+0x148]
        0x48, 0x85, 0xff,                           // test rdi,rdi
        0x74, 0x11,                                 // jz skip
        0x48, 0x8b, 0x07,                           // mov rax,[rdi]
        0xff, 0x25, 0, 0, 0, 0,                     // jmp [rip]: back to the site's next instruction
    };
    unsigned n = 0;
    std::memcpy(stub, code, sizeof code), n += sizeof code;
    const uint64_t back = reinterpret_cast<uint64_t>(image + at + kReplaced);
    std::memcpy(stub + n, &back, 8), n += 8;
    const unsigned char jmp[] = {0xff, 0x25, 0, 0, 0, 0};   // skip: jmp [rip] to the counting stub
    std::memcpy(stub + n, jmp, sizeof jmp), n += sizeof jmp;
    const uint64_t to = reinterpret_cast<uint64_t>(skip);
    std::memcpy(stub + n, &to, 8);
    if (!finish_stub(stub) || !jump_to(image, at, kReplaced, stub)) return false;
    std::printf("Uncharted 3: the collision probe skips an object without a probe part (%#llx)\n",
                static_cast<unsigned long long>(at));
    std::fflush(stdout);
    return true;
}

}  // namespace u3fix
