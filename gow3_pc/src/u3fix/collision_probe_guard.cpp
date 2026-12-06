// collision_probe_guard.cpp: guard against a null probe sub-object in the game-object collision probe.
#include "code_emit.h"
#include "u3fix_hook.h"

#include <cstdio>
#include <cstring>

namespace u3fix {

namespace {

// Loads [rbx + 0x148] into rdi and immediately dereferences [rdi] without checking for null.
constexpr unsigned char kProbeDeref[] = {
    0x48, 0x8b, 0xbb, 0x48, 0x01, 0x00, 0x00,  // mov rdi, [rbx + 0x148]
    0x48, 0x8b, 0x07,                          // mov rax, [rdi]
    0x4c, 0x8d, 0x83, 0xf8, 0x02, 0x00,        // lea r8, [rbx + 0x2f8]
};

constexpr uint64_t kEpilogueDelta = 0x7b;
constexpr unsigned char kEpilogueCheck[] = {
    0x49, 0x8b, 0x06,                          // mov rax, [r14]
    0x48, 0x3b, 0x84, 0x24, 0xb8, 0x01,        // cmp rax, [rsp + 0x1b8]
};

}  // namespace

bool install_collision_probe_guard(unsigned char *image, uint64_t size) {
    const uint64_t at = find_unique(image, size, kProbeDeref, sizeof(kProbeDeref));
    if (at == kNotFound || at + kEpilogueDelta + sizeof(kEpilogueCheck) > size) return false;
    if (std::memcmp(image + at + kEpilogueDelta, kEpilogueCheck, sizeof(kEpilogueCheck)) != 0) return false;

    unsigned char *stub = stub_page_near(image, size);
    if (!stub) return false;

    StubBuilder sb(stub);
    sb.mov_load_mem_disp32(Reg::Rdi, Reg::Rbx, 0x148);
    sb.test_rr(Reg::Rdi, Reg::Rdi);
    sb.jz_rel32(image + at + kEpilogueDelta);
    sb.mov_load_mem_disp32(Reg::Rax, Reg::Rdi, 0);
    sb.jmp_rel32(image + at + 10);

    if (!sb.ok() || !finish_stub(stub) || !jump_to(image, at, 10, stub)) return false;

    std::printf("Uncharted 3: guarded null collision probe sub-object (%#llx)\n",
                static_cast<unsigned long long>(at));
    std::fflush(stdout);
    return true;
}

}  // namespace u3fix
