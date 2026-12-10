// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <span>

#include <boost/container/small_vector.hpp>
#include <boost/container/static_vector.hpp>

#include "shader_recompiler/resource.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_pipeline_cache.h"
#include "video_core/renderer_vulkan/vk_pipeline_common.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"

namespace Vulkan {

Pipeline::Pipeline(const Instance& instance_, Scheduler& scheduler_, DescriptorHeap& desc_heap_,
                   const Shader::Profile& profile_, vk::PipelineCache pipeline_cache,
                   bool is_compute_ /*= false*/)
    : instance{instance_}, scheduler{scheduler_}, desc_heap{desc_heap_}, profile{profile_},
      is_compute{is_compute_} {}

Pipeline::~Pipeline() = default;


// gow3 10 Dec 2026 (U1 ruins: the draw recording thread is the limit): the writes and the two
// info arrays they point into are each copied once into the recording chunk, and every write
// is aimed at the copy at the same position. The command reads the same descriptors as with
// each write's infos copied apart, for ~3 copies instead of ~2 per write. False (nothing
// recorded) when a write points elsewhere or the block does not fit a chunk.
static bool PushDescriptorBlock(Scheduler& scheduler, const Pipeline::DescriptorWrites& set_writes,
                                const Pipeline::DescriptorInfos& infos,
                                vk::PipelineBindPoint bind_point, vk::PipelineLayout layout) {
    const auto inside = [](const auto* pointer, u32 count, const auto& array) {
        const auto at = reinterpret_cast<std::uintptr_t>(pointer);
        const auto begin = reinterpret_cast<std::uintptr_t>(array.data());
        return at >= begin && at + u64(count) * sizeof(*pointer) <= begin + array.size_bytes();
    };
    for (const auto& write : set_writes) {
        if (write.pTexelBufferView ||
            (write.pBufferInfo && !inside(write.pBufferInfo, write.descriptorCount, infos.buffers)) ||
            (write.pImageInfo && !inside(write.pImageInfo, write.descriptorCount, infos.images))) {
            return false;
        }
    }
    const size_t bytes = set_writes.size() * sizeof(vk::WriteDescriptorSet) +
                         infos.buffers.size_bytes() + infos.images.size_bytes() + 3 * 64;
    if (bytes + 2048 > RecordChunk::Capacity) {
        return false;
    }
    // One reservation: the data and the command that uses it stay in one chunk.
    scheduler.ReserveRecordData(bytes);
    const auto writes = scheduler.RecordData(std::span<const vk::WriteDescriptorSet>{set_writes});
    const auto buffers = scheduler.RecordData(infos.buffers);
    const auto images = scheduler.RecordData(infos.images);
    auto* patched = const_cast<vk::WriteDescriptorSet*>(writes.data());
    for (size_t i = 0; i < writes.size(); ++i) {
        auto& write = patched[i];
        if (write.pBufferInfo) {
            write.pBufferInfo = buffers.data() + (write.pBufferInfo - infos.buffers.data());
        }
        if (write.pImageInfo) {
            write.pImageInfo = images.data() + (write.pImageInfo - infos.images.data());
        }
    }
    Gow3Ab::Count(Gow3Ab::descriptor_blocks);
    if (Gow3Ab::CheckNow()) {
        // Every write reads the same infos as the rasterizer's own.
        bool same = true;
        for (size_t i = 0; i < writes.size(); ++i) {
            const auto& copy = writes[i];
            const auto& original = set_writes[i];
            same &= copy.descriptorCount == original.descriptorCount &&
                    copy.descriptorType == original.descriptorType &&
                    copy.dstBinding == original.dstBinding &&
                    (copy.pBufferInfo == nullptr) == (original.pBufferInfo == nullptr) &&
                    (copy.pImageInfo == nullptr) == (original.pImageInfo == nullptr) &&
                    (!copy.pBufferInfo ||
                     std::memcmp(copy.pBufferInfo, original.pBufferInfo,
                                 copy.descriptorCount * sizeof(vk::DescriptorBufferInfo)) == 0) &&
                    (!copy.pImageInfo ||
                     std::memcmp(copy.pImageInfo, original.pImageInfo,
                                 copy.descriptorCount * sizeof(vk::DescriptorImageInfo)) == 0);
        }
        Gow3Ab::Checked(same);
    }
    scheduler.Record([bind_point, layout, writes](vk::CommandBuffer cmdbuf) {
        cmdbuf.pushDescriptorSetKHR(bind_point, layout, 0, writes);
    });
    return true;
}

void Pipeline::BindResources(DescriptorWrites& set_writes, const Shader::PushData& push_data,
                             const DescriptorInfos* infos) const {
    const auto bind_point =
        IsCompute() ? vk::PipelineBindPoint::eCompute : vk::PipelineBindPoint::eGraphics;
    const auto stage_flags = IsCompute() ? vk::ShaderStageFlagBits::eCompute : AllGraphicsStageBits;
    const vk::PipelineLayout layout = *pipeline_layout;
    scheduler.Record([layout, stage_flags, push_data](vk::CommandBuffer cmdbuf) {
        cmdbuf.pushConstants(layout, stage_flags, 0u, sizeof(push_data), &push_data);
    });

    // Bind descriptor set.
    if (set_writes.empty()) {
        return;
    }

    if (uses_push_descriptors) {
        if (!scheduler.IsRecordingDeferred()) {
            scheduler.Record([&](vk::CommandBuffer cmdbuf) {
                cmdbuf.pushDescriptorSetKHR(bind_point, layout, 0, set_writes);
            });
            return;
        }
        if (infos && Gow3Ab::descriptor_block.load(std::memory_order_relaxed) &&
            PushDescriptorBlock(scheduler, set_writes, *infos, bind_point, layout)) {
            return;
        }
        // Writes and the infos they point to are laid out in the recording chunk, with the
        // pointers already aimed at those copies: the command only carries a span.
        size_t bytes = set_writes.size() * sizeof(vk::WriteDescriptorSet) + 64;
        for (const auto& write : set_writes) {
            bytes += write.descriptorCount *
                         (sizeof(vk::DescriptorBufferInfo) + sizeof(vk::DescriptorImageInfo) +
                          sizeof(vk::BufferView)) +
                     32;
        }
        scheduler.ReserveRecordData(bytes);
        const auto writes = scheduler.RecordData(std::span<const vk::WriteDescriptorSet>{set_writes});
        auto* patched = const_cast<vk::WriteDescriptorSet*>(writes.data());
        for (size_t i = 0; i < writes.size(); ++i) {
            auto& write = patched[i];
            if (write.pBufferInfo) {
                write.pBufferInfo = scheduler.RecordData(std::span{write.pBufferInfo, write.descriptorCount}).data();
            }
            if (write.pImageInfo) {
                write.pImageInfo = scheduler.RecordData(std::span{write.pImageInfo, write.descriptorCount}).data();
            }
            if (write.pTexelBufferView) {
                write.pTexelBufferView =
                    scheduler.RecordData(std::span{write.pTexelBufferView, write.descriptorCount}).data();
            }
        }
        scheduler.Record([bind_point, layout, writes](vk::CommandBuffer cmdbuf) {
            cmdbuf.pushDescriptorSetKHR(bind_point, layout, 0, writes);
        });
        return;
    }

    // Descriptor set updates are device calls: they stay on this thread.
    const auto desc_set = desc_heap.Commit(*desc_layout);
    for (auto& set_write : set_writes) {
        set_write.dstSet = desc_set;
    }
    instance.GetDevice().updateDescriptorSets(set_writes, {});
    scheduler.Record([bind_point, layout, desc_set](vk::CommandBuffer cmdbuf) {
        cmdbuf.bindDescriptorSets(bind_point, layout, 0, desc_set, {});
    });
}

std::string Pipeline::GetDebugString() const {
    std::string stage_desc;
    for (const auto& stage : stages) {
        if (stage) {
            const auto shader_name = PipelineCache::GetShaderName(stage->hw_stage, stage->pgm_hash);
            if (stage_desc.empty()) {
                stage_desc = shader_name;
            } else {
                stage_desc = fmt::format("{},{}", stage_desc, shader_name);
            }
        }
    }
    return stage_desc;
}

} // namespace Vulkan
