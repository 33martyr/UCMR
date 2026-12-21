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

// the module lines: the module's name id and kind (0 wanted, 1 loaded); each name id at most 4 times per kind
constexpr unsigned kSeen = 512;
std::atomic<uint64_t> g_seen[kSeen];
std::atomic<unsigned> g_module_lines{0};

__attribute__((sysv_abi)) void particle_module_event(uint32_t module, uint32_t kind) {
    if (g_module_lines.load() >= 400) return;
    const uint64_t key = (uint64_t(module) << 4 | (kind & 1) << 3 | 4) << 8;   // low byte: times printed
    bool counted = false;
    for (unsigned k = 0; k < 32 && !counted; k++) {
        std::atomic<uint64_t> &slot = g_seen[(module * 2654435761u + kind + k) % kSeen];
        uint64_t seen = slot.load();
        if (seen == 0 && slot.compare_exchange_strong(seen, key)) seen = key;
        if ((seen & ~uint64_t(0xff)) != key) continue;
        if ((seen & 0xff) >= 4) return;
        slot.fetch_add(1);
        counted = true;
    }
    ++g_module_lines;
    const long long ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - g_start).count();
    const char *name = module == kDesertVillageMulti ? " (part-desert-village-multi)"
                       : module == kSandNavigation   ? " (part-sand-navigation)"
                                                     : "";
    std::printf("Uncharted 3 particles: t %lld.%03lld module #%08x%s %s\n", ms / 1000, ms % 1000, module, name,
                kind ? "loaded (got its pool block)" : "wanted");
    std::fflush(stdout);
}

// the want list's add, once the module is known and not wanted yet: add r14,0x10; mov [rbp-0x38],r12d (r12d: the
// module) | mov dword [rbp-0x34],1; lea rdx,[rbp-0x38]; mov rdi,r14; mov esi,r12d
constexpr unsigned char kWantSite[] = {0x49, 0x83, 0xc6, 0x10, 0x44, 0x89, 0x65, 0xc8, 0xc7, 0x45, 0xcc, 0x01, 0x00,
                                       0x00, 0x00, 0x48, 0x8d, 0x55, 0xc8, 0x4c, 0x89, 0xf7, 0x44, 0x89, 0xe6};
constexpr unsigned kWantLength = 8;
// the pool's block found for a wanted module: mov [r10+0x8d0],esi (r14d: the module) | test esi,esi; jns
constexpr unsigned char kLoadSite[] = {0x41, 0x89, 0xb2, 0xd0, 0x08, 0x00, 0x00, 0x85, 0xf6, 0x79, 0x3e};
constexpr unsigned kLoadLength = 7;

bool install_module_lines(unsigned char *image, uint64_t size) {
    const uint64_t want = find_unique(image, size, kWantSite, sizeof kWantSite);
    const uint64_t load = find_unique(image, size, kLoadSite, sizeof kLoadSite);
    if (want == kNotFound || load == kNotFound) return false;
    // mov edi,r12d; xor esi,esi
    const unsigned char *a = call_stub(image, size, {0x44, 0x89, 0xe7, 0x31, 0xf6},
                                       reinterpret_cast<uint64_t>(&particle_module_event), image + want, kWantLength,
                                       want + kWantLength);
    if (!a || !jump_to(image, want, kWantLength, a)) return false;
    // mov edi,r14d; mov esi,1
    const unsigned char *b = call_stub(image, size, {0x44, 0x89, 0xf7, 0xbe, 0x01, 0x00, 0x00, 0x00},
                                       reinterpret_cast<uint64_t>(&particle_module_event), image + load, kLoadLength,
                                       load + kLoadLength);
    return b && jump_to(image, load, kLoadLength, b);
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
    const bool modules = install_module_lines(image, size);
    std::printf("Uncharted 3: script spawn-particles-at-joint calls go to the log (%#llx)%s%s\n",
                static_cast<unsigned long long>(at + kEnd), g_manager ? "" : " (particle modules unknown)",
                modules ? "; particle module wants and loads too" : "");
    std::fflush(stdout);
    return true;
}

}  // namespace u3fix
