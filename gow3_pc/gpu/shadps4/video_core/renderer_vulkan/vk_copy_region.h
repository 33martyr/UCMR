// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <algorithm>
#include <cstdint>
#include <vulkan/vulkan.hpp>
#include <vulkan/vulkan_format_traits.hpp>

namespace Vulkan {

// gow3 12 Dec 2026: keeps an image copy inside both images, as vkCmdCopyImage requires.
//
// Bug report: a U3 co-op player on an RTX 5060 Ti crashed twice at the same point of a match:
// once a device loss, once NVIDIA's driver reading through a null pointer while it recorded
// the copy that TextureCache::ExpandImage makes.
//
// What went wrong: that copy (Runtime::CopyImage) took its size from the image descriptions,
// not from the images Vulkan holds. A 2D image expanded into a 3D one (or the reverse) got as
// many layers as the 3D side's depth, whatever the 2D side really has. A copy that reaches
// past an image is undefined; a driver may read memory that is not there.
//
// The region given here is one Runtime::CopyImage builds: offsets 0, base layer 0, extent in
// source texels. Each side is limited to its own mip size, array layers and 3D depth (a 2D
// side's layers stand for the 3D side's depth slices); a block-compressed side is counted in
// whole blocks. A copy that already fits is left exactly as it is. Returns false when nothing
// can be copied: different sample counts, or a mip level one of the images does not have.
inline bool FitCopyRegion(vk::ImageCopy& region, const vk::ImageCreateInfo& src,
                          const vk::ImageCreateInfo& dst) {
    const std::uint32_t src_mip = region.srcSubresource.mipLevel;
    const std::uint32_t dst_mip = region.dstSubresource.mipLevel;
    if (src.samples != dst.samples || src_mip >= src.mipLevels || dst_mip >= dst.mipLevels) {
        return false;
    }
    const auto mip_size = [](std::uint32_t size, std::uint32_t mip) {
        return std::max(size >> mip, 1u);
    };
    const auto src_block = vk::blockExtent(src.format);
    const auto dst_block = vk::blockExtent(dst.format);
    // The largest source extent along one axis: the source mip itself, and as many source
    // texels as cover the destination mip's blocks (one destination block per source block).
    const auto limit = [&](std::uint32_t extent, std::uint32_t src_size, std::uint32_t dst_size,
                           std::uint32_t axis) {
        const std::uint32_t dst_blocks = (dst_size + dst_block[axis] - 1) / dst_block[axis];
        return std::min({extent, src_size, dst_blocks * src_block[axis]});
    };
    region.extent.width = limit(region.extent.width, mip_size(src.extent.width, src_mip),
                                mip_size(dst.extent.width, dst_mip), 0);
    region.extent.height = limit(region.extent.height, mip_size(src.extent.height, src_mip),
                                 mip_size(dst.extent.height, dst_mip), 1);

    const bool src_3d = src.imageType == vk::ImageType::e3D;
    const bool dst_3d = dst.imageType == vk::ImageType::e3D;
    if (!src_3d && !dst_3d) {
        const std::uint32_t layers =
            std::min({region.srcSubresource.layerCount, src.arrayLayers, dst.arrayLayers});
        region.srcSubresource.layerCount = layers;
        region.dstSubresource.layerCount = layers;
        return true;
    }
    // A 3D side: the copy spans `slices` depth slices of a 3D side, layers of a 2D side.
    const std::uint32_t src_slices = src_3d ? mip_size(src.extent.depth, src_mip) : src.arrayLayers;
    const std::uint32_t dst_slices = dst_3d ? mip_size(dst.extent.depth, dst_mip) : dst.arrayLayers;
    const std::uint32_t asked = src_3d ? region.extent.depth : region.srcSubresource.layerCount;
    const std::uint32_t slices = std::min({asked, src_slices, dst_slices});
    region.extent.depth = slices;
    region.srcSubresource.layerCount = src_3d ? 1 : slices;
    region.dstSubresource.layerCount = dst_3d ? 1 : slices;
    return true;
}

} // namespace Vulkan
