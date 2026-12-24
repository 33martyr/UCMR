// Uncharted 2 and 3: Options > Controls > Aiming > Sensitivity is the game's own slider again, as on PS3.
//
// On PS3 and PS4 the slider has 10 notches over the values 0 to 1.0 (0.5 in the middle), and the aim update blends the
// slowest and the fastest turn speed with the value. The launcher stretches the slider to 5.0 (Uncharted 2) and 4.0
// (Uncharted 3) and takes out the check that the value is at most 1, from the time when the mouse aimed through the
// stick; one notch then was half of the game's whole range, so the lowest was very slow and the next ones far too fast
// (owner, 24 Dec 2026). The mouse has turned the cameras directly for a long time (runtime_mouselook.cpp).
//
// Here the slider gets its own values back, after the launcher's patches are in, whether they were applied or not. In
// place of the check the value is limited to 1.0 where it is used: a profile saved on the stretched slider aims at the
// game's fastest speed instead of stopping the game at the check.
// UNCHARTED_AIM_SENSITIVITY_STRETCHED=1 leaves the slider as the launcher made it.
#include "u3fix.h"
#include "u3fix_hook.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace u3fix {

namespace {

using Bytes = std::vector<unsigned char>;

struct Change {
    Bytes before;      // the unchanged bytes in front, which name the place
    Bytes original;    // the game's bytes
    Bytes stretched;   // the launcher's
    Bytes now;
};

// Finds the place by the bytes in front with either form behind them; kNotFound when it is not there exactly once.
uint64_t find_place(const unsigned char *image, uint64_t size, const Change &change) {
    uint64_t found = kNotFound;
    for (const Bytes *form : {&change.original, &change.stretched}) {
        Bytes whole = change.before;
        whole.insert(whole.end(), form->begin(), form->end());
        const uint64_t at = find_unique(image, size, whole.data(), whole.size());
        if (at == kNotFound) continue;
        if (found != kNotFound) return kNotFound;
        found = at + change.before.size();
    }
    return found;
}

// The check: compare the value (xmm0) with 1.0 and jump over the assert when it is not above. Now: the smaller of the
// two, and the jump always.
const std::vector<Change> &uncharted2() {
    static const std::vector<Change> changes = {
        {{0xcd, 0x41},
         {0xc5, 0xf8, 0x2e, 0x05, 0x44, 0x9d, 0x74, 0x00, 0x76, 0x49, 0x48, 0x8b, 0x05},
         {0xc5, 0xf8, 0x2e, 0x05, 0x44, 0x9d, 0x74, 0x00, 0xeb, 0x49, 0x48, 0x8b, 0x05},
         {0xc5, 0xfa, 0x5d, 0x05, 0x44, 0x9d, 0x74, 0x00, 0xeb, 0x49, 0x48, 0x8b, 0x05}},
        // the slider's highest value: the address of 1.0, or of 5.0
        {{0x81, 0xf9, 0xd6, 0xc2, 0xba, 0x1a, 0x0f, 0x85, 0x62, 0x23, 0x00, 0x00, 0x49, 0x89,
          0xff, 0x4c, 0x8d, 0x35, 0xdd, 0xcf, 0xa7, 0x00, 0xc5, 0xfa, 0x10, 0x05},
         {0x75, 0xfa, 0x88, 0x00},
         {0x4d, 0xe0, 0x88, 0x00},
         {0x75, 0xfa, 0x88, 0x00}},
    };
    return changes;
}

const std::vector<Change> &uncharted3() {
    // value to notch and notch to value: the setting shares the conversions of the other sliders, or has its own scale
    static const Bytes to_notch = {0x48, 0x8d, 0x05, 0xdd, 0x63, 0x19, 0x01, 0x48, 0x63, 0x00, 0x48, 0xc1, 0xe0, 0x06,
                                   0x48, 0x8d, 0x0d, 0xcf, 0xd7, 0x1c, 0x01, 0x48, 0x8d, 0x44, 0x01, 0x20, 0xeb, 0x2b};
    static const Bytes to_value = {0x48, 0x8d, 0x0d, 0xa6, 0x62, 0x19, 0x01, 0x48, 0x63, 0x09, 0x48,
                                   0xc1, 0xe1, 0x06, 0x48, 0x8d, 0x15, 0x98, 0xd6, 0x1c, 0x01, 0x48,
                                   0x8d, 0x4c, 0x0a, 0x20, 0xc5, 0xf8, 0x28, 0xda, 0xeb, 0x36};
    static const std::vector<Change> changes = {
        {{0xc5, 0xfa, 0x10, 0x15, 0xf7, 0xdc, 0xb1, 0x00},
         {0xc5, 0xf8, 0x2e, 0xd0, 0x73, 0x51, 0x48, 0x8b, 0x05},
         {0xc5, 0xf8, 0x2e, 0xd0, 0xeb, 0x51, 0x48, 0x8b, 0x05},
         {0xc5, 0xea, 0x5d, 0xc0, 0xeb, 0x51, 0x48, 0x8b, 0x05}},
        {{0x81, 0xf9, 0xd6, 0xc2, 0xba, 0x1a, 0x75, 0x47},
         to_notch,
         {0x6b, 0x05, 0xdd, 0x63, 0x19, 0x01, 0x40, 0x48, 0x8d, 0x0d, 0xf6, 0xd7, 0x1c, 0x01,
          0x48, 0x01, 0xc8, 0xf3, 0x0f, 0x59, 0x0d, 0x13, 0xc1, 0xb4, 0xff, 0xeb, 0x2c, 0x90},
         to_notch},
        {{0x3d, 0xd6, 0xc2, 0xba, 0x1a, 0x75, 0x20},
         to_value,
         {0x6b, 0x0d, 0xa6, 0x62, 0x19, 0x01, 0x40, 0x48, 0x8d, 0x15, 0xbf, 0xd6, 0x1c, 0x01, 0x48, 0x01,
          0xd1, 0xc5, 0xf8, 0x28, 0xda, 0xf3, 0x0f, 0x59, 0x0d, 0xd8, 0xbf, 0xb4, 0xff, 0xeb, 0x37, 0x90},
         to_value},
    };
    return changes;
}

// All or nothing.
bool apply(unsigned char *image, uint64_t size, const std::vector<Change> &changes, const char *game) {
    std::vector<uint64_t> places;
    for (const Change &change : changes) {
        const uint64_t at = find_place(image, size, change);
        if (at == kNotFound) return false;
        places.push_back(at);
    }
    for (size_t i = 0; i < changes.size(); ++i)
        std::memcpy(image + places[i], changes[i].now.data(), changes[i].now.size());
    std::printf("%s: the aim sensitivity slider goes from 0 to 1.0 as on PS3; a saved value above that counts as 1.0\n",
                game);
    std::fflush(stdout);
    return true;
}

}  // namespace

bool install_aim_sensitivity(unsigned char *image, uint64_t size) {
    const char *stretched = std::getenv("UNCHARTED_AIM_SENSITIVITY_STRETCHED");
    if (stretched && std::strcmp(stretched, "1") == 0) return false;
    return apply(image, size, uncharted3(), "Uncharted 3") || apply(image, size, uncharted2(), "Uncharted 2");
}

}  // namespace u3fix
