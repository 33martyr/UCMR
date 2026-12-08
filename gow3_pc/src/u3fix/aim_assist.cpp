// Uncharted 3 1.02, 8 Dec 2026: aim assist follows the reticle again; in net games only with a controller.
//
// The reticle answer. Aim assist picks its target from the characters near the crosshair, and one of its inputs is
// "is a character under the reticle", the result of an occlusion query the renderer runs each frame. The game reads
// that result through a small reader that keeps the first answer it gets in the query object and gives the kept answer
// from then on. Before 0.10.190 every occlusion query here answered "visible", so the kept answer was always yes (and
// bullets went through walls); since the queries count real samples (PR #185), the kept answer is whatever the first
// poll of the session saw, usually "nothing", and aim assist lost its target for the whole session. The aim-assist
// update's own poll of that query (the one before it gathers targets) now asks again each time: it marks the kept
// answer stale, so the reader takes the newest finished query. When no query has finished since the last poll the
// reader would keep "nothing"; then the last real answer is put back, for at most kKeepPolls polls in a row, so a slow
// GPU frame does not drop the target. The gather and the other readers then see that answer. This repairs what the
// runtime's real query results changed, so it applies to the whole game, campaign included.
//
// The device rule (owner, 8 Dec 2026): aim assist is the game's own with a controller and does not exist with the
// mouse and keyboard. The game skips aim assist for a player whose "aim assist off" option is set; in net games it now
// also skips it while that local player aims with the mouse and keyboard (gpu/shim/gow3_aim_device.h, written by the
// window thread).
//
// Both found by their bytes, all or nothing. UNCHARTED_U3_AIM_ASSIST=0 leaves the game alone.
#include "u3fix.h"
#include "u3fix_hook.h"

#include "../../gpu/shim/gow3_aim_device.h"
#include "../../gpu/shim/gow3_netgame.h"

#include <climits>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <vector>

