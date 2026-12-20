// The stored driver pipeline cache: what comes back is what was stored, or nothing.

#undef NDEBUG
#include <cassert>
#include <cstdio>
#include <vector>

#include "video_core/renderer_vulkan/vk_driver_cache_blob.h"

int main() {
    std::vector<std::uint8_t> data(1000);
    for (std::size_t i = 0; i < data.size(); ++i) {
        data[i] = std::uint8_t(i * 7);
    }
    auto sealed = data;
    Vulkan::SealDriverCache(sealed);

    auto opened = sealed;
    assert(Vulkan::OpenDriverCache(opened) && opened == data);

    for (const std::size_t at : {std::size_t{0}, std::size_t{500}, sealed.size() - 1}) {
        auto damaged = sealed;
        damaged[at] ^= 1;
        assert(!Vulkan::OpenDriverCache(damaged) && damaged.empty());
    }
    auto cut = sealed;
    cut.resize(600);
    assert(!Vulkan::OpenDriverCache(cut) && cut.empty());

    std::vector<std::uint8_t> nothing;
    assert(!Vulkan::OpenDriverCache(nothing));
    Vulkan::SealDriverCache(nothing);
    assert(!Vulkan::OpenDriverCache(nothing));

    std::vector<std::uint8_t> large(Vulkan::MaxDriverCacheBytes + 1);
    Vulkan::SealDriverCache(large);
    assert(!Vulkan::OpenDriverCache(large) && large.empty());

    std::puts("driver cache blob: ok");
}
