// netchar_pin.cpp: pin NetCharacter process objects so heap compaction cannot relocate them mid-use.
#include "code_emit.h"
#include "u3fix_hook.h"

#include <cstdio>

namespace u3fix {

namespace {

// NetCharacter::Init prologue (first 6 bytes: push rbp; mov rbp, rsp; push r15).
constexpr unsigned char kNetCharInitPrologue[] = {
    0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48,
    0x81, 0xe4, 0xe0, 0xff, 0xff, 0xff, 0x48, 0x81, 0xec, 0xc0, 0x22, 0x00, 0x00, 0x49,
};

constexpr int32_t kPinFlagOffset = 0x42;
constexpr uint8_t kPinFlagBit = 0x02;

}  // namespace

bool install_netchar_pin(unsigned char *image, uint64_t size) {
    const uint64_t at = find_unique(image, size, kNetCharInitPrologue, sizeof(kNetCharInitPrologue));
    if (at == kNotFound) return false;

    unsigned char *stub = stub_page_near(image, size);
    if (!stub) return false;

    StubBuilder sb(stub);
    sb.test_rr(Reg::Rdi, Reg::Rdi);
    const size_t skip = sb.emit_jz_short_placeholder();
    sb.or_mem8_disp32_imm8(Reg::Rdi, kPinFlagOffset, kPinFlagBit);
    sb.patch_short_branch(skip);
    sb.emit_bytes(image + at, 6);
    sb.jmp_rel32(image + at + 6);

    if (!sb.ok() || !finish_stub(stub) || !jump_to(image, at, 6, stub)) return false;

    std::printf("Uncharted 3: NetCharacter pinned against heap compaction (%#llx)\n",
                static_cast<unsigned long long>(at));
    std::fflush(stdout);
    return true;
}

}  // namespace u3fix
