// Uncharted 3 1.02: skip SolveWeaponIk on a non-finite final locator instead of triggering int 0x41.
//
// PS4 1.02 added an IsFinite(finalLocator) assert inside SolveWeaponIk that traps with int 0x41
// (stopping the game in co-op Airport and Yemen Arena). Leaving the joint untouched and jumping to
// the solver's normal epilogue matches the plugin's own weight <= 0 exit without writing NaNs.
// GOW3_U3_WEAPON_IK_GUARD=0 disables this fix.
#include "u3fix.h"
#include "u3fix_hook.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace u3fix {

namespace {

// Assert handler block at 0xfe2430 (0x59 bytes, reached only when finalLocator is non-finite)
constexpr unsigned char kSite[] = {
    0x48, 0x8b, 0x05, 0x81, 0x03, 0xc1, 0x00, 0x48, 0x85, 0xc0, 0x74, 0x4b, 0x48, 0x8d, 0x3d, 0x8b,
    0xb2, 0x4b};
constexpr uint64_t kEpilogueDelta = 0x13f3;
// Epilogue canary check at 0xfe3823
constexpr unsigned char kEpilogueCheck[] = {
    0x48, 0x8d, 0x05, 0xfe, 0x38, 0x70, 0x00, 0x48, 0x8b, 0x00, 0x48, 0x3b, 0x45, 0xd0, 0x75, 0x12};

std::atomic<uint64_t> g_skipped{0};
static_assert(sizeof(std::atomic<uint64_t>) == 8 && std::atomic<uint64_t>::is_always_lock_free);

}  // namespace

bool install_weapon_ik_finite_guard(unsigned char *image, uint64_t size) {
    const char *env = std::getenv("GOW3_U3_WEAPON_IK_GUARD");
    if (env && env[0] == '0') return false;
    const uint64_t at = find_unique(image, size, kSite, sizeof(kSite));
    if (at == kNotFound) return false;
    const uint64_t epilogue = at + kEpilogueDelta;
    if (epilogue + sizeof(kEpilogueCheck) > size ||
        std::memcmp(image + epilogue, kEpilogueCheck, sizeof(kEpilogueCheck)) != 0) {
        return false;
    }

    unsigned char patch[19];
    const uint64_t count_addr = reinterpret_cast<uint64_t>(&g_skipped);
    const int32_t rel = static_cast<int32_t>(kEpilogueDelta - sizeof(patch));
    patch[0] = 0x48;
    patch[1] = 0xb8;
    std::memcpy(patch + 2, &count_addr, 8);
    patch[10] = 0xf0;
    patch[11] = 0x48;
    patch[12] = 0xff;
    patch[13] = 0x00;   // lock inc qword [rax]
    patch[14] = 0xe9;   // jmp epilogue
    std::memcpy(patch + 15, &rel, 4);
    std::memcpy(image + at, patch, sizeof(patch));

    std::printf("Uncharted 3: SolveWeaponIk skips non-finite final locators (%#llx -> %#llx, "
                "GOW3_U3_WEAPON_IK_GUARD=0: off)\n",
                static_cast<unsigned long long>(at), static_cast<unsigned long long>(epilogue));
    std::fflush(stdout);
    return true;
}

}  // namespace u3fix