namespace u3fix {

namespace {

// the poll: lea rdi,[the reticle query]; xor esi,esi; call reader (the call at +9)
constexpr unsigned char kPoll[] = {0x48, 0x8d, 0x3d, 0x9c, 0xb2, 0xf9, 0x00, 0x31, 0xf6, 0xe8, 0xa5, 0xef, 0x50, 0x00};
constexpr unsigned kPollCall = 9;
// the reader's start
constexpr unsigned char kReader[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48,
                                     0x83, 0xec, 0x18, 0x48, 0x89, 0xfb, 0x4c, 0x8b, 0x63, 0x28, 0x4d, 0x85, 0xe4, 0x78};
// the option test: movsxd rcx,[r13+0x30]; shl rcx,6; lea rdx,[options]; cmp byte [rdx+rcx+0x3d],0; jne no_assist
constexpr unsigned char kOption[] = {0x49, 0x63, 0x4d, 0x30, 0x48, 0xc1, 0xe1, 0x06, 0x48, 0x8d, 0x15, 0xf9, 0xd3,
                                     0xec, 0x00, 0x80, 0x7c, 0x0a, 0x3d, 0x00, 0x0f, 0x85, 0xef, 0x01, 0x00, 0x00};
constexpr unsigned kOptionTest = 15;   // the cmp
constexpr unsigned kOptionLength = 11;   // cmp and jne

AimReticleReader g_reader = nullptr;
AimReticleKeep g_keep;
std::mutex g_lock;
bool g_seen_target = false;

__attribute__((sysv_abi)) uint64_t reticle_poll(unsigned char *query, uint64_t *frame_out) {
    std::lock_guard<std::mutex> hold(g_lock);
    const uint64_t answer = aim_reticle_poll(query, frame_out, g_reader, g_keep);
    if (!g_seen_target && g_keep.have && g_keep.count > 0) {
        g_seen_target = true;
        std::printf("Uncharted 3: aim assist: first character under the reticle this session\n");
        std::fflush(stdout);
    }
    return answer;
}

}  // namespace

uint64_t aim_reticle_poll(unsigned char *query, uint64_t *frame_out, AimReticleReader read, AimReticleKeep &keep) {
    int64_t count;
    std::memcpy(&count, query + kReticleCount, 8);
    if (count >= 0) {
        const int64_t stale = -1;
        std::memcpy(query + kReticleCount, &stale, 8);
    }
    const uint64_t answer = read(query, frame_out);
    int64_t frame;
    std::memcpy(&count, query + kReticleCount, 8);
    std::memcpy(&frame, query + kReticleFrame, 8);
    if (count == 0 && frame == 0) {   // no query finished since the last poll
        if (keep.have && keep.empty < kKeepPolls) {
            keep.empty++;
            std::memcpy(query + kReticleCount, &keep.count, 8);
            std::memcpy(query + kReticleFrame, &keep.frame, 8);
            if (frame_out) *frame_out = static_cast<uint64_t>(keep.frame);
            return static_cast<uint32_t>(keep.count);
        }
        keep = {};
        return answer;
    }
    keep.count = count;
    keep.frame = frame;
    keep.empty = 0;
    keep.have = true;
    return answer;
}

bool install_aim_assist(unsigned char *image, uint64_t size) {
    const uint64_t poll = find_unique(image, size, kPoll, sizeof kPoll);
    const uint64_t reader = find_unique(image, size, kReader, sizeof kReader);
    const uint64_t option = find_unique(image, size, kOption, sizeof kOption);
    if (poll == kNotFound || reader == kNotFound || option == kNotFound) return false;
    int32_t rel;
    std::memcpy(&rel, image + poll + kPollCall + 1, 4);
    if (poll + kPollCall + 5 + static_cast<int64_t>(rel) != reader) {
        bytes_differ("aim assist");
        return false;
    }
    if (switched_off("UNCHARTED_U3_AIM_ASSIST")) return false;
    unsigned char *stub = stub_page_near(image, size);
    if (!stub) return false;
    const uint64_t at = option + kOptionTest;
    int32_t skip_rel;
    std::memcpy(&skip_rel, image + at + 7, 4);
    const uint64_t back = reinterpret_cast<uint64_t>(image + at + kOptionLength);
    const uint64_t skip = reinterpret_cast<uint64_t>(image + at + kOptionLength + skip_rel);
    const uint64_t net_flag = reinterpret_cast<uint64_t>(&Gow3NetGame::flag);
    const uint64_t devices = reinterpret_cast<uint64_t>(&Gow3AimDevice::keyboard_mouse[0]);

    std::vector<unsigned char> c;
    const auto put = [&c](std::initializer_list<unsigned char> b) { c.insert(c.end(), b); };
    const auto abs64 = [&c](uint64_t v) {
        unsigned char b[8];
        std::memcpy(b, &v, 8);
        c.insert(c.end(), b, b + 8);
    };
    // the device test; the stack below rsp may be in use, so it steps past it first
    put({0x48, 0x8d, 0x64, 0x24, 0x80});   // lea rsp,[rsp-0x80]
    put({0x50, 0x41, 0x53});               // push rax; push r11
    put({0x49, 0xbb}), abs64(net_flag);    // movabs r11,&net game flag pointer
    put({0x4d, 0x8b, 0x1b});               // mov r11,[r11]
    put({0x4d, 0x85, 0xdb, 0x74, 0x24});   // test r11,r11; jz none
    put({0x41, 0x80, 0x3b, 0x00, 0x74, 0x1e});   // cmp byte [r11],0; je none
    put({0x48, 0x89, 0xc8});               // mov rax,rcx (player * 64)
    put({0x48, 0xc1, 0xe8, 0x06});         // shr rax,6
    put({0x48, 0x83, 0xf8, static_cast<unsigned char>(Gow3AimDevice::kPlayers - 1), 0x77, 0x11});   // cmp; ja none
    put({0x49, 0xbb}), abs64(devices);     // movabs r11,&devices
    put({0x41, 0x0f, 0xb6, 0x04, 0x03});   // movzx eax,byte [r11+rax]
    put({0xeb, 0x02});                     // jmp have
    put({0x31, 0xc0});                     // none: xor eax,eax
    put({0x84, 0xc0});                     // have: test al,al
    put({0x41, 0x5b, 0x58});               // pop r11; pop rax
    put({0x48, 0x8d, 0xa4, 0x24, 0x80, 0x00, 0x00, 0x00});   // lea rsp,[rsp+0x80]
    put({0x75, 0x15});                     // jne skip (mouse and keyboard: no aim assist)
    put({0x80, 0x7c, 0x0a, 0x3d, 0x00, 0x75, 0x0e});   // the game's option test; jne skip
    put({0xff, 0x25, 0, 0, 0, 0}), abs64(back);   // jmp [rip]: aim assist as the game runs it
    put({0xff, 0x25, 0, 0, 0, 0}), abs64(skip);   // skip: jmp [rip]
    // the call to the reader: mov rax,handler; jmp rax (the call pushed its return address)
    const unsigned entry = 128;
    c.resize(entry, 0xcc);
    put({0x48, 0xb8}), abs64(reinterpret_cast<uint64_t>(&reticle_poll));
    put({0xff, 0xe0});
    std::memcpy(stub, c.data(), c.size());

    const uint64_t call = poll + kPollCall;
    const int64_t delta = static_cast<int64_t>(reinterpret_cast<uintptr_t>(stub + entry)) -
                          static_cast<int64_t>(reinterpret_cast<uintptr_t>(image + call + 5));
    if (delta < INT32_MIN || delta > INT32_MAX) return false;
    g_reader = reinterpret_cast<AimReticleReader>(image + reader);
    if (!finish_stub(stub) || !jump_to(image, at, kOptionLength, stub)) return false;
    const int32_t to = static_cast<int32_t>(delta);
    std::memcpy(image + call + 1, &to, 4);
    std::printf("Uncharted 3: aim assist follows the reticle; in net games controller only (%#llx, %#llx)\n",
                static_cast<unsigned long long>(poll + kPollCall), static_cast<unsigned long long>(at));
    std::fflush(stdout);
    return true;
}

}  // namespace u3fix
