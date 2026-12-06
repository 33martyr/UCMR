// reticle_scale.cpp: keep Uncharted 3 weapon reticles at 1080p-reference HUD scale at any resolution.
#include "u3fix_hook.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace u3fix {

namespace {

// Site in the vector reticle draw path that reads display width/height to compute
// (w * 2/3 / 1280, h * 2/3 / 720), inflating reticles above 1080p and shrinking them below.
constexpr unsigned char kDisplaySizeLoad[] = {
    0x48, 0x8d, 0x05, 0x43, 0xe9, 0xc7, 0x00,  // lea rax, [rip + ...]
    0x8b, 0x48, 0x08,                          // mov ecx, [rax + 8]
    0x8b, 0x40, 0x0c,                          // mov eax, [rax + 12]
    0xc5, 0xf8, 0x57,                          // vxorps ...
};

}  // namespace

bool install_reticle_scale(unsigned char *image, uint64_t size) {
    if (const char *env = std::getenv("GOW3_U3_RETICLE_SCALE"); env && env[0] == '0') return false;
    const uint64_t at = find_unique(image, size, kDisplaySizeLoad, sizeof(kDisplaySizeLoad));
    if (at == kNotFound) return false;

    // Load the 1920x1080 reference dimensions directly into ecx and eax (10 bytes + 3 NOPs).
    constexpr unsigned char kRef1080p[13] = {
        0xb9, 0x80, 0x07, 0x00, 0x00,  // mov ecx, 1920
        0xb8, 0x38, 0x04, 0x00, 0x00,  // mov eax, 1080
        0x90, 0x90, 0x90,
    };
    std::memcpy(image + at, kRef1080p, sizeof(kRef1080p));
    std::printf("Uncharted 3: reticle HUD scale anchored to 1920x1080 (%#llx)\n",
                static_cast<unsigned long long>(at));
    std::fflush(stdout);
    return true;
}

}  // namespace u3fix
