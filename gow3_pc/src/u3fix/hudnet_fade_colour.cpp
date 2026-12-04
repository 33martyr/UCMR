// Uncharted 3 1.02, 3 Dec 2026: the multiplayer HUD's centred messages keep their colour while they fade.
//
// The multiplayer HUD's centred messages (co-op adventure's "Checkpoint", match notices) carry a colour with an alpha
// byte. While a message fades, a callback rebuilds the colour of its letters with the fade's alpha. On PS3 that step
// only replaces the alpha; this build's step takes the letters' red, green and blue from the wrong bytes (the old
// alpha becomes red, red becomes green, green becomes blue), so co-op's light grey "Checkpoint" (e0 e0 e0, alpha 0x80)
// is drawn pale cyan (0x80 e0 e0) where PS3 draws it light grey, and other colours shift the same way.
//
// Five bytes of that step change: it keeps the colour's three low bytes as red, green and blue and puts the fade's
// alpha in the fourth lane, as PS3. Only the multiplayer HUD installs this callback, so the campaign is not touched.
// Found by its bytes; nothing changes when they are not exactly there.
#include "u3fix.h"
#include "u3fix_hook.h"

#include <cstdio>
#include <cstring>

namespace u3fix {

namespace {

// or edx,esi; or ecx,esi; mov edi,0x810; bextr edx,edx,edi; mov edi,0x808; bextr edi,ecx,edi; shr ecx,24;
// movzx esi,sil; vmovd xmm1,ecx; vpinsrd xmm1,xmm1,edx,1; vpinsrd xmm1,xmm1,edi,2; vpinsrd xmm1,xmm1,esi,3
constexpr unsigned char kSteps[] = {0x09, 0xf2, 0x09, 0xf1, 0xbf, 0x10, 0x08, 0x00, 0x00, 0xc4, 0xe2, 0x40, 0xf7, 0xd2,
                                    0xbf, 0x08, 0x08, 0x00, 0x00, 0xc4, 0xe2, 0x40, 0xf7, 0xf9, 0xc1, 0xe9, 0x18, 0x40,
                                    0x0f, 0xb6, 0xf6, 0xc5, 0xf9, 0x6e, 0xc9, 0xc4, 0xe3, 0x71, 0x22, 0xca, 0x01, 0xc4,
                                    0xe3, 0x71, 0x22, 0xcf, 0x02, 0xc4, 0xe3, 0x71, 0x22, 0xce, 0x03};
constexpr unsigned kShlBack = 0x13;   // shl edx,16 (c1 e2 10) this many bytes before the steps: its register byte is +1

struct Edit {
    unsigned at;   // from the steps' first byte (negative ones from the shl)
    unsigned char was, now;
};
// shl edx,16 -> shl ecx,16: edx keeps the colour, ecx gets it moved up 16 bits (each or'ed with the alpha next)
// mov edi,0x808 -> 0x810: edi = bits 16..23 of ecx = the colour's byte 0
// the three lanes: byte 0 (edi), byte 1 (ecx >> 24), byte 2 (edx, bits 16..23 of the colour)
constexpr Edit kEdits[] = {{0x0f, 0x08, 0x10}, {0x22, 0xc9, 0xcf}, {0x27, 0xca, 0xc9}, {0x2d, 0xcf, 0xca}};

}  // namespace

bool install_hudnet_fade_colour(unsigned char *image, uint64_t size) {
    const uint64_t at = find_unique(image, size, kSteps, sizeof kSteps);
    if (at == kNotFound || at < kShlBack) return false;
    unsigned char *shl = image + at - kShlBack;
    if (shl[0] != 0xc1 || shl[1] != 0xe2 || shl[2] != 0x10) return false;
    for (const Edit &e : kEdits)
        if (image[at + e.at] != e.was) return false;
    shl[1] = 0xe1;
    for (const Edit &e : kEdits) image[at + e.at] = e.now;
    std::printf("Uncharted 3: multiplayer HUD messages keep their colour while they fade, as on PS3 (%#llx)\n",
                static_cast<unsigned long long>(at - kShlBack));
    std::fflush(stdout);
    return true;
}

}  // namespace u3fix
