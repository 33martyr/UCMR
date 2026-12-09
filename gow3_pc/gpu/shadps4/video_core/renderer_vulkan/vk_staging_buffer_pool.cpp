// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "gow3_toggles.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <bit>
#include <cstdlib>
#include <cstring>

#include "common/alignment.h"
#include "common/assert.h"
#include "common/types.h"
#include "core/devtools/widget/gpu_memory.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/renderer_vulkan/vk_staging_buffer_pool.h"

namespace Vulkan {

using VideoCore::MemoryType;

namespace {

// gow3: staging memory is populated (allocated and cleared) by the kernel on first CPU access,
// ~2 ms per 16 MiB block. Streaming bursts a few seconds apart re-created the blocks trimmed
// in between and copies into them ran at 0.3 GB/s (stutter). Blocks now live 30 s idle, the
// upload ring keeps GOW3_STAGING_KEEP_MB (512) and is populated at startup.
constexpr u64 RING_IDLE_FRAMES = 3000;
constexpr u64 LARGE_IDLE_FRAMES = 3000;
constexpr u64 LARGE_IDLE_FRAMES_LOW_VRAM = 120;
constexpr u64 PREWARM_BLOCKS = 8;
constexpr u64 BLOCK_SIZE = 16_MB;
// gow3 6 Dec 2026: large host staging buffers are separate driver allocations, and a new one
// made while recording took 20-75 ms (the OS provides and clears its pages). Two are made at
// start (32 and 64 MiB, written once), host requests take a free buffer up to 2 x their size,
// and idle host buffers are kept while their type holds at most GOW3_STAGING_HOST_KEEP_MB (96;
// 0: none made at start, 1.25 x reuse and the 3000-frame trim for every type). Video memory
// staging keeps its own rules (low video memory).
constexpr u64 HOST_KEEP_MB_DEFAULT = 96;
constexpr std::array<u64, 2> HOST_START_SIZES = {32_MB, 64_MB};

bool IsHostType(u32 type) {
    return type == u32(MemoryType::HostUncached) || type == u32(MemoryType::HostCached);
}

// gow3 9 Dec 2026 (Mac, Apple M5 Pro, U3 London: device lost, "Invalid Resource", about 3000
// frames after a streaming burst, consistent with the first trim of an idle staging buffer;
// that build logged no trims, so this is inferred, not seen): every
// staging buffer has a device address (VideoCore::Buffer's AllFlags) and its own memory, and
// MoltenVK marks every buffer with a device address as used by each command buffer it encodes for
// a shader that reads through addresses. A trim waits only for the buffer's own last use, so
// command buffers sent since still name it when its memory goes. Where the instance says so
// (Instance::FreeWaitsForSubmittedWork), the buffer is freed with every queue idle, as merged
// buffer arenas are (BufferCache::FreeArenaMemory); elsewhere at once, as before. Its own work is
// done (the trims check the tick), so no DeferOperation is needed first.
template <typename T>
void FreeTrimmed(const Instance& instance, Scheduler& scheduler, std::unique_ptr<T> buffer) {
    if (buffer && instance.FreeWaitsForSubmittedWork()) {
        scheduler.DeferUntilIdle([doomed = std::move(buffer)] {});
    }
}

/// gow3 9 Dec 2026: trimmed staging memory is logged (the first 40 trims), so a log shows when
/// buffers went (a Mac device loss above fell where the first one was due).
void LogTrim(const char* what, u32 type, u64 count, u64 bytes, u64 frame, bool deferred) {
    static std::atomic<int> logged{0};
    if (count == 0 || logged.fetch_add(1, std::memory_order_relaxed) >= 40) {
        return;
    }
    static constexpr const char* names[] = {"DeviceLocal", "HostUncached", "HostCached"};
    std::printf("Staging: %llu idle %s (%s, %llu MiB) given back at frame %llu%s\n",
                static_cast<unsigned long long>(count), what, type < 3 ? names[type] : "other",
                static_cast<unsigned long long>(bytes >> 20), static_cast<unsigned long long>(frame),
                deferred ? ", freed once every queue is idle" : "");
    std::fflush(stdout);
}

/// gow3 21 Oct 2026 (GPU worker): time of a staging allocation (Gow3Stats::t_staging, the Stall
/// lines' "staging"); allocations over 2 ms are logged (the first 64).
struct NewAllocationTimer {
    const char* what;
    MemoryType type;
    u64 bytes;
    Gow3Stats::Timer stats{Gow3Stats::t_staging};
    std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    ~NewAllocationTimer() {
        const double ms =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        static std::atomic<int> logged{0};
        if (ms >= 2.0 && logged.fetch_add(1, std::memory_order_relaxed) < 64) {
            static constexpr const char* names[] = {"DeviceLocal", "HostUncached", "HostCached"};
            std::printf("Staging: new %s (%s, %llu MiB) took %.1f ms\n", what,
                        u32(type) < 3 ? names[u32(type)] : "other",
                        static_cast<unsigned long long>(bytes >> 20), ms);
        }
    }
};

} // Anonymous namespace

StagingBufferPool::StagingBufferPool(const Instance& instance_, Scheduler& scheduler_)
    : instance{instance_}, scheduler{scheduler_} {
    const char* env = std::getenv("GOW3_STAGING_KEEP_MB");
    keep_blocks = (env ? std::strtoull(env, nullptr, 10) : 512) * 1_MB / BLOCK_SIZE;
    Ring& ring = rings[u32(MemoryType::HostUncached)];
    for (u64 i = 0; i < PREWARM_BLOCKS; ++i) {
        auto& block = ring.blocks.emplace_back(Block{
            .buffer = std::make_unique<VideoCore::StreamBuffer>(
                instance, scheduler, MemoryType::HostUncached, BLOCK_SIZE),
            .last_used_frame = frame,
        });
        if (!block.buffer->mapped_data.empty()) {
            std::memset(block.buffer->mapped_data.data(), 0, block.buffer->mapped_data.size());
        }
    }
    const char* keep_env = std::getenv("GOW3_STAGING_HOST_KEEP_MB");
    host_keep_bytes =
        (keep_env && keep_env[0] ? std::strtoull(keep_env, nullptr, 10) : HOST_KEEP_MB_DEFAULT) *
        1_MB;
    if (host_keep_bytes != 0) {
        auto& cache = large_caches[u32(MemoryType::HostUncached)];
        for (const u64 size : HOST_START_SIZES) {
            LargeBuffer& entry = cache.emplace_back(LargeBuffer{
                .buffer = std::make_unique<VideoCore::Buffer>(instance, 0, size,
                                                              MemoryType::HostUncached,
                                                              "StagingBufferPool:Dedicated"),
                .tick = 0,
                .last_used_frame = frame,
                .held = false,
                .permanent = true,
            });
            if (!entry.buffer->mapped_data.empty()) {
                std::memset(entry.buffer->mapped_data.data(), 0, entry.buffer->mapped_data.size());
            }
        }
        std::printf("Staging: large host buffers of 32 and 64 MiB made at start; idle host buffers "
                    "kept up to %llu MiB per type (GOW3_STAGING_HOST_KEEP_MB)\n",
                    static_cast<unsigned long long>(host_keep_bytes >> 20));
        std::fflush(stdout);
    }
}

StagingBufferPool::~StagingBufferPool() = default;

StagingBufferRef StagingBufferPool::Request(u64 size, MemoryType type, u64 alignment,
                                            bool deferred) {
    Ring& ring = rings[u32(type)];
    if (deferred || size > BLOCK_SIZE) {
        return RequestLarge(size, type, deferred);
    }
    return RequestFromRing(ring, size, alignment, type);
}

StagingBufferRef StagingBufferPool::RequestFromRing(Ring& ring, u64 size, u64 alignment,
                                                    MemoryType type) {
    Block* best{};
    u64 best_offset{};
    for (size_t i = 0; i < ring.blocks.size(); ++i) {
        const size_t index = (ring.current + i) % ring.blocks.size();
        Block* block = &ring.blocks[index];
        if (const auto offset = block->buffer->Reserve(size, alignment, false)) {
            ring.current = index;
            best = block;
            best_offset = *offset;
            break;
        }
    }

    if (!best) {
        // gow3 21 Oct 2026 (GPU worker): driver allocations made while recording (texture
        // streaming bursts) show as "staging" in the Stall lines, and slow ones are logged.
        const NewAllocationTimer timer{"ring block", type, BLOCK_SIZE};
        best = &ring.blocks.emplace_back(Block{
            .buffer =
                std::make_unique<VideoCore::StreamBuffer>(instance, scheduler, type, BLOCK_SIZE),
            .last_used_frame = frame,
        });
        ring.current = ring.blocks.size() - 1;
        best_offset = *best->buffer->Reserve(size, alignment, false);
    }

    auto& buffer = *best->buffer;
    best->last_used_frame = frame;

    StagingBufferRef ref{
        .buffer = &buffer,
        .offset = best_offset,
        .size = size,
        .type = type,
    };
    if (!buffer.mapped_data.empty()) {
        ref.mapped = buffer.mapped_data.data() + best_offset;
    }
    return ref;
}

StagingBufferRef StagingBufferPool::RequestLarge(u64 size, MemoryType type, bool deferred) {
    auto& cache = large_caches[u32(type)];
    const bool host_keep = host_keep_bytes != 0 && IsHostType(u32(type));

    LargeBuffer* best{};
    for (LargeBuffer& entry : cache) {
        const u64 entry_size = entry.buffer->SizeBytes();
        if (entry.held || !StagingLargeFits(entry_size, size, host_keep) ||
            !scheduler.IsFree(entry.tick)) {
            continue;
        }
        if (!best || entry_size < best->buffer->SizeBytes()) {
            best = &entry;
        }
    }

    if (!best) {
        const NewAllocationTimer timer{"large buffer", type, StagingAllocationSize(size)};
        best = &cache.emplace_back(LargeBuffer{
            .buffer = std::make_unique<VideoCore::Buffer>(instance, 0, StagingAllocationSize(size),
                                                          type, "StagingBufferPool:Dedicated"),
            .tick = 0,
            .last_used_frame = frame,
            .held = false,
        });
    }

    best->tick = scheduler.CurrentTick();
    best->last_used_frame = frame;
    best->held = deferred;

    VideoCore::Buffer& buffer = *best->buffer;
    StagingBufferRef ref{
        .buffer = &buffer,
        .offset = 0,
        .size = size,
        .type = type,
    };
    if (!buffer.mapped_data.empty()) {
        ref.mapped = buffer.mapped_data.data();
    }
    return ref;
}

void StagingBufferPool::FreeDeferred(const StagingBufferRef& ref) {
    auto& cache = large_caches[u32(ref.type)];
    const auto it = std::ranges::find_if(
        cache, [&](const LargeBuffer& entry) { return entry.buffer.get() == ref.buffer; });
    ASSERT_MSG(it != cache.end() && it->held, "FreeDeferred on an allocation that is not held");
    it->held = false;
    it->tick = scheduler.CurrentTick();
    it->last_used_frame = frame;
}

void StagingBufferPool::TickFrame() {
    ++frame;
    // gow3 1 Nov 2026 (2 GB cards): with low video memory, idle video-memory staging buffers
    // (texture detiling, up to tens of MiB each) are freed after 120 frames, not 3000, and the
    // video-memory ring keeps 2 blocks (not 32).
    for (u32 i = 0; i < NUM_TYPES; ++i) {
        const bool low = i == u32(MemoryType::DeviceLocal) && g_low_video_memory;
        TrimRing(rings[i], low ? 2 : keep_blocks,
                 low ? LARGE_IDLE_FRAMES_LOW_VRAM : RING_IDLE_FRAMES, i);
    }
    for (u32 i = 0; i < NUM_TYPES; ++i) {
        TrimLarge(large_caches[i],
                  i == u32(MemoryType::DeviceLocal) && g_low_video_memory ? LARGE_IDLE_FRAMES_LOW_VRAM
                                                                          : LARGE_IDLE_FRAMES,
                  IsHostType(i) ? host_keep_bytes : 0, i);
    }
    PublishStats();
    // gow3 statistics: the pool's size over time (a growing pool means growing per-use scans
    // and driver allocations).
    static auto last = std::chrono::steady_clock::now();
    if (const auto now = std::chrono::steady_clock::now(); now - last >= std::chrono::seconds(5)) {
        last = now;
        u64 ring_blocks = 0, large = 0, held = 0, large_bytes = 0;
        for (const Ring& ring : rings) {
            ring_blocks += ring.blocks.size();
        }
        for (const auto& cache : large_caches) {
            large += cache.size();
            for (const LargeBuffer& entry : cache) {
                held += entry.held;
                large_bytes += entry.buffer->SizeBytes();
            }
        }
        std::printf("Staging pool: %llu ring blocks (16 MB), %llu large buffers (%llu held, %llu MB)\n",
                    static_cast<unsigned long long>(ring_blocks), static_cast<unsigned long long>(large),
                    static_cast<unsigned long long>(held),
                    static_cast<unsigned long long>(large_bytes >> 20));
    }
}

void StagingBufferPool::TrimRing(Ring& ring, u64 keep, u64 idle_frames, u32 type) {
    auto& blocks = ring.blocks;
    u64 trimmed = 0, trimmed_bytes = 0;
    for (size_t i = blocks.size(); i-- > 0;) {
        Block& block = blocks[i];
        if (blocks.size() <= keep || frame - block.last_used_frame < idle_frames ||
            !scheduler.IsFree(block.buffer->LastTick())) {
            continue;
        }
        ++trimmed;
        trimmed_bytes += block.buffer->SizeBytes();
        FreeTrimmed(instance, scheduler, std::move(block.buffer));
        blocks.erase(blocks.begin() + i);
        if (i < ring.current) {
            --ring.current;
        } else if (i == ring.current) {
            ring.current = 0;
        }
    }
    if (ring.current >= blocks.size()) {
        ring.current = 0;
    }
    LogTrim("ring block(s)", type, trimmed, trimmed_bytes, frame,
            instance.FreeWaitsForSubmittedWork());
}

void StagingBufferPool::TrimLarge(std::vector<LargeBuffer>& cache, u64 idle_frames,
                                  u64 keep_bytes, u32 type) {
    trim_entries.clear();
    bool any = false;
    for (const LargeBuffer& entry : cache) {
        // The GPU is only asked about buffers that could go (idle long enough, not held).
        const bool gpu_done = !entry.permanent && !entry.held &&
                              frame - entry.last_used_frame >= idle_frames &&
                              scheduler.IsFree(entry.tick);
        any |= gpu_done;
        trim_entries.push_back({
            .size = entry.buffer->SizeBytes(),
            .last_used_frame = entry.last_used_frame,
            .held = entry.held,
            .gpu_done = gpu_done,
            .permanent = entry.permanent,
        });
    }
    if (!any) {
        return;
    }
    ChooseStagingToFree(trim_entries, frame, idle_frames, keep_bytes);
    size_t kept = 0;
    u64 trimmed = 0, trimmed_bytes = 0;
    for (size_t i = 0; i < cache.size(); ++i) {
        if (trim_entries[i].free) {
            ++trimmed;
            trimmed_bytes += trim_entries[i].size;
            FreeTrimmed(instance, scheduler, std::move(cache[i].buffer));
            continue;
        }
        if (kept != i) {
            cache[kept] = std::move(cache[i]);
        }
        ++kept;
    }
    cache.resize(kept);
    LogTrim("large buffer(s)", type, trimmed, trimmed_bytes, frame,
            instance.FreeWaitsForSubmittedWork());
}

void StagingBufferPool::PublishStats() const {
    using namespace Core::Devtools::Widget;
    if (!GpuMemoryViewer::IsEnabled()) {
        return;
    }
    static constexpr std::array<const char*, NUM_TYPES> names = {"DeviceLocal", "HostUncached",
                                                                 "HostCached"};
    GpuMemoryGroup group{.name = "Staging"};
    for (size_t i = 0; i < NUM_TYPES; ++i) {
        u64 bytes = 0;
        for (const Block& block : rings[i].blocks) {
            bytes += block.buffer->SizeBytes();
        }
        for (const LargeBuffer& entry : large_caches[i]) {
            bytes += entry.buffer->SizeBytes();
        }
        if (bytes != 0) {
            group.rows.push_back({.name = names[i], .bytes = bytes});
        }
    }
    GpuMemoryViewer::Publish(std::move(group));
}

} // namespace Vulkan
