// SPDX-License-Identifier: GPL-2.0-or-later
#include <cstdio>
#include <cstring>
#include "common/assert.h"
#include "shader_recompiler/resource.h"
#include "video_core/amdgpu/pixel_format.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_null_resources.h"
#include "video_core/renderer_vulkan/vk_platform.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"

namespace Vulkan {

namespace {

constexpr std::array<vk::Format, 6> Formats{
    vk::Format::eR8G8B8A8Unorm, vk::Format::eR8G8B8A8Uint, vk::Format::eR8G8B8A8Sint,
    vk::Format::eR32Sfloat,     vk::Format::eR32Uint,     vk::Format::eR32Sint,
};

} // namespace

NullResources::NullResources(const Instance& instance, Scheduler& scheduler)
    : buffer{instance, 0, BufferSize, VideoCore::MemoryType::HostUncached, "null buffer"} {
    std::memset(buffer.mapped_data.data(), 0, buffer.mapped_data.size());
    buffer.Flush(0, BufferSize);

    const vk::Device device = instance.GetDevice();
    const auto limits = instance.GetPhysicalDevice().getProperties().limits;
    // Any sample count above 1 gives Metal its multisampled texture type; 4 is the common one.
    const auto ms_samples = [&](bool integer) {
        const vk::SampleCountFlags counts = integer ? limits.sampledImageIntegerSampleCounts
                                                    : limits.sampledImageColorSampleCounts;
        return (counts & vk::SampleCountFlagBits::e4) ? vk::SampleCountFlagBits::e4
                                                      : vk::SampleCountFlagBits::e2;
    };

    std::vector<vk::Image> created;
    for (u32 dim = 0; dim < NumDims; ++dim) {
        for (u32 format = 0; format < NumFormats; ++format) {
            const bool ms = dim == D2Ms;
            if (ms && format >= R32Float) {
                continue; // multisampled images are only sampled, never used for atomics
            }
            vk::ImageUsageFlags usage =
                vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst;
            if (!ms) {
                usage |= vk::ImageUsageFlagBits::eStorage;
            }
            auto& image = images[dim][format];
            image.device = device;
            image.allocator = instance.GetAllocator();
            image.Create(vk::ImageCreateInfo{
                .imageType = dim == D1   ? vk::ImageType::e1D
                             : dim == D3 ? vk::ImageType::e3D
                                         : vk::ImageType::e2D,
                .format = Formats[format],
                .extent = {1, 1, 1},
                .mipLevels = 1,
                .arrayLayers = 1,
                .samples = ms ? ms_samples(format != Unorm) : vk::SampleCountFlagBits::e1,
                .tiling = vk::ImageTiling::eOptimal,
                .usage = usage,
                .initialLayout = vk::ImageLayout::eUndefined,
            });
            created.push_back(image.image);
        }
    }

    const auto make_view = [&](View view, Dim dim, vk::ImageViewType type) {
        for (u32 format = 0; format < NumFormats; ++format) {
            if (!images[dim][format]) {
                continue;
            }
            views[view][format] = Check<"null image view">(device.createImageViewUnique({
                .image = images[dim][format].image,
                .viewType = type,
                .format = Formats[format],
                .subresourceRange{
                    .aspectMask = vk::ImageAspectFlagBits::eColor,
                    .baseMipLevel = 0,
                    .levelCount = 1,
                    .baseArrayLayer = 0,
                    .layerCount = 1,
                },
            }));
        }
    };
    make_view(V1D, D1, vk::ImageViewType::e1D);
    make_view(V1DArray, D1, vk::ImageViewType::e1DArray);
    make_view(V2D, D2, vk::ImageViewType::e2D);
    make_view(V2DArray, D2, vk::ImageViewType::e2DArray);
    make_view(V3D, D3, vk::ImageViewType::e3D);
    make_view(V2DMs, D2Ms, vk::ImageViewType::e2D);

    // Zero once and leave in the general layout (valid for sampling and storage alike).
    scheduler.EndRendering();
    scheduler.Record([created](vk::CommandBuffer cmdbuf) {
        const vk::ImageSubresourceRange range{
            .aspectMask = vk::ImageAspectFlagBits::eColor,
            .baseMipLevel = 0,
            .levelCount = 1,
            .baseArrayLayer = 0,
            .layerCount = 1,
        };
        std::vector<vk::ImageMemoryBarrier2> barriers;
        for (const vk::Image image : created) {
            barriers.push_back({
                .srcStageMask = vk::PipelineStageFlagBits2::eNone,
                .srcAccessMask = vk::AccessFlagBits2::eNone,
                .dstStageMask = vk::PipelineStageFlagBits2::eTransfer,
                .dstAccessMask = vk::AccessFlagBits2::eTransferWrite,
                .oldLayout = vk::ImageLayout::eUndefined,
                .newLayout = vk::ImageLayout::eTransferDstOptimal,
                .image = image,
                .subresourceRange = range,
            });
        }
        cmdbuf.pipelineBarrier2({.imageMemoryBarrierCount = u32(barriers.size()),
                                 .pImageMemoryBarriers = barriers.data()});
        for (const vk::Image image : created) {
            cmdbuf.clearColorImage(image, vk::ImageLayout::eTransferDstOptimal,
                                   vk::ClearColorValue{}, range);
        }
        for (auto& barrier : barriers) {
            barrier.srcStageMask = vk::PipelineStageFlagBits2::eTransfer;
            barrier.srcAccessMask = vk::AccessFlagBits2::eTransferWrite;
            barrier.dstStageMask = vk::PipelineStageFlagBits2::eAllCommands;
            barrier.dstAccessMask =
                vk::AccessFlagBits2::eShaderRead | vk::AccessFlagBits2::eShaderWrite;
            barrier.oldLayout = vk::ImageLayout::eTransferDstOptimal;
            barrier.newLayout = vk::ImageLayout::eGeneral;
        }
        cmdbuf.pipelineBarrier2({.imageMemoryBarrierCount = u32(barriers.size()),
                                 .pImageMemoryBarriers = barriers.data()});
    });
    std::printf("GPU: no null descriptors on this device; empty bindings get zero placeholders "
                "(%zu images, %llu KiB buffer)\n",
                created.size(), static_cast<unsigned long long>(BufferSize / 1024));
}

NullResources::~NullResources() = default;

vk::Buffer NullResources::Buffer() const {
    return buffer.Handle();
}

vk::ImageView NullResources::ImageView(const AmdGpu::Image& sharp,
                                       const Shader::ImageResource& desc, bool storage) const {
    // The same choices the SPIR-V backend makes for this binding (spirv_emit_context.cpp,
    // ImageType / DefineImagesAndSamplers): view type from the T#, sampled type from its number
    // class, and a 32-bit single-channel format for atomics.
    View view = V2D;
    switch (sharp.GetViewType(desc.is_array)) {
    case AmdGpu::ImageType::Color1D:
        view = V1D;
        break;
    case AmdGpu::ImageType::Color1DArray:
        view = V1DArray;
        break;
    case AmdGpu::ImageType::Color2DArray:
    case AmdGpu::ImageType::Cube:
        view = V2DArray;
        break;
    case AmdGpu::ImageType::Color2DMsaa:
    case AmdGpu::ImageType::Color2DMsaaArray:
        view = storage ? V2D : V2DMs;
        break;
    case AmdGpu::ImageType::Color3D:
        view = V3D;
        break;
    default:
        break;
    }
    const auto number_class = AmdGpu::GetNumberClass(sharp.GetNumberFmt());
    const bool atomic = desc.is_atomic && view != V2DMs;
    Format format = atomic ? R32Float : Unorm;
    if (number_class == AmdGpu::NumberClass::Uint) {
        format = atomic ? R32Uint : Uint;
    } else if (number_class == AmdGpu::NumberClass::Sint) {
        format = atomic ? R32Sint : Sint;
    }
    return *views[view][format];
}

} // namespace Vulkan
