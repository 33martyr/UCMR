// Uncharted 3 1.02: skip game-object collision probe when the object has no probe sub-object.
//
// In Sanctuary matches (and any map with an object carrying collision entries at +0x138 without a
// probe object at +0x148), the shared vtable collision probe loads [rbx+0x148] and immediately
// dereferences its vtable without a null check, crashing every player in the match simultaneously.
// Guard the dereference and jump to the function's epilogue when [rbx+0x148] is null.
// GOW3_U3_COLLISION_PROBE_GUARD=0 disables this fix.
#include "u3fix.h"
#include "u3fix_hook.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace u3fix {

namespace {

// mov rdi,[rbx+0x148]; mov rax,[rdi]; lea r8,[rbx+0x2f8]
constexpr unsigned char kSite[] = {
    0x48, 0x8b, 0xbb, 0x48, 0x01, 0x00, 0x00, 0x48, 0x8b, 0x07, 0x4c, 0x8d, 0x83, 0xf8, 0x02, 0x00};
constexpr unsigned kReplaced = 10;
constexpr uint64_t kEpilogueDelta = 0x7b;
// Canary check at the function epilogue (0x10b3bf3)
constexpr unsigned char kEpilogueCheck[] = {
    0x49, 0x8b, 0x06, 0x48, 0x3b, 0x84, 0x24, 0xb8, 0x01};

std::atomic<uint64_t> g_skips{0};
static_assert(sizeof(std::atomic<uint64_t>) == 8 && std::atomic<uint64_t>::is_always_lock_free);

}  // namespace

bool install_collision_probe_guard(unsigned char *image, uint64_t size) {
    const char *env = std::getenv("GOW3_U3_COLLISION_PROBE_GUARD");
    if (env && env[0] == '0') return false;
    const uint64_t at = find_unique(image, size, kSite, sizeof(kSite));
    if (at == kNotFound) return false;
    const uint64_t epilogue = at + kEpilogueDelta;
    if (epilogue + sizeof(kEpilogueCheck) > size ||
        std::memcmp(image + epilogue, kEpilogueCheck, sizeof(kEpilogueCheck)) != 0) {
        return false;
    }

    unsigned char *stub = stub_page_near(image, size);
    if (!stub) return false;

    static constexpr unsigned char kHead[] = {
        0x48, 0x8b, 0xbb, 0x48, 0x01, 0x00, 0x00,   // mov rdi,[rbx+0x148]
        0x48, 0x85, 0xff,                           // test rdi,rdi
        0x74, 0x11,                                 // jz skip (+17)
        0x48, 0x8b, 0x07,                           // mov rax,[rdi]
        0xff, 0x25, 0x00, 0x00, 0x00, 0x00};        // jmp [rip+0] -> resume

    unsigned n = 0;
    std::memcpy(stub + n, kHead, sizeof(kHead));
    n += sizeof(kHead);
    const uint64_t resume = reinterpret_cast<uint64_t>(image + at + kReplaced);
    std::memcpy(stub + n, &resume, 8);
    n += 8;

    const uint64_t count_addr = reinterpret_cast<uint64_t>(&g_skips);
    stub[n++] = 0x48;
    stub[n++] = 0xb8;
    std::memcpy(stub + n, &count_addr, 8);
    n += 8;
    stub[n++] = 0xf0;
    stub[n++] = 0x48;
    stub[n++] = 0xff;
    stub[n++] = 0x00;   // lock inc qword [rax]
    const unsigned char jmp_out[] = {0xff, 0x25, 0x00, 0x00, 0x00, 0x00};
    std::memcpy(stub + n, jmp_out, sizeof(jmp_out));
    n += sizeof(jmp_out);
    const uint64_t out = reinterpret_cast<uint64_t>(image + epilogue);
    std::memcpy(stub + n, &out, 8);

    if (!finish_stub(stub) || !jump_to(image, at, kReplaced, stub)) return false;
    std::printf("Uncharted 3: collision probe guards null probe sub-object (%#llx, "
                "GOW3_U3_COLLISION_PROBE_GUARD=0: off)\n",
                static_cast<unsigned long long>(at));
    std::fflush(stdout);
    return true;
}

}  // namespace u3fix
