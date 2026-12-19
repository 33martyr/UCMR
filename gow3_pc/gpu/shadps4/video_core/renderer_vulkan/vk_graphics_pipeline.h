// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <algorithm>
#include <cstring>

#include <boost/container/static_vector.hpp>
#include <xxhash.h>

#include "shader_recompiler/frontend/fetch_shader.h"
#include "video_core/amdgpu/regs_color.h"
#include "video_core/amdgpu/regs_depth.h"
#include "video_core/amdgpu/regs_primitive.h"
#include "video_core/renderer_vulkan/vk_pipeline_common.h"
#include "video_core/renderer_vulkan/vk_render_pass_merges.h"

namespace VideoCore {
class BufferCache;
class TextureCache;
} // namespace VideoCore

namespace Vulkan {

static constexpr u32 MaxShaderStages = static_cast<u32>(Shader::SwStage::NumLogicalStages);
static constexpr u32 MaxVertexBufferCount = 32;

/// gow3 (GOW3_COLORLESS_JOIN, see RenderPassMergeEnabled): a draw that writes no colour joins the
/// open render pass of the draw before it, with a pipeline variant that has that pass's colour
/// formats and write mask 0 (Rasterizer::DrawRecord, PipelineCache::ColorJoinVariant).
inline bool ColorlessJoinEnabled() {
    static const bool on = RenderPassMergeEnabled("GOW3_COLORLESS_JOIN");
    return on;
}

class Instance;
class Scheduler;
class DescriptorHeap;

template <typename T>
using VertexInputs = boost::container::static_vector<T, MaxVertexBufferCount>;

/// gow3 18 Dec 2026 (GOW3_TRIM_EMPTY_TARGETS, see RenderPassMergeEnabled): colour slots behind the
/// last one with a target are left out of the pipeline and the render pass. A depth-only draw
/// has as many slots as its pixel shader exports, all empty, so Uncharted 1's depth prepass, where
/// that count changes from material to material, was about 100 render passes instead of one.
inline bool TrimEmptyTargetsEnabled() {
    static const bool on = RenderPassMergeEnabled("GOW3_TRIM_EMPTY_TARGETS");
    return on;
}

/// gow3 18 Dec 2026 (GOW3_MOTION_JOIN, see RenderPassMergeEnabled): a draw without object motion
/// joins the open render pass that differs only by the motion attachment, with a pipeline variant
/// that leaves that attachment alone (PipelineCache::MotionJoinVariant). Part of the colourless join:
/// off when that is off.
inline bool MotionJoinEnabled() {
    static const bool on = ColorlessJoinEnabled() && RenderPassMergeEnabled("GOW3_MOTION_JOIN");
    return on;
}

struct GraphicsPipelineKey {
    std::array<size_t, MaxShaderStages> stage_hashes;
    std::array<vk::Format, MaxVertexBufferCount> vertex_buffer_formats;
    u32 patch_control_points;
    u32 num_color_attachments;
    std::array<Shader::PsColorBuffer, AmdGpu::NUM_COLOR_BUFFERS> color_buffers;
    std::array<AmdGpu::BlendControl, AmdGpu::NUM_COLOR_BUFFERS> blend_controls;
    std::array<vk::ColorComponentFlags, AmdGpu::NUM_COLOR_BUFFERS> write_masks;
    AmdGpu::ColorBufferMask cb_shader_mask;
    AmdGpu::ColorControl::LogicOp logic_op;
    u8 num_samples;
    u8 depth_samples;
    std::array<u8, AmdGpu::NUM_COLOR_BUFFERS> color_samples;
    u32 mrt_mask;
    u32 motion_vectors = 0;
    struct {
        AmdGpu::DepthBuffer::ZFormat z_format : 2;
        AmdGpu::DepthBuffer::StencilFormat stencil_format : 1;
        u32 depth_clamp_enable : 1;
        // gow3: Uncharted 3 wall emblem decal (WallEmblemDraw): 1 blended over the wall, 2 left
        // out, 3 painted into the wall. Unused bits before, so cached keys stay valid.
        u32 wall_emblem : 2;
    };
    struct {
        AmdGpu::PrimitiveType prim_type : 5;
        AmdGpu::PolygonMode polygon_mode : 2;
        AmdGpu::ClipSpace clip_space : 1;
        AmdGpu::ProvokingVtxLast provoking_vtx_last : 1;
        u32 depth_clip_enable : 1;
    };

    GraphicsPipelineKey() {
        std::memset(static_cast<void*>(this), 0, sizeof(*this));
    }
    // gow3 19 Dec 2026: every byte, with the padding: the key is hashed, compared and stored as raw bytes. A
    // copy made by the compiler goes member by member and leaves out the padding, which then holds whatever
    // was on the stack. Pipelines the warm-up had loaded were kept under such keys, not found, and built again
    // in play (Uncharted 3 multiplayer on macOS, 80 seconds of running around: about 620, with this 140).
    GraphicsPipelineKey(const GraphicsPipelineKey& other) noexcept {
        std::memcpy(static_cast<void*>(this), &other, sizeof(*this));
    }
    GraphicsPipelineKey& operator=(const GraphicsPipelineKey& other) noexcept {
        std::memmove(static_cast<void*>(this), &other, sizeof(*this));
        return *this;
    }

