// u3fix hook helpers (see u3fix_hook.h) and the entry point the C runtime calls.
#include "u3fix.h"
#include "u3fix_hook.h"
#include "../../gpu/shim/gow3_netgame.h"
#include "../near_reserve.h"

#include <chrono>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace u3fix {

uint64_t find_unique(const unsigned char *image, uint64_t size, const unsigned char *bytes, uint64_t length) {
    if (!image || !length || size < length) return kNotFound;
    uint64_t found = kNotFound;
    for (uint64_t at = 0; at + length <= size; at++) {
        if (image[at] != bytes[0] || std::memcmp(image + at, bytes, length) != 0) continue;
        if (found != kNotFound) return kNotFound;   // more than one: not the build this was written for
        found = at;
    }
    return found;
}

unsigned char *stub_page_near(const unsigned char *image, uint64_t size) {
    // One 64 KiB block holds 16 stub pages, handed out in turn, so the fixes do not use up the space within jump range
    // of the image (each page is made executable on its own by finish_stub). The block comes from the runtime's
    // near-image reserve (near_reserve.h) while it lasts.
    static unsigned char *pool = nullptr;
    static const unsigned char *pool_image = nullptr;
    static unsigned pool_used = 16;
    if (pool && pool_image == image && pool_used < 16) return pool + 0x1000 * pool_used++;
    if (unsigned char *block = near_reserve_take(0x10000, false)) {
        pool = block;
        pool_image = image;
        pool_used = 1;
        return pool;
    }
#ifdef _WIN32
    // Windows reserves memory in 64 KiB blocks: the pool's next block from the free regions within +-1.5 GiB of the
    // image (below it too: modules and runtime reservations fill the space above)
    const uintptr_t img = reinterpret_cast<uintptr_t>(image);
    const uintptr_t lo = img > 0x60000000u ? img - 0x60000000u : 0x10000;
    const uintptr_t hi = img + static_cast<uintptr_t>(size) + 0x60000000u;
    MEMORY_BASIC_INFORMATION info;
    for (uintptr_t a = lo; a < hi && VirtualQuery(reinterpret_cast<void *>(a), &info, sizeof info);
         a = reinterpret_cast<uintptr_t>(info.BaseAddress) + info.RegionSize) {
        if (info.State != MEM_FREE) continue;
        const uintptr_t start = (reinterpret_cast<uintptr_t>(info.BaseAddress) + 0xffff) & ~uintptr_t{0xffff};
        if (start + 0x10000 > reinterpret_cast<uintptr_t>(info.BaseAddress) + info.RegionSize) continue;
        void *p = VirtualAlloc(reinterpret_cast<void *>(start), 0x10000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (!p) continue;
        pool = static_cast<unsigned char *>(p);
        pool_image = image;
        pool_used = 1;
        return pool;
    }
    return nullptr;
#elif defined(__APPLE__)
    // macOS has no MAP_32BIT: as on Windows, a free page within +-1.5 GiB of the image, the lowest first, on the
    // 64 KiB steps Windows uses (each address a hint, kept only when it is the one asked for)
    const uintptr_t img = reinterpret_cast<uintptr_t>(image);
    const uintptr_t lo = img > 0x60000000u ? img - 0x60000000u : 0x10000;
    const uintptr_t hi = img + static_cast<uintptr_t>(size) + 0x60000000u;
    for (uintptr_t at = (lo + 0xffff) & ~uintptr_t{0xffff}; at + 0x1000 <= hi; at += 0x10000) {
        void *p = mmap(reinterpret_cast<void *>(at), 0x1000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (p == reinterpret_cast<void *>(at)) return static_cast<unsigned char *>(p);
        if (p != MAP_FAILED) munmap(p, 0x1000);
    }
    return nullptr;
#else
    (void)size;
    void *p = mmap(nullptr, 0x1000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
    (void)image;
    return p == MAP_FAILED ? nullptr : static_cast<unsigned char *>(p);
#endif
}

bool finish_stub(unsigned char *stub) {
#ifdef _WIN32
    DWORD old = 0;
    return VirtualProtect(stub, 0x1000, PAGE_EXECUTE_READ, &old) != 0;
#else
    return mprotect(stub, 0x1000, PROT_READ | PROT_EXEC) == 0;
#endif
}

bool jump_to(unsigned char *image, uint64_t at, unsigned length, const unsigned char *stub) {
    if (length < 5) return false;
    const int64_t delta = static_cast<int64_t>(reinterpret_cast<uintptr_t>(stub)) -
                          static_cast<int64_t>(reinterpret_cast<uintptr_t>(image + at + 5));
    if (delta < INT32_MIN || delta > INT32_MAX) return false;
    const int32_t rel = static_cast<int32_t>(delta);
    image[at] = 0xe9;
    std::memcpy(image + at + 1, &rel, 4);
    std::memset(image + at + 5, 0x90, length - 5);
    return true;
}

unsigned char *call_stub(unsigned char *image, uint64_t size, std::initializer_list<unsigned char> arguments,
                         uint64_t handler, const unsigned char *tail, unsigned tail_length, uint64_t back,
                         bool keep_flags) {
    unsigned char *stub = stub_page_near(image, size);
    if (!stub) return nullptr;
    unsigned n = 0;
    auto put = [&](std::initializer_list<unsigned char> b) { for (unsigned char ch : b) stub[n++] = ch; };
    if (keep_flags) put({0x9c});                                                         // pushfq
    put({0x50, 0x57, 0x56, 0x52, 0x51, 0x41, 0x50, 0x41, 0x51, 0x41, 0x52, 0x41, 0x53});   // push rax..r11 (9)
    put({0x55, 0x48, 0x89, 0xe5, 0x48, 0x83, 0xe4, 0xf0});                               // push rbp; mov rbp,rsp; and rsp,-16
    put({0x48, 0x81, 0xec, 0x00, 0x01, 0x00, 0x00});                                     // sub rsp,0x100
    auto xmm = [&](unsigned char op, unsigned x) {   // movdqu [rsp+16x],xmmx (op 0x7f) or back (op 0x6f)
        stub[n++] = 0xf3;
        if (x >= 8) stub[n++] = 0x44;
        put({0x0f, op, static_cast<unsigned char>(0x84 | ((x & 7) << 3)), 0x24});
        const uint32_t disp = 16 * x;
        std::memcpy(stub + n, &disp, 4);
        n += 4;
    };
    for (unsigned x = 0; x < 16; x++) xmm(0x7f, x);
    put(arguments);
    put({0x48, 0xb8});         // mov rax, handler
    std::memcpy(stub + n, &handler, 8);
    n += 8;
    put({0xff, 0xd0});         // call rax
    for (unsigned x = 0; x < 16; x++) xmm(0x6f, x);
    put({0x48, 0x89, 0xec, 0x5d});                                                       // mov rsp,rbp; pop rbp
    put({0x41, 0x5b, 0x41, 0x5a, 0x41, 0x59, 0x41, 0x58, 0x59, 0x5a, 0x5e, 0x5f, 0x58});   // pop r11..rax
    if (keep_flags) put({0x9d});                                                         // popfq
    if (tail_length) std::memcpy(stub + n, tail, tail_length);
    n += tail_length;
    put({0xff, 0x25, 0, 0, 0, 0});                                                       // jmp [rip]: back
    const uint64_t to = reinterpret_cast<uint64_t>(image + back);
    std::memcpy(stub + n, &to, 8);
    return finish_stub(stub) ? stub : nullptr;
}

bool switched_off(const char *name) {
    const char *value = std::getenv(name);
    if (!value || std::strcmp(value, "0") != 0) return false;
    std::printf("Uncharted 3: %s=0: that fix is left off\n", name);
    std::fflush(stdout);
    return true;
}

void bytes_differ(const char *fix) {
    std::printf("Uncharted 3: %s: the game's bytes differ from the expected ones, left alone\n", fix);
    std::fflush(stdout);
}

uint64_t EventCount::add(bool *line_due) {
    using namespace std::chrono;
    const uint64_t n = total.fetch_add(1, std::memory_order_relaxed) + 1;
    const int64_t now = duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
    *line_due = false;
    if (n == 1) {
        next_line.store(now + 60000, std::memory_order_relaxed);
        return n;
    }
    int64_t due = next_line.load(std::memory_order_relaxed);
    if (due != 0 && now >= due)
        *line_due = next_line.compare_exchange_strong(due, now + 60000, std::memory_order_relaxed);
    return n;
}

void guest_text(const char *p, char *text, size_t max) {
    bool ok = p != nullptr;
#ifdef _WIN32
    MEMORY_BASIC_INFORMATION info;
    ok = ok && VirtualQuery(p, &info, sizeof info) && info.State == MEM_COMMIT && !(info.Protect & (PAGE_NOACCESS | PAGE_GUARD));
#endif
    if (!ok) {
        std::snprintf(text, max + 1, "(?)");
        return;
    }
    const uintptr_t page_end = (reinterpret_cast<uintptr_t>(p) | 0xfff) + 1;
    size_t n = 0;
    for (; n < max && reinterpret_cast<uintptr_t>(p) < page_end && *p; p++) text[n++] = *p;
    text[n] = 0;
}

}  // namespace u3fix

extern "C" int u3fix_install(unsigned char *image, uint64_t size) {
    if (!image || !size) return 0;
    // the net-game byte (multiplayer and co-op, 0 in the campaign) for the renderer's net-game-only changes
    if (size > 0x17d5c61) Gow3NetGame::Watch(image + 0x17d5c61);
    int applied = 0;
    applied += u3fix::raise_net_process_pool(image, size) ? 1 : 0;
    applied += u3fix::install_net_alloc_guard(image, size) ? 1 : 0;
    applied += u3fix::install_package_log(image, size) ? 1 : 0;
    applied += u3fix::install_counter_wait_log(image, size) ? 1 : 0;
    applied += u3fix::install_job_trace(image, size) ? 1 : 0;   // before the safety net: it counts the jobs
    applied += u3fix::install_counter_keep(image, size) ? 1 : 0;   // after job_trace: it reads its job counts
    applied += u3fix::install_stuck_counter(image, size) ? 1 : 0;
    applied += u3fix::install_async_counter_once(image, size) ? 1 : 0;
    applied += u3fix::install_cast_list_guard(image, size) ? 1 : 0;
    applied += u3fix::install_job_queue_full_log(image, size) ? 1 : 0;
    applied += u3fix::install_audio_mix_direct(image, size) ? 1 : 0;
    applied += u3fix::install_cmdbuf_borrow(image, size) ? 1 : 0;
    applied += u3fix::install_script_errors_log(image, size) ? 1 : 0;
    applied += u3fix::install_retarget_log(image, size) ? 1 : 0;
    applied += u3fix::install_retarget_mode(image, size) ? 1 : 0;
    applied += u3fix::install_npc_phase_guard(image, size) ? 1 : 0;
    applied += u3fix::install_part_flag_guard(image, size) ? 1 : 0;
    applied += u3fix::install_improved_tonemap_curve(image, size) ? 1 : 0;
    applied += u3fix::exposure_filter_at_least_one(image, size) ? 1 : 0;
    applied += u3fix::install_ps3_lut_grading(image, size) ? 1 : 0;
    applied += u3fix::install_hudnet_text_canvas(image, size) ? 1 : 0;
    applied += u3fix::install_hudnet_fade_colour(image, size) ? 1 : 0;
    applied += u3fix::install_sound_errors_log(image, size) ? 1 : 0;
    applied += u3fix::install_animate_log(image, size) ? 1 : 0;
    applied += u3fix::install_particle_spawn_log(image, size) ? 1 : 0;
    applied += u3fix::install_split_pad(image, size) ? 1 : 0;
    applied += u3fix::install_split_view(image, size) ? 1 : 0;
    applied += u3fix::install_pickup_log(image, size) ? 1 : 0;
    if (u3fix::install_match_settings_netgame(image, size)) {   // its bytes: the build whose data the Discord card reads
        ++applied;
        u3fix::install_discord_place(image);
    }
    applied += u3fix::install_throw_tilt(image, size) ? 1 : 0;
    applied += u3fix::install_recoil_rate(image, size) ? 1 : 0;
    applied += u3fix::install_tie_team(image, size) ? 1 : 0;
    applied += u3fix::install_netevent_align(image, size) ? 1 : 0;
    applied += u3fix::install_probe_guard(image, size) ? 1 : 0;
    applied += u3fix::install_spider_pairs(image, size) ? 1 : 0;
    applied += u3fix::install_weapon_ik_guard(image, size) ? 1 : 0;
    applied += u3fix::install_spawn_text(image, size) ? 1 : 0;
    applied += u3fix::install_phase_rate(image, size) ? 1 : 0;
    applied += u3fix::install_aim_assist(image, size) ? 1 : 0;
    applied += u3fix::install_aim_screen(image, size, "Uncharted 3", false) ? 1 : 0;
    applied += u3fix::install_aim_sensitivity(image, size) ? 1 : 0;   // Uncharted 2 as well
    applied += u3fix::install_level_defs(image, size) ? 1 : 0;
    applied += u3fix::install_module_size(image, size) ? 1 : 0;
    return applied;
}
