// SPDX-FileCopyrightText: Copyright 2026 gow3_pc
// SPDX-License-Identifier: GPL-2.0-or-later

#include <memory>
#include <mutex>
#include <unordered_map>

#include "gow3_toggles.h"
#include "video_core/renderer_vulkan/vk_common.h"
#include "video_core/renderer_vulkan/vk_encoder_stats.h"

namespace Vulkan::EncoderStats {
namespace {

using Dispatcher = std::remove_reference_t<decltype(VULKAN_HPP_DEFAULT_DISPATCHER)>;

struct State {
    Model model;
    Counts counts;
};

/// The state of a command buffer. One thread records a command buffer at a time, so only the
/// table needs the lock; the last one a thread used is kept for the next command.
State& StateOf(VkCommandBuffer cmdbuf) {
    thread_local VkCommandBuffer last_cmdbuf = VK_NULL_HANDLE;
    thread_local State* last_state = nullptr;
    if (cmdbuf == last_cmdbuf && last_state) {
        return *last_state;
    }
    static std::mutex mutex;
    static std::unordered_map<VkCommandBuffer, std::unique_ptr<State>> states;
    std::scoped_lock lock{mutex};
    auto& state = states[cmdbuf];
    if (!state) {
        state = std::make_unique<State>();
    }
    last_cmdbuf = cmdbuf;
    last_state = state.get();
    return *state;
}

void Publish(Counts& counts) {
    for (std::size_t i = 0; i < counts.started.size(); ++i) {
        Gow3Stats::metal_encoders[i].fetch_add(counts.started[i], std::memory_order_relaxed);
    }
    for (std::size_t i = 0; i < counts.compute_ended_by.size(); ++i) {
        Gow3Stats::compute_encoders_ended_by[i].fetch_add(counts.compute_ended_by[i],
                                                          std::memory_order_relaxed);
    }
    for (std::size_t i = 0; i < counts.resumed_after.size(); ++i) {
        Gow3Stats::passes_resumed_after[i].fetch_add(counts.resumed_after[i],
                                                     std::memory_order_relaxed);
    }
    counts = {};
}

void Note(VkCommandBuffer cmdbuf, Event event, std::uint64_t attachments = 0) {
    State& state = StateOf(cmdbuf);
    state.model.On(event, state.counts, attachments);
    if (event == Event::End) {
        Publish(state.counts);
    }
}

/// One dispatcher entry, replaced by a function that notes the event and calls the driver's.
template <auto Member, Event event>
struct Hook;

template <typename Result, typename... Args,
          Result (VKAPI_PTR* Dispatcher::*Member)(VkCommandBuffer, Args...), Event event>
struct Hook<Member, event> {
    static inline Result (VKAPI_PTR* real)(VkCommandBuffer, Args...) = nullptr;

    static VKAPI_ATTR Result VKAPI_CALL Call(VkCommandBuffer cmdbuf, Args... args) {
        // Noted before the driver runs the command.
        Note(cmdbuf, event);
        return real(cmdbuf, args...);
    }

    static void Install(Dispatcher& dispatcher) {
        if (dispatcher.*Member && dispatcher.*Member != &Call) {
            real = dispatcher.*Member;
            dispatcher.*Member = &Call;
        }
    }
};

/// The attachments of a render pass as one value (image views and size).
std::uint64_t AttachmentsOf(const VkRenderingInfo* info) {
    std::uint64_t hash = 0xcbf29ce484222325ull;
    const auto mix = [&hash](std::uint64_t value) { hash = (hash ^ value) * 0x100000001b3ull; };
    mix(info->renderArea.extent.width);
    mix(info->renderArea.extent.height);
    mix(info->layerCount);
    mix(info->colorAttachmentCount);
    for (std::uint32_t i = 0; i < info->colorAttachmentCount; ++i) {
        mix(std::uint64_t(info->pColorAttachments[i].imageView));
    }
    mix(info->pDepthAttachment ? std::uint64_t(info->pDepthAttachment->imageView) : 0);
    mix(info->pStencilAttachment ? std::uint64_t(info->pStencilAttachment->imageView) : 0);
    return hash;
}

template <auto Member>
struct BeginRenderingHook {
    static inline PFN_vkCmdBeginRendering real = nullptr;

    static VKAPI_ATTR void VKAPI_CALL Call(VkCommandBuffer cmdbuf, const VkRenderingInfo* info) {
        Note(cmdbuf, Event::BeginRendering, AttachmentsOf(info));
        real(cmdbuf, info);
    }

    static void Install(Dispatcher& dispatcher) {
        if (dispatcher.*Member && dispatcher.*Member != &Call) {
            real = dispatcher.*Member;
            dispatcher.*Member = &Call;
        }
    }
};

} // namespace

void Install() {
    if (!Gow3Stats::enabled) {
        return; // no hooks, no cost, without the performance log's 5 s lines
    }
    Dispatcher& d = VULKAN_HPP_DEFAULT_DISPATCHER;
    BeginRenderingHook<&Dispatcher::vkCmdBeginRendering>::Install(d);
    BeginRenderingHook<&Dispatcher::vkCmdBeginRenderingKHR>::Install(d);
    Hook<&Dispatcher::vkCmdEndRendering, Event::EndRendering>::Install(d);
    Hook<&Dispatcher::vkCmdEndRenderingKHR, Event::EndRendering>::Install(d);
    Hook<&Dispatcher::vkCmdDispatch, Event::Compute>::Install(d);
    Hook<&Dispatcher::vkCmdDispatchBase, Event::Compute>::Install(d);
    Hook<&Dispatcher::vkCmdDispatchIndirect, Event::Compute>::Install(d);
    Hook<&Dispatcher::vkCmdFillBuffer, Event::Compute>::Install(d);
    Hook<&Dispatcher::vkCmdCopyBuffer, Event::Copy>::Install(d);
    Hook<&Dispatcher::vkCmdCopyImage, Event::Copy>::Install(d);
    Hook<&Dispatcher::vkCmdCopyBufferToImage, Event::Copy>::Install(d);
    Hook<&Dispatcher::vkCmdCopyImageToBuffer, Event::Copy>::Install(d);
    Hook<&Dispatcher::vkCmdUpdateBuffer, Event::Copy>::Install(d);
    Hook<&Dispatcher::vkCmdBlitImage, Event::Other>::Install(d);
    Hook<&Dispatcher::vkCmdResolveImage, Event::Other>::Install(d);
    Hook<&Dispatcher::vkCmdClearColorImage, Event::Other>::Install(d);
    Hook<&Dispatcher::vkCmdClearDepthStencilImage, Event::Other>::Install(d);
    Hook<&Dispatcher::vkCmdPipelineBarrier, Event::Barrier>::Install(d);
    Hook<&Dispatcher::vkCmdPipelineBarrier2, Event::Barrier>::Install(d);
    Hook<&Dispatcher::vkCmdPipelineBarrier2KHR, Event::Barrier>::Install(d);
    Hook<&Dispatcher::vkEndCommandBuffer, Event::End>::Install(d);
}

} // namespace Vulkan::EncoderStats