    /// The number of colour slots the pipeline and its render pass declare.
    u32 NumPassColors() const {
        u32 count = num_color_attachments;
        if (TrimEmptyTargetsEnabled()) {
            while (count > 0 &&
                   color_buffers[count - 1].data_format == AmdGpu::DataFormat::FormatInvalid) {
                --count;
            }
        }
        return count;
    }

    bool operator==(const GraphicsPipelineKey& key) const noexcept {
        return std::memcmp(this, &key, sizeof(key)) == 0;
    }

    void Serialize(Serialization::Archive& ar) const;
    bool Deserialize(Serialization::Archive& ar);
};

class GraphicsPipeline : public Pipeline {
public:
    struct SerializationSupport {
        VertexInputs<vk::VertexInputAttributeDescription> vertex_attributes{};
        VertexInputs<vk::VertexInputBindingDescription> vertex_bindings{};
        VertexInputs<vk::VertexInputBindingDivisorDescriptionEXT> divisors{};
        vk::PipelineMultisampleStateCreateInfo multisampling{};
        std::vector<u32> tcs{};
        std::vector<u32> tes{};
        std::vector<u32> fragment{};

        void Serialize(Serialization::Archive& ar) const;
        bool Deserialize(Serialization::Archive& ar);
    };

    GraphicsPipeline(const Instance& instance, Scheduler& scheduler, DescriptorHeap& desc_heap,
                     const Shader::Profile& profile, const GraphicsPipelineKey& key,
                     vk::PipelineCache pipeline_cache,
                     std::span<const Shader::Info*, MaxShaderStages> stages,
                     std::span<const Shader::RuntimeInfo, MaxShaderStages> runtime_infos,
                     std::optional<const Shader::Gcn::FetchShaderData> fetch_shader,
                     std::span<const vk::ShaderModule> modules, SerializationSupport& sdata,
                     bool preloading);
    ~GraphicsPipeline();

    // gow3: switch from compiler-owned snapshots to live stage data on publication.
    void PublishStages(std::span<const Shader::Info*, MaxShaderStages> infos) {
        std::ranges::copy(infos, stages.begin());
    }

    const std::optional<const Shader::Gcn::FetchShaderData>& GetFetchShader() const noexcept {
        return fetch_shader;
    }

    const GraphicsPipelineKey& GetGraphicsKey() const {
        return key;
    }

    /// gow3: second draw squaring a self-scaled MIN/MAX blend, or null (vk_blend_rewrite.h).
    vk::Pipeline SquarePassHandle() const noexcept {
        return *square_pipeline;
    }

    /// Gets the attributes and bindings for vertex inputs.
    template <typename Attribute, typename Binding>
    void GetVertexInputs(VertexInputs<Attribute>& attributes, VertexInputs<Binding>& bindings,
                         VertexInputs<vk::VertexInputBindingDivisorDescriptionEXT>& divisors,
                         VertexInputs<AmdGpu::Buffer>& guest_buffers, u32 step_rate_0,
                         u32 step_rate_1) const;

public:
    /// gow3 (#40): the driver refused this pipeline, even without the pipeline cache: draws that
    /// need it are skipped (PipelineCache hands out nullptr for it).
    bool Failed() const {
        return !pipeline;
    }

private:
    void BuildDescSetLayout(bool preloading);

public:
    /// gow3 (GOW3_COLORLESS_JOIN): what a variant with other colour formats is built from.
    std::array<Shader::RuntimeInfo, MaxShaderStages> join_runtime_infos{};
    std::array<vk::ShaderModule, MaxShaderStages> join_modules{};

private:
    GraphicsPipelineKey key;
    std::optional<const Shader::Gcn::FetchShaderData> fetch_shader{};
    vk::UniquePipeline square_pipeline;
};

struct ClipDistanceShaderKey {
    std::array<std::tuple<u8, u8>, 8> clip_locations;

    bool operator==(const ClipDistanceShaderKey& key) const noexcept {
        return std::memcmp(this, &key, sizeof(key)) == 0;
    }
};

} // namespace Vulkan

template <>
struct std::hash<Vulkan::GraphicsPipelineKey> {
    std::size_t operator()(const Vulkan::GraphicsPipelineKey& key) const noexcept {
        return XXH3_64bits(&key, sizeof(key));
    }
};

template <>
struct std::hash<Vulkan::ClipDistanceShaderKey> {
    std::size_t operator()(const Vulkan::ClipDistanceShaderKey& key) const noexcept {
        return XXH3_64bits(&key, sizeof(key));
    }
};
