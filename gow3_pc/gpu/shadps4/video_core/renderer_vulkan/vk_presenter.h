// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <atomic>
#include <deque>
#include <vector>

#include <condition_variable>

#include "core/libraries/videoout/buffer.h"
#include "video_core/renderer_vulkan/host_passes/fsr_pass.h"
#include "video_core/renderer_vulkan/host_passes/pp_pass.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_runtime.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/renderer_vulkan/vk_swapchain.h"
#include "video_core/renderer_vulkan/vk_unfinished_frames.h"
#include "video_core/texture_cache/texture_cache.h"

namespace Frontend {
class WindowSDL;
}

namespace AmdGpu {
struct Liverpool;
}

namespace Vulkan {

struct Frame {
    u32 width;
    u32 height;
    VmaAllocation allocation;
    vk::Image image;
    vk::ImageView image_view;
    vk::Fence present_done;
    vk::Semaphore ready_semaphore;
    u64 ready_tick;
    bool is_hdr{false};
    bool unfinished{false}; ///< gow3: not to be shown (UnfinishedFrames)
    u8 id{};

};

enum SchedulerType {
    Draw,
    Present,
    CpuFlip,
};

class Rasterizer;

class Presenter {
public:
    Presenter(Frontend::WindowSDL& window, AmdGpu::Liverpool* liverpool);
    ~Presenter();

    HostPasses::PostProcessingPass::Settings& GetPPSettingsRef() {
        return pp_settings;
    }

    HostPasses::FsrPass::Settings& GetFsrSettingsRef() {
        return fsr_settings;
    }

    Frontend::WindowSDL& GetWindow() const {
        return window;
    }

    Rasterizer& GetRasterizer() const {
        return *rasterizer.get();
    }

    const Instance& GetInstance() const {
        return instance;
    }

    bool IsHDRSupported() const {
        return swapchain.HasHDR();
    }

    void SetHDR(bool enable) {
        if (!IsHDRSupported()) {
            return;
        }
        swapchain.SetHDR(enable);
        pp_settings.hdr = enable ? 1 : 0;
    }

    VideoCore::Image& RegisterVideoOutSurface(
        const Libraries::VideoOut::BufferAttributeGroup& attribute, VAddr cpu_address) {
        vo_buffers_addr.emplace_back(cpu_address);
        auto desc = VideoCore::TextureCache::ImageDesc{attribute, cpu_address};
        const auto image_id = texture_cache.FindImage(desc);
        auto& image = texture_cache.GetImage(image_id);
        image.usage.vo_surface = 1u;
        return image;
    }

    bool IsVideoOutSurface(const AmdGpu::ColorBuffer& color_buffer) const;

    /// gow3: split_screen: the local player's screen this frame shows (Uncharted 3 splitscreen,
    /// shim/gow3_split_view.h), -1 for one full view.
    Frame* PrepareFrame(const Libraries::VideoOut::BufferAttributeGroup& attribute,
                        VAddr cpu_address, s32 split_screen = -1);

    Frame* PrepareBlankFrame(bool present_thread);

    void Present(Frame* frame, bool is_reusing_frame = false, bool is_game_frame = true);
    /// Draws a finished frame into the window's next image ahead of its Present, which then only shows it.
    void DrawEarly(Frame* frame);
    /// gow3: a black frame with the loading screen (Gow3Overlay::SetLoading) only.
    void PresentLoadingFrame();
    Frame* PrepareLastFrame();
    /// gow3: whether the frame being prepared is not to be shown (UnfinishedFrames).
    bool HoldUnfinishedFrame();

    /// gow3: preparing a frame waited over 1 ms for a free presentation frame (count).
    u32 LongFrameWaits() const {
        return long_frame_waits.load(std::memory_order_relaxed);
    }

    /// gow3: the present thread waited over 2 ms for a swapchain image (count).
    u32 LongAcquireWaits() const {
        return swapchain.long_acquire_waits.load(std::memory_order_relaxed);
    }

private:
    Frame* GetRenderFrame();

