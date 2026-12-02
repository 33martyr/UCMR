// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <array>
#include <memory>
#include <vector>
#include "video_core/amdgpu/resource.h"
#include "video_core/buffer_cache/buffer.h"
#include "video_core/renderer_vulkan/vk_common.h"
#include "video_core/texture_cache/image.h"

namespace Shader {
struct ImageResource;
}

namespace Vulkan {

class Instance;
class Scheduler;

/// gow3 2 Dec 2026 (first macOS boot, Apple M1): bindings with no resource ("null descriptors")
/// need VK_EXT_robustness2's nullDescriptor, which MoltenVK never offers. Without it, an empty
/// buffer slot gets a zero-filled buffer and an empty image slot a 1x1 zero image of the view type
/// and number class the shader declares for it (Metal checks the texture type of every binding).
/// Created only when the device lacks the feature (GOW3_NULL_DESCRIPTOR=0 forces this path on
/// any GPU, to test it with the validation layers).
class NullResources {
public:
    NullResources(const Instance& instance, Scheduler& scheduler);
    ~NullResources();

    /// Zero-filled buffer for uniform, storage and vertex bindings (bind it with VK_WHOLE_SIZE).
    vk::Buffer Buffer() const;
    /// The placeholder view for an image binding the shader declares from `sharp` / `desc`.
    vk::ImageView ImageView(const AmdGpu::Image& sharp, const Shader::ImageResource& desc,
                            bool storage) const;

    static constexpr u64 BufferSize = 64 * 1024; ///< the largest uniform block a draw declares

private:
    enum Dim : u32 { D1, D2, D3, D2Ms, NumDims };
    enum Format : u32 { Unorm, Uint, Sint, R32Float, R32Uint, R32Sint, NumFormats };
    enum View : u32 { V1D, V1DArray, V2D, V2DArray, V3D, V2DMs, NumViews };

    VideoCore::Buffer buffer;
    std::array<std::array<VideoCore::UniqueImage, NumFormats>, NumDims> images;
    std::array<std::array<vk::UniqueImageView, NumFormats>, NumViews> views;
};

} // namespace Vulkan
