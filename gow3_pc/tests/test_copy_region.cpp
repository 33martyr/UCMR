// SPDX-License-Identifier: GPL-2.0-or-later
// Image copies kept inside both images (vk_copy_region.h). No game or Vulkan device needed.
#include <cassert>
#include <cstdio>

#include "video_core/renderer_vulkan/vk_copy_region.h"

using Vulkan::FitCopyRegion;

static vk::ImageCreateInfo Image(vk::ImageType type, vk::Format format, uint32_t w, uint32_t h,
                                 uint32_t d, uint32_t mips, uint32_t layers) {
    vk::ImageCreateInfo ci{};
    ci.imageType = type;
    ci.format = format;
    ci.extent = vk::Extent3D{w, h, d};
    ci.mipLevels = mips;
    ci.arrayLayers = layers;
    ci.samples = vk::SampleCountFlagBits::e1;
    return ci;
}

static vk::ImageCopy Region(uint32_t mip, uint32_t w, uint32_t h, uint32_t d, uint32_t src_layers,
                            uint32_t dst_layers) {
    vk::ImageCopy region{};
    region.srcSubresource = {vk::ImageAspectFlagBits::eColor, mip, 0, src_layers};
    region.dstSubresource = {vk::ImageAspectFlagBits::eColor, mip, 0, dst_layers};
    region.extent = vk::Extent3D{w, h, d};
    return region;
}

int main() {
    constexpr auto e2D = vk::ImageType::e2D;
    constexpr auto e3D = vk::ImageType::e3D;
    constexpr auto rgba = vk::Format::eR8G8B8A8Unorm;
    constexpr auto bc1 = vk::Format::eBc1RgbaUnormBlock;
    constexpr auto r32 = vk::Format::eR32G32Uint; // 8 bytes a texel, as one BC1 block

    // Copies that already fit stay exactly as they are.
    {
        const auto src = Image(e2D, rgba, 256, 128, 1, 9, 4);
        const auto dst = Image(e2D, rgba, 256, 128, 1, 9, 6);
        for (uint32_t mip = 0; mip < 9; ++mip) {
            const auto asked = Region(mip, std::max(256u >> mip, 1u), std::max(128u >> mip, 1u), 1, 4, 4);
            auto region = asked;
            assert(FitCopyRegion(region, src, dst) && region == asked);
        }
        const auto vol = Image(e3D, rgba, 64, 64, 16, 7, 1);
        for (uint32_t mip = 0; mip < 7; ++mip) {
            const uint32_t size = std::max(64u >> mip, 1u);
            const auto asked = Region(mip, size, size, std::max(16u >> mip, 1u), 1, 1);
            auto region = asked;
            assert(FitCopyRegion(region, vol, vol) && region == asked);
        }
        // uncompressed source into a block-compressed image of the same block size: each source
        // texel is one 4x4 block of the destination (TextureCache::ExpandImage's compressed view)
        const auto plain = Image(e2D, r32, 64, 32, 1, 1, 1);
        const auto blocks = Image(e2D, bc1, 256, 128, 1, 1, 1);
        auto region = Region(0, 64, 32, 1, 1, 1);
        assert(FitCopyRegion(region, plain, blocks) && region == Region(0, 64, 32, 1, 1, 1));
        // a mip smaller than one block reaches the edge in whole blocks
        const auto small_blocks = Image(e2D, bc1, 8, 8, 1, 4, 1);
        const auto small_plain = Image(e2D, r32, 2, 2, 1, 4, 1);
        region = Region(3, 1, 1, 1, 1, 1);
        assert(FitCopyRegion(region, small_blocks, small_plain) && region == Region(3, 1, 1, 1, 1, 1));
        region = Region(2, 2, 2, 1, 1, 1);
        assert(FitCopyRegion(region, small_blocks, small_plain) && region == Region(2, 2, 2, 1, 1, 1));
    }

    // A one-layer 2D image expanded into a 16-deep volume was asked for 16 source layers.
    {
        const auto flat = Image(e2D, rgba, 64, 64, 1, 1, 1);
        const auto vol = Image(e3D, rgba, 64, 64, 16, 1, 1);
        auto region = Region(0, 64, 64, 16, 16, 1);
        assert(FitCopyRegion(region, flat, vol) && region == Region(0, 64, 64, 1, 1, 1));
        // and the reverse: a 16-deep volume into a one-layer 2D image
        region = Region(0, 64, 64, 16, 1, 16);
        assert(FitCopyRegion(region, vol, flat) && region == Region(0, 64, 64, 1, 1, 1));
    }

    // Sizes from the larger image are cut to the smaller one, per mip.
    {
        const auto big = Image(e2D, rgba, 128, 128, 1, 8, 1);
        const auto small = Image(e2D, rgba, 64, 32, 1, 8, 1);
        auto region = Region(1, 64, 64, 1, 1, 1);
        assert(FitCopyRegion(region, big, small) && region == Region(1, 32, 16, 1, 1, 1));
        const auto deep = Image(e3D, rgba, 32, 32, 32, 6, 1);
        const auto shallow = Image(e3D, rgba, 32, 32, 4, 6, 1);
        region = Region(1, 16, 16, 16, 1, 1);
        assert(FitCopyRegion(region, deep, shallow) && region == Region(1, 16, 16, 2, 1, 1));
    }

    // Nothing to copy: a mip level one image lacks, different sample counts.
    {
        const auto many = Image(e2D, rgba, 64, 64, 1, 7, 1);
        const auto one = Image(e2D, rgba, 64, 64, 1, 1, 1);
        auto region = Region(3, 8, 8, 1, 1, 1);
        assert(!FitCopyRegion(region, many, one));
        auto msaa = one;
        msaa.samples = vk::SampleCountFlagBits::e4;
        region = Region(0, 64, 64, 1, 1, 1);
        assert(!FitCopyRegion(region, msaa, one));
    }

    std::printf("copy-region-test: ok\n");
    return 0;
}
