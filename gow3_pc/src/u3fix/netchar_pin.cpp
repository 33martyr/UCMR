// Uncharted 3 1.02: pin NetCharacter processes against process-heap compaction relocation.
//
// Process-heap compaction skips processes with bit 0x02 set at +0x42. Relocating a NetCharacter
// during multiplayer/co-op matches can leave its body pointer pointing to moved memory and fault
// at 0x10bcf88. Setting bit 0x02 on NetCharacter::Init keeps the few active remote players pinned
// in place. GOW3_U3_NETCHAR_PIN=0 disables this fix.
#include "u3fix.h"
#include "u3fix_hook.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace u3fix {

namespace {

// NetCharacter::Init prologue (0x68fbe0): push rbp; mov rbp,rsp; push r15..rbx; and rsp,-32; sub rsp,0x22c0
constexpr unsigned char kSite[] = {
    0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48,
    0x81, 0xe4, 0xe0, 0xff, 0xff, 0xff, 0x48, 0x81, 0xec, 0xc0, 0x22, 0x00, 0x00, 0x49};
constexpr unsigned kReplaced = 6;

}  // namespace

bool install_netchar_pin(unsigned char *image, uint64_t size) {
    const char *env = std::getenv("GOW3_U3_NETCHAR_PIN");
    if (env && env[0] == '0') return false;
    const uint64_t at = find_unique(image, size, kSite, sizeof(kSite));
    if (at == kNotFound) return false;

    unsigned char *stub = stub_page_near(image, size);
    if (!stub) return false;

    static constexpr unsigned char kPin[] = {
        0x48, 0x85, 0xff,         // test rdi, rdi
        0x74, 0x04,               // jz +4
        0x80, 0x4f, 0x42, 0x02};  // or byte ptr [rdi+0x42], 0x02
    static constexpr unsigned char kJmp[] = {0xff, 0x25, 0x00, 0x00, 0x00, 0x00};

    unsigned n = 0;
    std::memcpy(stub + n, kPin, sizeof(kPin));
    n += sizeof(kPin);
    std::memcpy(stub + n, kSite, kReplaced);
    n += kReplaced;
    std::memcpy(stub + n, kJmp, sizeof(kJmp));
    n += sizeof(kJmp);
    const uint64_t resume = reinterpret_cast<uint64_t>(image + at + kReplaced);
    std::memcpy(stub + n, &resume, 8);

    if (!finish_stub(stub) || !jump_to(image, at, kReplaced, stub)) return false;
    std::printf("Uncharted 3: NetCharacter processes pinned against heap compaction (%#llx, "
                "GOW3_U3_NETCHAR_PIN=0: off)\n",
                static_cast<unsigned long long>(at));
    std::fflush(stdout);
    return true;
}

}  // namespace u3fix
