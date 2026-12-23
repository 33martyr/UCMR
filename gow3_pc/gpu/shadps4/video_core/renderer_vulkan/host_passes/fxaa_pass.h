// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "video_core/renderer_vulkan/vk_common.h"
#include "video_core/texture_cache/image.h"

namespace Vulkan::HostPasses {

/// gow3: FXAA of a finished 8-bit frame (host_shaders/fxaa.comp).
class FxaaPass {
public:
    void Create(vk::Device device, VmaAllocator allocator);

    /// Whether the result image has this size already; Resize needs an idle GPU.
    [[nodiscard]] bool Fits(vk::Extent2D size) const { return output_image && size == output_size; }
    void Resize(vk::Extent2D size);

    /// Reads `input` (display values in shader-read-only layout, as large as the result image).
    /// The returned RGBA8 image is ready to be copied from, in the general layout.
    vk::Image Render(vk::CommandBuffer cmdbuf, vk::ImageView input);

private:
    vk::Device device{};
    VmaAllocator allocator{};
    vk::Extent2D output_size{};
    VideoCore::UniqueImage output_image;
    vk::UniqueImageView output_view;
    vk::UniqueSampler sampler;
    vk::UniqueDescriptorSetLayout descriptor_layout;
    vk::UniquePipelineLayout pipeline_layout;
    vk::UniquePipeline pipeline;
};

} // namespace Vulkan::HostPasses
