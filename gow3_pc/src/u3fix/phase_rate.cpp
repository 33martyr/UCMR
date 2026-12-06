// Uncharted 3 1.02, 6 Dec 2026: PhaseSnapshot sends of moving objects at most once per 1/30 s.
//
// A NetController update decides each frame whether to send a PhaseSnapshot (the phase of a moving object such as a
// London Underground train) to the other players: when its "due" time has passed and the phase changed, when its
// "still moving" flag is set, or when the phase index changed. While an object keeps moving the flag stays set, so a
// snapshot went out every frame: 30 a second on PS3 (30 FPS) and in this build at 30 FPS, but 60, 144 or more on a PC.
// A send for the moving flag alone is now allowed only when no snapshot went out in the current 10-tick slot of the
// game's 300 Hz clock (slot = floor(ticks / 10), 1/30 s). The time of the last send is the controller's own "due" time
// minus the 90 ticks the game adds at every send, so no state of ours is kept. A held send leaves the flag set (the
// game sets it again while the phase differs), so the next slot sends the newest phase, and the final phase of a
// stopping object still goes out. Index changes and the "due" path are never held. At 30 FPS or less every frame is in
// a new slot and nothing changes; faster, at most 30 a second.
//
// The stub replaces the flag test (cmp byte [rbx+0x5c],0; jne send). It reads now from r15d, where the game loaded its
// clock, and changes only eax, ecx, edx and the flags (all free there). Found by its bytes; the clock load and the
// "+90" are checked by their bytes too, as the rule depends on them. UNCHARTED_U3_PHASE_RATE=0 leaves it alone.
#include "u3fix.h"
#include "u3fix_hook.h"

#include <cstdio>
#include <cstring>

namespace u3fix {

namespace {

// cmp r15d,[rbx+0x50]; jl; vcmpeqss xmm1,xmm0,xmm2; vmovd eax,xmm1; and eax,1; test al,al; je send;
// cmp byte [rbx+0x5c],0; jne send; cmp [rbx+0x58],esi; je no_send
constexpr unsigned char kSite[] = {0x44, 0x3b, 0x7b, 0x50, 0x7c, 0x10, 0xc5, 0xfa, 0xc2, 0xca, 0x00,
                                   0xc5, 0xf9, 0x7e, 0xc8, 0x83, 0xe0, 0x01, 0x84, 0xc0, 0x74, 0x0b,
                                   0x80, 0x7b, 0x5c, 0x00, 0x75, 0x05, 0x39, 0x73, 0x58, 0x74, 0x6c};
constexpr unsigned kFlagTest = 0x16;   // cmp byte [rbx+0x5c],0; jne send (6 bytes)
constexpr unsigned kIndexTest = 0x1c;  // cmp [rbx+0x58],esi
constexpr unsigned kSend = 0x21;
constexpr unsigned char kClockLoad[] = {0x44, 0x8b, 0xba, 0x14, 0x02, 0x00, 0x00};   // mov r15d,[rdx+0x214]
constexpr uint64_t kClockLoadBack = 0x1a4;
constexpr unsigned char kAddDue[] = {0x41, 0x83, 0xc7, 0x5a};   // add r15d,90
constexpr uint64_t kAddDueFromSite = 0x7c;

// flag clear -> the index test; flag set and the last send (due - 90) in another slot than now -> send; else the index
// test. slot(t) = floor(t / 10) for a signed 32-bit t: idiv truncates, a negative remainder takes one off.
constexpr unsigned char kStub[] = {
    0x80, 0x7b, 0x5c, 0x00,         //  0 cmp byte [rbx+0x5c],0
    0x74, 0x37,                     //  4 je index_test
    0x44, 0x89, 0xf8,               //  6 mov eax,r15d                now
    0x99,                           //  9 cdq
    0xf7, 0x3d, 0x3b, 0, 0, 0,      // 10 idiv dword [rip+ten]
    0x85, 0xd2,                     // 16 test edx,edx
    0x79, 0x02,                     // 18 jns +2
    0xff, 0xc8,                     // 20 dec eax
    0x89, 0xc1,                     // 22 mov ecx,eax                 slot(now)
    0x8b, 0x43, 0x50,               // 24 mov eax,[rbx+0x50]          due
    0x83, 0xe8, 0x5a,               // 27 sub eax,90                  the last send
    0x99,                           // 30 cdq
    0xf7, 0x3d, 0x26, 0, 0, 0,      // 31 idiv dword [rip+ten]
    0x85, 0xd2,                     // 37 test edx,edx
    0x79, 0x02,                     // 39 jns +2
    0xff, 0xc8,                     // 41 dec eax                     slot(last send)
    0x39, 0xc8,                     // 43 cmp eax,ecx
    0x74, 0x0e,                     // 45 je index_test               a send in this slot already
    0xff, 0x25, 0, 0, 0, 0,         // 47 jmp [rip]: send (address at 53)
    0, 0, 0, 0, 0, 0, 0, 0,         // 53
    0xff, 0x25, 0, 0, 0, 0,         // 61 index_test: jmp [rip] (address at 67)
    0, 0, 0, 0, 0, 0, 0, 0,         // 67
    0x0a, 0x00, 0x00, 0x00,         // 75 ten
};
constexpr unsigned kSendAddress = 53, kIndexAddress = 67;

}  // namespace

bool install_phase_rate(unsigned char *image, uint64_t size) {
    const uint64_t at = find_unique(image, size, kSite, sizeof kSite);
    if (at == kNotFound) return false;
    if (at < kClockLoadBack || std::memcmp(image + at - kClockLoadBack, kClockLoad, sizeof kClockLoad) != 0 ||
        at + kAddDueFromSite + sizeof kAddDue > size ||
        std::memcmp(image + at + kAddDueFromSite, kAddDue, sizeof kAddDue) != 0) {
        bytes_differ("PhaseSnapshot rate");
        return false;
    }
    if (switched_off("UNCHARTED_U3_PHASE_RATE")) return false;
    unsigned char *stub = stub_page_near(image, size);
    if (!stub) return false;
    std::memcpy(stub, kStub, sizeof kStub);
    const uint64_t send = reinterpret_cast<uint64_t>(image + at + kSend);
    const uint64_t index = reinterpret_cast<uint64_t>(image + at + kIndexTest);
    std::memcpy(stub + kSendAddress, &send, 8);
    std::memcpy(stub + kIndexAddress, &index, 8);
    if (!finish_stub(stub) || !jump_to(image, at + kFlagTest, 6, stub)) return false;
    std::printf("Uncharted 3: PhaseSnapshot sends of moving objects are limited to one per 1/30 s (%#llx)\n",
                static_cast<unsigned long long>(at + kFlagTest));
    std::fflush(stdout);
    return true;
}

}  // namespace u3fix