    void RecreateFrame(Frame* frame, u32 width, u32 height);

    void SetExpectedGameSize(s32 width, s32 height);

private:
    float expected_ratio{1920.0 / 1080.0f};
    u32 expected_frame_width{1920};
    u32 expected_frame_height{1080};

    Frontend::WindowSDL& window;
    Instance instance;
    HostPasses::FsrPass fsr_pass;
    HostPasses::FsrPass::Settings fsr_settings{};
    HostPasses::PostProcessingPass::Settings pp_settings{};
    HostPasses::PostProcessingPass pp_pass;
    AmdGpu::Liverpool* liverpool;
    Scheduler draw_scheduler;
    std::deque<u64> recent_frame_ticks; ///< gow3: GOW3_FRAMES_AHEAD bound (PrepareFrame)
    Scheduler present_scheduler;
    Scheduler flip_scheduler;
    Swapchain swapchain;
    Runtime runtime;
    std::unique_ptr<Rasterizer> rasterizer;
    VideoCore::TextureCache& texture_cache;
    vk::UniqueCommandPool command_pool;
    std::vector<Frame> present_frames;
    std::queue<Frame*> free_queue;
    Frame* last_submit_frame;
    Frame* drawn_early = nullptr; ///< in the window's next image already (DrawEarly), not shown yet
    UnfinishedFrames unfinished_frames;
    u64 last_draws{}, last_draws_without_shaders{}; ///< at the frame before (HoldUnfinishedFrame)
    std::mutex free_mutex;
    std::condition_variable free_cv;
    std::atomic<u32> long_frame_waits{0};
    std::condition_variable_any frame_cv;
    std::vector<VAddr> vo_buffers_addr;
    /// gow3: save list thumbnails (gow3_thumbnail.h). A game frame is shrunk into `target`, that
    /// image is copied into the host-mapped `readback` buffer, and the bytes are taken once the
    /// frame's present fence has signalled.
    struct SavePicture {
        vk::Image target{};
        VmaAllocation target_memory{};
        vk::Buffer readback{};
        VmaAllocation readback_memory{};
        void* readback_ptr = nullptr;
        vk::Fence in_flight{};    ///< present_done of the frame that holds a copy; null when idle
        bool unavailable = false; ///< unsupported format or creation failed: no pictures at all
    } save_picture;
    bool CreateSavePictureTargets(vk::Format format);
    void CopySavePicture(vk::CommandBuffer cmdbuf, const Frame* frame);
    /// Draws `frame` into the window's next image; false when there is none to draw into (minimized).
    bool Draw(Frame* frame, bool is_game_frame);
    void CollectSavePicture();
    /// gow3: Uncharted 3 splitscreen (shim/gow3_split_view.h). The game draws the two players' views
    /// on alternate frames; `picture` holds the window's picture with both views, each in its own
    /// part: screen 0 at the top left, screen 1 at the bottom right, the rest black. Each frame goes
    /// into its screen's part, then the whole picture replaces the frame.
    struct SplitPicture {
        vk::Image picture{};
        VmaAllocation memory{};
        u32 width = 0;
        u32 height = 0;
        bool on = false; ///< the last game frame was a splitscreen one
        /// Each screen's player's emblem, drawn in the free corner beside the screen's part
        /// (Gow3SplitView::EmblemSquare) with each of that screen's frames.
        struct Emblem {
            vk::Image image{};
            VmaAllocation memory{};
            u32 edge = 0;
            unsigned serial = 0; ///< which picture `image` holds (Gow3SplitView::EmblemNews)
        } emblem[2];
    } split;
    void ComposeSplit(vk::CommandBuffer cmdbuf, Frame& frame, s32 screen);
    void LoadSplitEmblem(vk::CommandBuffer cmdbuf, SplitPicture::Emblem& emblem, u32 edge,
                         const std::vector<unsigned char>& rgba);
};

} // namespace Vulkan
