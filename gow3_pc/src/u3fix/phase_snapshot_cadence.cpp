// phase_snapshot_cadence.cpp: cap dirty-triggered PhaseSnapshot sends to 30 Hz on high-FPS hosts.
#include "code_emit.h"
#include "u3fix_hook.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace u3fix {

bool should_throttle_phase_snapshot(int32_t now_tick, int32_t next_send_tick, uint8_t dirty_flag) {
    if (dirty_flag == 0 || next_send_tick == 0) return false;
    // Net ticks run at 300 Hz; next_send_tick is scheduled 90 ticks (0x5a) after the last send.
    // Suppress dirty-triggered resends while fewer than 10 ticks (1/30 s) have elapsed.
    constexpr uint32_t kKeepaliveTicks = 0x5au;
    constexpr int32_t kMinInterval30Hz = 10;
    const uint32_t last_sent = static_cast<uint32_t>(next_send_tick) - kKeepaliveTicks;
    const int32_t elapsed = static_cast<int32_t>(static_cast<uint32_t>(now_tick) - last_sent);
    return elapsed >= 0 && elapsed < kMinInterval30Hz;
}

namespace {

// NetController::Update prologue (first 6 bytes: push rbp; mov rbp, rsp; push r15).
constexpr unsigned char kNetControllerUpdate[] = {
    0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53,
    0x48, 0x81, 0xec, 0xe8, 0x01, 0x00, 0x00,
    0x49, 0x89, 0xf6,  // mov r14, rsi
    0x48, 0x89, 0xfb,  // mov rbx, rdi
    0x4c, 0x8d,        // lea r12, [rip + ...]
};

// At +0x9a: lea rdx, [rip + disp32]; mov r15d, [rdx + 0x214] (300 Hz network tick counter).
constexpr uint64_t kClockLoadOffset = 0x9a;
constexpr unsigned char kClockMovCheck[] = {0x44, 0x8b, 0xba, 0x14, 0x02, 0x00, 0x00};

const int32_t *g_net_tick_ptr = nullptr;

__attribute__((sysv_abi)) void phase_cadence_cb(CpuContext *ctx) {
    auto *controller = reinterpret_cast<unsigned char *>(ctx->rdi);
    if (!controller || !g_net_tick_ptr) return;
    int32_t next_send = 0;
    std::memcpy(&next_send, controller + 0x50, sizeof(next_send));
    const uint8_t dirty = controller[0x5c];
    if (should_throttle_phase_snapshot(*g_net_tick_ptr, next_send, dirty)) {
        controller[0x5c] = 0;
    }
}

}  // namespace

bool install_phase_snapshot_cadence(unsigned char *image, uint64_t size) {
    if (const char *env = std::getenv("GOW3_U3_PHASE_CADENCE"); env && env[0] == '0') return false;
    const uint64_t at = find_unique(image, size, kNetControllerUpdate, sizeof(kNetControllerUpdate));
    if (at == kNotFound || at + kClockLoadOffset + 14 > size) return false;

    const uint64_t clk_at = at + kClockLoadOffset;
    if (image[clk_at] != 0x48 || image[clk_at + 1] != 0x8d || image[clk_at + 2] != 0x15) return false;
    if (std::memcmp(image + clk_at + 7, kClockMovCheck, sizeof(kClockMovCheck)) != 0) return false;

    int32_t disp = 0;
    std::memcpy(&disp, image + clk_at + 3, sizeof(disp));
    const int64_t tick_off = static_cast<int64_t>(clk_at + 7) + disp + 0x214;
    if (tick_off < 0 || static_cast<uint64_t>(tick_off) + 4 > size) return false;
    g_net_tick_ptr = reinterpret_cast<const int32_t *>(image + tick_off);

    unsigned char *stub = stub_page_near(image, size);
    if (!stub) return false;

    StubBuilder sb(stub);
    sb.emit_context_call(&phase_cadence_cb);
    sb.emit_bytes(image + at, 6);
    sb.jmp_rel32(image + at + 6);

    if (!sb.ok() || !finish_stub(stub) || !jump_to(image, at, 6, stub)) return false;

    std::printf("Uncharted 3: PhaseSnapshot sends capped to 30 Hz (%#llx)\n",
                static_cast<unsigned long long>(at));
    std::fflush(stdout);
    return true;
}

}  // namespace u3fix
