// Uncharted 3 1.02: cap NetController PhaseSnapshot sends to 30 Hz (10 ticks of the 300 Hz net clock).
//
// On London Underground's moving train, seven NetController objects emit unreliable PhaseSnapshot
// events (0x8f) on every frame while their phase changes. Above ~84 FPS on a PC host, those
// unreliable snapshots exceed the 0x2580-bit packet budget before reliable events (respawns, scores,
// late-join GameSetup) can be written, starving respawns for minutes. Holding dirty snaps until
// at least 10 ticks (1/30 s) have elapsed matches PS3's wire rate while leaving <= 30 FPS unchanged.
// GOW3_U3_PHASE_CADENCE=0 disables this fix.
#include "u3fix.h"
#include "u3fix_hook.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace u3fix {

namespace {

// NetController::Update prologue (0x6a56d0)
constexpr unsigned char kSite[] = {
    0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48,
    0x81, 0xec, 0xe8, 0x01, 0x00, 0x00, 0x49, 0x89, 0xf6, 0x48, 0x89, 0xfb, 0x4c, 0x8d};
constexpr unsigned kReplaced = 6;
// At +0x9a inside the same function: lea rdx, [rip+disp32]; mov r15d, [rdx+0x214]
constexpr uint64_t kClockRefOffset = 0x9a;
constexpr unsigned char kClockLoadCheck[] = {0x44, 0x8b, 0xba, 0x14, 0x02, 0x00, 0x00};

constexpr uint32_t kNextSendOffset = 0x50;
constexpr uint32_t kDirtyOffset = 0x5c;
constexpr int32_t kStillTicks = 0x5a;
constexpr int32_t kPs3FrameTicks = 10;

const volatile int32_t *g_net_ticks = nullptr;
std::atomic<uint64_t> g_held{0};

__attribute__((sysv_abi)) void throttle_phase_snapshot(unsigned char *controller) {
    if (!controller || !g_net_ticks || controller[kDirtyOffset] == 0) return;
    int32_t next_send = 0;
    std::memcpy(&next_send, controller + kNextSendOffset, 4);
    const int32_t now = *g_net_ticks;
    const int32_t since = now - (next_send - kStillTicks);
    if (since < 0 || since >= kPs3FrameTicks) return;
    controller[kDirtyOffset] = 0;
    g_held.fetch_add(1, std::memory_order_relaxed);
}

}  // namespace

bool install_phase_snapshot_cadence(unsigned char *image, uint64_t size) {
    const char *env = std::getenv("GOW3_U3_PHASE_CADENCE");
    if (env && env[0] == '0') return false;
    const uint64_t at = find_unique(image, size, kSite, sizeof(kSite));
    if (at == kNotFound) return false;

    const uint64_t ref = at + kClockRefOffset;
    if (ref + 14 > size || image[ref] != 0x48 || image[ref + 1] != 0x8d || image[ref + 2] != 0x15 ||
        std::memcmp(image + ref + 7, kClockLoadCheck, sizeof(kClockLoadCheck)) != 0) {
        return false;
    }
    int32_t disp = 0;
    std::memcpy(&disp, image + ref + 3, 4);
    const int64_t clock_base = static_cast<int64_t>(ref + 7) + disp;
    if (clock_base < 0 || static_cast<uint64_t>(clock_base) + 0x218 > size) return false;

    unsigned char *stub = stub_page_near(image, size);
    if (!stub) return false;
    g_net_ticks = reinterpret_cast<const volatile int32_t *>(image + clock_base + 0x214);

    // Entry rsp is 8 mod 16: 6 pushes (48 bytes) + sub rsp, 0x88 (136 bytes) = 184 -> rsp 16-byte aligned.
    static constexpr unsigned char kSave[] = {
        0x57, 0x56, 0x52, 0x51, 0x41, 0x50, 0x41, 0x51,
        0x48, 0x81, 0xec, 0x88, 0x00, 0x00, 0x00,
        0xc5, 0xf8, 0x11, 0x04, 0x24, 0xc5, 0xf8, 0x11, 0x4c, 0x24, 0x10,
        0xc5, 0xf8, 0x11, 0x54, 0x24, 0x20, 0xc5, 0xf8, 0x11, 0x5c, 0x24, 0x30,
        0xc5, 0xf8, 0x11, 0x64, 0x24, 0x40, 0xc5, 0xf8, 0x11, 0x6c, 0x24, 0x50,
        0xc5, 0xf8, 0x11, 0x74, 0x24, 0x60, 0xc5, 0xf8, 0x11, 0x7c, 0x24, 0x70};
    static constexpr unsigned char kCall[] = {
        0xff, 0x15, 0x02, 0x00, 0x00, 0x00, 0xeb, 0x08};
    static constexpr unsigned char kRestore[] = {
        0xc5, 0xf8, 0x10, 0x04, 0x24, 0xc5, 0xf8, 0x10, 0x4c, 0x24, 0x10,
        0xc5, 0xf8, 0x10, 0x54, 0x24, 0x20, 0xc5, 0xf8, 0x10, 0x5c, 0x24, 0x30,
        0xc5, 0xf8, 0x10, 0x64, 0x24, 0x40, 0xc5, 0xf8, 0x10, 0x6c, 0x24, 0x50,
        0xc5, 0xf8, 0x10, 0x74, 0x24, 0x60, 0xc5, 0xf8, 0x10, 0x7c, 0x24, 0x70,
        0x48, 0x81, 0xc4, 0x88, 0x00, 0x00, 0x00,
        0x41, 0x59, 0x41, 0x58, 0x59, 0x5a, 0x5e, 0x5f};
    static constexpr unsigned char kJmp[] = {0xff, 0x25, 0x00, 0x00, 0x00, 0x00};

    unsigned n = 0;
    std::memcpy(stub + n, kSave, sizeof(kSave));
    n += sizeof(kSave);
    std::memcpy(stub + n, kCall, sizeof(kCall));
    n += sizeof(kCall);
    const uint64_t fn = reinterpret_cast<uint64_t>(&throttle_phase_snapshot);
    std::memcpy(stub + n, &fn, 8);
    n += 8;
    std::memcpy(stub + n, kRestore, sizeof(kRestore));
    n += sizeof(kRestore);
    std::memcpy(stub + n, kSite, kReplaced);
    n += kReplaced;
    std::memcpy(stub + n, kJmp, sizeof(kJmp));
    n += sizeof(kJmp);
    const uint64_t resume = reinterpret_cast<uint64_t>(image + at + kReplaced);
    std::memcpy(stub + n, &resume, 8);

    if (!finish_stub(stub) || !jump_to(image, at, kReplaced, stub)) return false;
    std::printf("Uncharted 3: PhaseSnapshot sends capped to 30 Hz (%#llx, "
                "GOW3_U3_PHASE_CADENCE=0: off)\n",
                static_cast<unsigned long long>(at));
    std::fflush(stdout);
    return true;
}

}  // namespace u3fix
