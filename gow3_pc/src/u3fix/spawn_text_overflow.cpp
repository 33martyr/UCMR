// spawn_text_overflow.cpp: avoid stack buffer overflow when formatting localized teammate spawn prompts.
#include "code_emit.h"
#include "u3fix_hook.h"

#include <cstdio>
#include <cstring>

namespace u3fix {

size_t copy_utf8_truncated(char *dst, size_t dst_cap, const char *src) {
    if (!dst || dst_cap == 0) return 0;
    if (!src) {
        dst[0] = '\0';
        return 0;
    }
    const size_t max_bytes = dst_cap - 1;
    size_t len = 0;
    while (len < max_bytes && src[len] != '\0') ++len;

    // Back up out of any trailing incomplete UTF-8 multibyte sequence when truncated.
    if (src[len] != '\0' && len > 0) {
        size_t start = len;
        while (start > 0 && (static_cast<unsigned char>(src[start]) & 0xc0u) == 0x80u) --start;
        // If src[len] is a continuation byte (10xxxxxx), drop the cut lead byte + its tail.
        if ((static_cast<unsigned char>(src[len]) & 0xc0u) == 0x80u) {
            len = start;
        }
    }

    if (len > 0) std::memcpy(dst, src, len);
    dst[len] = '\0';
    return len;
}

namespace {

// sprintf([rbp - 0x70], fmt, name) writing into a 64-byte stack buffer directly below the stack canary.
constexpr unsigned char kSprintfCall[] = {
    0xe8, 0x65, 0xab, 0xc9, 0x00,        // call sprintf
    0xbf, 0x7d, 0x06, 0x9a, 0x3b,        // mov edi, 0x3b9a067d
    0xe8, 0xbb, 0x06, 0xaf, 0x00, 0x48,  // call ...
};

// strncpy([rbx + 0x25f0], [rbp - 0x70], 128) copying the formatted prompt into the 128-byte HUD buffer.
constexpr unsigned char kStrncpyCall[] = {
    0xe8, 0x4f, 0xa1, 0xc9, 0x00,                    // call strncpy
    0xc6, 0x83, 0x6f, 0x26, 0x00, 0x00, 0x00,        // mov byte ptr [rbx + 0x266f], 0
    0xc7, 0x83, 0x74, 0x26,                          // mov dword ptr [rbx + 0x2674], ...
};

constexpr size_t kStackBufCapacity = 64;

struct SpawnStage {
    const char *stack_buf = nullptr;
    bool valid = false;
    char full_text[256] = {};
};

thread_local SpawnStage t_stage{};

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-nonliteral"
#pragma GCC diagnostic ignored "-Wformat-security"
#endif
__attribute__((sysv_abi)) int safe_spawn_sprintf(char *dst, const char *fmt, const char *arg) {
    if (!dst || !fmt) return 0;
    const char *safe_arg = arg ? arg : "";
    const int n = std::snprintf(t_stage.full_text, sizeof(t_stage.full_text), fmt, safe_arg);
    t_stage.full_text[sizeof(t_stage.full_text) - 1] = '\0';
    t_stage.stack_buf = dst;
    t_stage.valid = true;
    copy_utf8_truncated(dst, kStackBufCapacity, t_stage.full_text);
    return n < 0 ? 0 : n;
}
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

__attribute__((sysv_abi)) char *safe_spawn_strncpy(char *dst, const char *src, size_t n) {
    if (!dst || n == 0) return dst;
    const char *effective = src;
    if (t_stage.valid && src == t_stage.stack_buf) {
        effective = t_stage.full_text;
        t_stage.valid = false;
        t_stage.stack_buf = nullptr;
    }
    if (!effective) {
        std::memset(dst, 0, n);
        return dst;
    }
    const size_t copied = copy_utf8_truncated(dst, n, effective);
    if (copied < n) std::memset(dst + copied, 0, n - copied);
    return dst;
}

}  // namespace

bool install_spawn_text_overflow(unsigned char *image, uint64_t size) {
    const uint64_t sp_at = find_unique(image, size, kSprintfCall, sizeof(kSprintfCall));
    const uint64_t cp_at = find_unique(image, size, kStrncpyCall, sizeof(kStrncpyCall));
    if (sp_at == kNotFound || cp_at == kNotFound) return false;

    unsigned char *stub = stub_page_near(image, size);
    if (!stub) return false;

    StubBuilder sb(stub);
    unsigned char *sp_relay = sb.cursor();
    sb.emit_abs_jump(reinterpret_cast<const void *>(&safe_spawn_sprintf));
    unsigned char *cp_relay = sb.cursor();
    sb.emit_abs_jump(reinterpret_cast<const void *>(&safe_spawn_strncpy));

    if (!sb.ok() || !finish_stub(stub)) return false;
    if (!patch_call_rel32(image, sp_at, sp_relay) || !patch_call_rel32(image, cp_at, cp_relay)) return false;

    std::printf("Uncharted 3: guarded teammate spawn prompt buffer (%#llx, %#llx)\n",
                static_cast<unsigned long long>(sp_at), static_cast<unsigned long long>(cp_at));
    std::fflush(stdout);
    return true;
}

}  // namespace u3fix
