// Uncharted 3 1.02: keep the weapon reticle at PS3's 1x HUD canvas size at any display resolution.
//
// The vector reticle renderer reads the current display width and height and multiplies the
// 1280x720 HUD canvas coordinates by (width * 2/3) / 1280 and (height * 2/3) / 720. At 1920x1080
// that factor is 1.0, matching PS3; at 1440p or 4K it inflates the reticle (1.333x / 2.0x) and at
// 720p it shrinks it (0.667x). Loading the PS4 reference size 1920x1080 directly keeps the reticle
// at 1.0x across all resolutions. GOW3_U3_RETICLE_SCALE=0 disables this fix.
#include "u3fix.h"
#include "u3fix_hook.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace u3fix {

namespace {

// lea rax,[rip+0xc7e943]; mov ecx,[rax+8]; mov eax,[rax+0xc]; vxorps ...
constexpr unsigned char kSite[] = {0x48, 0x8d, 0x05, 0x43, 0xe9, 0xc7, 0x00, 0x8b,
                                   0x48, 0x08, 0x8b, 0x40, 0x0c, 0xc5, 0xf8, 0x57};
// mov ecx,1920; mov eax,1080; nop dword ptr [rax]
constexpr unsigned char kPatch[] = {0xb9, 0x80, 0x07, 0x00, 0x00, 0xb8, 0x38, 0x04,
                                    0x00, 0x00, 0x0f, 0x1f, 0x00};

}  // namespace

bool install_reticle_scale(unsigned char *image, uint64_t size) {
    const char *env = std::getenv("GOW3_U3_RETICLE_SCALE");
    if (env && env[0] == '0') return false;
    const uint64_t at = find_unique(image, size, kSite, sizeof(kSite));
    if (at == kNotFound) return false;
    std::memcpy(image + at, kPatch, sizeof(kPatch));
    std::printf("Uncharted 3: reticle uses PS3 1x HUD scale at any resolution (%#llx, "
                "GOW3_U3_RETICLE_SCALE=0: off)\n",
                static_cast<unsigned long long>(at));
    std::fflush(stdout);
    return true;
}

}  // namespace u3fix
