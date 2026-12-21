// Uncharted 3 1.02, 21 Dec 2026 (diagnostic): every script "spawn-particles-at-joint" call in our log, with its result.
//
// The Desert Village (Uncharted 3 multiplayer) sand storm is heard but not seen on PC: the storm state starts on every
// player (the animate log shows 'sand-storm-mp-1' playing its approach animation and the storm sound stream opens), but
// nothing covers the map. The storm state script spawns its particle group at the joint 'root of the object
// 'sand-storm-mp-1' and keeps the returned handle; the group lives in the particle module part-desert-village-multi,
// which the game loads from the camera regions that name it. Today nothing in the log tells whether that spawn
// succeeded or whether the module was loaded at that moment.
//
// The script function's game routine ends with its result (0 when nothing was spawned) in rax, the group's name id in
// r15d, the object in rbx (null when the object was not found) and the joint's name id in a stack slot. Right there a
// stub prints them, with the object's name, the time, the number of loaded particle modules and whether the two
// modules of the storm (part-desert-village-multi and part-sand-navigation) are among them. At most 600 lines in all.
// Nothing else changes. Found by its bytes.
#include "u3fix.h"
#include "u3fix_hook.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>

namespace u3fix {

namespace {

constexpr uint32_t kDesertVillageMulti = 0xffa31088;   // part-desert-village-multi
constexpr uint32_t kSandNavigation = 0xcbbe7805;       // part-sand-navigation

// the particle manager: its loaded-module table holds `count` entries of 0x30 bytes, each starting with the module's
// name id (the table has room for 32)
constexpr unsigned kModuleTable = 0x298;
constexpr unsigned kModuleStride = 0x30;
constexpr unsigned kModuleCount = 0x8c8;
constexpr unsigned kModuleRoom = 32;

const unsigned char *g_manager = nullptr;
std::atomic<unsigned> g_lines{0};
const auto g_start = std::chrono::steady_clock::now();

__attribute__((sysv_abi)) void joint_particles_spawned(uint32_t group, const unsigned char *object, uint32_t joint,
                                                       uint64_t handle) {
    if (g_lines.fetch_add(1) >= 600) return;
    char name[81] = "(none)";
    if (object) guest_text(reinterpret_cast<const char *>(object + 8), name, 80);
    unsigned count = 0;
    bool village = false, navigation = false;
    if (g_manager) {
        std::memcpy(&count, g_manager + kModuleCount, 4);
        for (unsigned i = 0; i < count && i < kModuleRoom; i++) {
            uint32_t module;
            std::memcpy(&module, g_manager + kModuleTable + i * kModuleStride, 4);
            village = village || module == kDesertVillageMulti;
            navigation = navigation || module == kSandNavigation;
        }
    }
    const long long ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - g_start).count();
    // the joint slot is only filled once both the group and the object were found
    std::printf("Uncharted 3 particles: t %lld.%03lld spawn-particles-at-joint group #%08x object '%s' joint #%08x -> "
                "handle %#llx (%s); %u particle modules loaded, part-desert-village-multi %s, part-sand-navigation %s\n",
                ms / 1000, ms % 1000, group, name, group && object ? joint : 0u,
                static_cast<unsigned long long>(handle), handle ? "spawned" : "NOT spawned", count,
                village ? "loaded" : "not loaded", navigation ? "loaded" : "not loaded");
    std::fflush(stdout);
}

// shl rdx,10; or edx,eax; mov rax,rdx | mov rcx,[r13]; cmp rcx,[rbp-0x30]; jne; add rsp,0x1c8; pop rbx; pop r12; ...
constexpr unsigned char kSite[] = {0x48, 0xc1, 0xe2, 0x0a, 0x09, 0xc2, 0x48, 0x89, 0xd0, 0x49, 0x8b, 0x4d, 0x00,
                                   0x48, 0x3b, 0x4d, 0xd0, 0x75, 0x12, 0x48, 0x81, 0xc4, 0xc8, 0x01, 0x00};
constexpr unsigned kEnd = 9;            // mov rcx,[r13]; cmp rcx,[rbp-0x30]: 8 bytes, moved into the stub
constexpr unsigned kEndLength = 8;
constexpr unsigned kManagerLea = 0x1f;  // lea rax,[the particle manager], 0x1f bytes before the site

}  // namespace

bool install_particle_spawn_log(unsigned char *image, uint64_t size) {
    const uint64_t at = find_unique(image, size, kSite, sizeof kSite);
    if (at == kNotFound) return false;
    if (at >= kManagerLea && image[at - kManagerLea] == 0x48 && image[at - kManagerLea + 1] == 0x8d &&
        image[at - kManagerLea + 2] == 0x05) {
        int32_t rel;
        std::memcpy(&rel, image + at - kManagerLea + 3, 4);
        g_manager = image + at - kManagerLea + 7 + int64_t(rel);
    }
    // mov rcx,rax (the result); mov edi,r15d (the group); mov rsi,rbx (the object); mov rax,[rbp] (the routine's own
    // rbp: the stub pushed it); mov edx,[rax-0x1d0] (the joint)
    const unsigned char *stub =
        call_stub(image, size, {0x48, 0x89, 0xc1, 0x44, 0x89, 0xff, 0x48, 0x89, 0xde, 0x48, 0x8b, 0x45, 0x00, 0x8b, 0x90, 0x30,
                   0xfe, 0xff, 0xff},
                  reinterpret_cast<uint64_t>(&joint_particles_spawned), image + at + kEnd, kEndLength,
                  at + kEnd + kEndLength);
    if (!stub || !jump_to(image, at + kEnd, kEndLength, stub)) return false;
    std::printf("Uncharted 3: script spawn-particles-at-joint calls go to the log (%#llx)%s\n",
                static_cast<unsigned long long>(at + kEnd), g_manager ? "" : " (particle modules unknown)");
    std::fflush(stdout);
    return true;
}

}  // namespace u3fix
