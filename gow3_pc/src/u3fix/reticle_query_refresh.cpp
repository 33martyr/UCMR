// reticle_query_refresh.cpp: force fresh GPU reads on the reticle occlusion query every frame.
#include "code_emit.h"
#include "u3fix_hook.h"

#include <cstdio>
#include <cstring>

namespace u3fix {

int64_t ReticleQueryState::update(int64_t sample) {
    if (sample >= 0) {
        last_valid = sample;
        stale_frames = 0;
        return sample;
    }
    if (last_valid >= 0 && stale_frames < kMaxStaleFrames) {
        ++stale_frames;
        return last_valid;
    }
    last_valid = -1;
    stale_frames = 0;
    return sample;
}

namespace {

// Reticle occlusion query call site; +22 is `call rel32` to the query reader.
constexpr unsigned char kReticleQuerySite[] = {
    0xc5, 0xf2, 0x58, 0xc0,                                // vaddss xmm0, xmm1, xmm0
    0xc4, 0xc1, 0x7a, 0x11, 0x85, 0x0c, 0x01, 0x00, 0x00,  // vmovss [r13 + 0x10c], xmm0
    0x48, 0x8d, 0x3d, 0x9c, 0xb2, 0xf9, 0x00,              // lea rdi, [rip + ...]
    0x31, 0xf6,                                            // xor esi, esi
    0xe8, 0xa5, 0xef, 0x50, 0x00,                          // call query_reader
    0x49, 0x63, 0x45, 0x30, 0x48,                          // movsxd rax, [r13 + 0x30] ...
};

constexpr unsigned char kReaderPrologue[] = {
    0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53,
    0x48, 0x83, 0xec, 0x18, 0x48, 0x89, 0xfb, 0x4c, 0x8b, 0x63, 0x28, 0x4d, 0x85, 0xe4, 0x78,
};

constexpr uint64_t kCallOffset = 22;
constexpr size_t kCachedCountOffset = 0x28;

using QueryReaderFn = int64_t(__attribute__((sysv_abi)) *)(unsigned char *query, void *timestamp_out);
QueryReaderFn g_query_reader = nullptr;

__attribute__((sysv_abi)) int64_t refresh_reticle_query(unsigned char *query, void *timestamp_out) {
    if (!query || !g_query_reader) return -1;
    // The reader short-circuits whenever [query + 0x28] >= 0; clear it to poll the latest GPU result.
    const int64_t pending = -1;
    std::memcpy(query + kCachedCountOffset, &pending, sizeof(pending));
    const int64_t fresh = g_query_reader(query, timestamp_out);
    thread_local ReticleQueryState state{};
    return state.update(fresh);
}

}  // namespace

bool install_reticle_query_refresh(unsigned char *image, uint64_t size) {
    const uint64_t at = find_unique(image, size, kReticleQuerySite, sizeof(kReticleQuerySite));
    if (at == kNotFound) return false;

    unsigned char *reader = decode_rel32_target(image, at + kCallOffset);
    if (reader < image || reader + sizeof(kReaderPrologue) > image + size) return false;
    if (std::memcmp(reader, kReaderPrologue, sizeof(kReaderPrologue)) != 0) return false;

    g_query_reader = reinterpret_cast<QueryReaderFn>(reader);

    unsigned char *stub = stub_page_near(image, size);
    if (!stub) return false;

    StubBuilder sb(stub);
    sb.emit_abs_jump(reinterpret_cast<const void *>(&refresh_reticle_query));
    if (!sb.ok() || !finish_stub(stub) || !patch_call_rel32(image, at + kCallOffset, stub)) return false;

    std::printf("Uncharted 3: reticle occlusion query refreshes every frame (%#llx)\n",
                static_cast<unsigned long long>(at + kCallOffset));
    std::fflush(stdout);
    return true;
}

}  // namespace u3fix
