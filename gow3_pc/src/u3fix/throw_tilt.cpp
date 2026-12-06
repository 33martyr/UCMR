// Uncharted 3 1.02, 6 Dec 2026: throws ignore the motion-sensor throw option, as the runtime has no motion data.
//
// A per-player option (word +0x522c of the player options, beside the aim-invert words runtime_mouselook.cpp reads) lets
// the pad's tilt set the throw angle; profiles imported from PS3 can carry it switched on. Two throw paths test it: when
// it is on they take the angle from the pad's motion data instead of their own aim. The runtime reports a pad that never
// moves (runtime_pad.cpp), so with the option on every throw got the same fixed high lob. Both tests now always take
// the option-off branch: the first one's conditional near jump becomes a nop plus an unconditional jump with the same
// displacement, the second one's conditional short jump an unconditional one. The option itself is left as the profile
// has it. Campaign and multiplayer alike (missing hardware). Found by the bytes of both tests; both or neither change.
// UNCHARTED_U3_THROW_TILT=0 leaves them alone.
#include "u3fix.h"
#include "u3fix_hook.h"

#include <cstdio>

namespace u3fix {

namespace {

// cmp dword [rcx+rax*4+0x522c],0; je rel32 (the option-off path)
constexpr unsigned char kAim[] = {0x83, 0xbc, 0x81, 0x2c, 0x52, 0x00, 0x00, 0x00, 0x0f, 0x84, 0xfa, 0x01, 0x00, 0x00};
// cmp dword [rcx+rax*4+0x522c],0; je +0x36 (the option-off path)
constexpr unsigned char kSecond[] = {0x83, 0xbc, 0x81, 0x2c, 0x52, 0x00, 0x00, 0x00, 0x74, 0x36};
constexpr unsigned kBranch = 8;   // the jump, after the compare

}  // namespace

bool install_throw_tilt(unsigned char *image, uint64_t size) {
    const uint64_t aim = find_unique(image, size, kAim, sizeof kAim);
    const uint64_t second = find_unique(image, size, kSecond, sizeof kSecond);
    if (aim == kNotFound && second == kNotFound) return false;
    if (aim == kNotFound || second == kNotFound) {
        bytes_differ("throw tilt");
        return false;
    }
    if (switched_off("UNCHARTED_U3_THROW_TILT")) return false;
    image[aim + kBranch] = 0x90;       // nop
    image[aim + kBranch + 1] = 0xe9;   // jmp rel32, ending where the je ended: the same target
    image[second + kBranch] = 0xeb;    // jmp short, same displacement
    std::printf("Uncharted 3: throws ignore the motion-sensor throw option (no motion sensor) (%#llx, %#llx)\n",
                static_cast<unsigned long long>(aim), static_cast<unsigned long long>(second));
    std::fflush(stdout);
    return true;
}

}  // namespace u3fix
