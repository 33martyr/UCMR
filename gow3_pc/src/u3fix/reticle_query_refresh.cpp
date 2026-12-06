// Uncharted 3 1.02: re-read the reticle occlusion query every frame instead of latching its first answer.
//
// The occlusion query reader caches its count at query+0x28 (and frame at +0x30) and only polls the
// GPU query buffer when +0x28 is negative. Nothing resets +0x28 after initialization, so once the
// first query returns 0 at spawn the reticle check stays stuck at 0 for the whole session.
// Intercept the aiming update's call to the query reader, reset +0x28 to -1 before polling, retain
// the latest completed result across up to 30 late frames, and return the reader's result for it.
// GOW3_U3_RETICLE_REFRESH=0 disables this fix.
#include "u3fix.h"
#include "u3fix_hook.h"

#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace u3fix {

namespace {

// vaddsd ...; vmovss [r13+0x10c],xmm0; lea rdi,[rip+query]; xor esi,esi; call reader; movsxd rax,[r13+0x30]
constexpr unsigned char kSite[] = {
    0xc5, 0xf2, 0x58, 0xc0, 0xc4, 0xc1, 0x7a, 0x11, 0x85, 0x0c, 0x01, 0x00, 0x00, 0x48, 0x8d, 0x3d,
    0x9c, 0xb2, 0xf9, 0x00, 0x31, 0xf6, 0xe8, 0xa5, 0xef, 0x50, 0x00, 0x49, 0x63, 0x45, 0x30, 0x48};
constexpr unsigned kCallOffset = 22;

// Query reader prologue checking cached count at [rbx+0x28] < 0
constexpr unsigned char kReaderCheck[] = {
    0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48,
    0x83, 0xec, 0x18, 0x48, 0x89, 0xfb, 0x4c, 0x8b, 0x63, 0x28, 0x4d, 0x85, 0xe4, 0x78};

using ReaderFn = uint32_t(__attribute__((sysv_abi)) *)(void *, void *);
ReaderFn g_reader = nullptr;

__attribute__((sysv_abi)) uint32_t refresh_reticle_query(void *query, void *arg) {
    static int64_t kept = 0;
    static int64_t kept_frame = 0;
    static unsigned late = 0;
    if (!query || !g_reader) return 0;
    auto *const bytes = static_cast<unsigned char *>(query);
    auto *const count = reinterpret_cast<volatile int64_t *>(bytes + 0x28);
    auto *const frame = reinterpret_cast<volatile int64_t *>(bytes + 0x30);
    *count = -1;
    (void)g_reader(query, arg);
    const int64_t cur_count = *count;
    const int64_t cur_frame = *frame;
    if (cur_count >= 0 && cur_frame > kept_frame) {
        kept = cur_count;
        kept_frame = cur_frame;
        late = 0;
    } else if (++late >= 30u) {
        kept = 0;
    }
    *count = kept;
    *frame = kept_frame;
    return g_reader(query, arg);
}

}  // namespace

bool install_reticle_query_refresh(unsigned char *image, uint64_t size) {
    const char *env = std::getenv("GOW3_U3_RETICLE_REFRESH");
    if (env && env[0] == '0') return false;
    const uint64_t at = find_unique(image, size, kSite, sizeof(kSite));
    if (at == kNotFound) return false;
    const uint64_t call_at = at + kCallOffset;
    int32_t disp = 0;
    std::memcpy(&disp, image + call_at + 1, 4);
    const int64_t reader_signed = static_cast<int64_t>(call_at + 5) + disp;
    if (reader_signed < 0 || static_cast<uint64_t>(reader_signed) + sizeof(kReaderCheck) > size) return false;
    const uint64_t reader_off = static_cast<uint64_t>(reader_signed);
    if (std::memcmp(image + reader_off, kReaderCheck, sizeof(kReaderCheck)) != 0) return false;

    unsigned char *stub = stub_page_near(image, size);
    if (!stub) return false;
    const int64_t delta = reinterpret_cast<int64_t>(stub) - reinterpret_cast<int64_t>(image + call_at + 5);
    if (delta < INT32_MIN || delta > INT32_MAX) return false;

    g_reader = reinterpret_cast<ReaderFn>(image + reader_off);
    const unsigned char jmp[] = {0xff, 0x25, 0x00, 0x00, 0x00, 0x00};
    const uint64_t target = reinterpret_cast<uint64_t>(&refresh_reticle_query);
    std::memcpy(stub, jmp, sizeof(jmp));
    std::memcpy(stub + sizeof(jmp), &target, 8);
    if (!finish_stub(stub)) return false;

    const int32_t rel = static_cast<int32_t>(delta);
    std::memcpy(image + call_at + 1, &rel, 4);
    std::printf("Uncharted 3: reticle occlusion query re-reads every frame (%#llx -> %#llx, "
                "GOW3_U3_RETICLE_REFRESH=0: off)\n",
                static_cast<unsigned long long>(call_at), static_cast<unsigned long long>(reader_off));
    std::fflush(stdout);
    return true;
}

}  // namespace u3fix
