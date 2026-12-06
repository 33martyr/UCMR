// Small renderer rules over plain numbers (no GPU): ninja -C out/gpu gpu-rules-test.
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <vector>
#include "video_core/renderer_vulkan/vk_dma_windows.h"
#include "video_core/renderer_vulkan/vk_low_vram.h"
#include "video_core/renderer_vulkan/vk_staging_rules.h"
#include "video_core/texture_cache/depth_plane_rules.h"

namespace {

constexpr uint64_t MiB = uint64_t{1} << 20;
constexpr uint64_t KiB = uint64_t{1} << 10;

void TestGrownDepthClearMask() {
    using VideoCore::GrownDepthClearMask;
    const uint64_t htile = 0x2000'1000'0000;
    // same HTILE with a live registration: its bits carry over
    assert(GrownDepthClearMask(true, true, htile, htile, 0x0c) == 0x0c);
    assert(GrownDepthClearMask(true, true, htile, htile, -1) == -1);
    // another HTILE surface, or none on either side
    assert(GrownDepthClearMask(true, true, htile, htile + 0x1000, 0x0c) == 0);
    assert(GrownDepthClearMask(true, true, 0, htile, 0x0c) == 0);
    assert(GrownDepthClearMask(true, true, htile, 0, 0x0c) == 0);
    assert(GrownDepthClearMask(true, true, 0, 0, 0x0c) == 0);
    // not depth on either side
    assert(GrownDepthClearMask(false, true, htile, htile, 0x0c) == 0);
    assert(GrownDepthClearMask(true, false, htile, htile, 0x0c) == 0);
    // no live registration
    assert(GrownDepthClearMask(true, true, htile, htile, std::nullopt) == 0);
}

void TestStencilPlaneCopy() {
    using VideoCore::IsStencilPlaneCopy;
    using VideoCore::IsSurfaceCopyDispatch;
    const uint64_t size = 1920 * 1088;
    const VideoCore::SurfaceCopyDispatch copy{
        .threads_x = 64,
        .num_buffers = 2,
        .num_images = 0,
        .formatted = {true, true},
        .written = {false, true},
        .size = {size, size},
        .dim_x = size / 256,
    };
    assert(IsSurfaceCopyDispatch(copy));
    auto d = copy;
    d.threads_x = 128;
    assert(!IsSurfaceCopyDispatch(d));
    d = copy;
    d.num_buffers = 3;
    assert(!IsSurfaceCopyDispatch(d));
    d = copy;
    d.num_images = 1;
    assert(!IsSurfaceCopyDispatch(d));
    d = copy;
    d.formatted[0] = false;
    assert(!IsSurfaceCopyDispatch(d));
    d = copy;
    d.formatted[1] = false;
    assert(!IsSurfaceCopyDispatch(d));
    d = copy;
    d.written[0] = true;   // both written
    assert(!IsSurfaceCopyDispatch(d));
    d = copy;
    d.written[1] = false;  // none written
    assert(!IsSurfaceCopyDispatch(d));
    d = copy;
    d.size[1] = size / 2;
    assert(!IsSurfaceCopyDispatch(d));
    d = copy;
    d.dim_x += 1;
    assert(!IsSurfaceCopyDispatch(d));

    const VideoCore::StencilPlaneSide src{
        .found = true,
        .plane_size = size,
        .depth_id = 3,
        .has_stencil = true,
        .format = 130,
        .width = 1920,
        .height = 1088,
        .samples = 1,
    };
    auto dst = src;
    dst.depth_id = 7;
    assert(IsStencilPlaneCopy(src, dst, size));
    assert(IsStencilPlaneCopy(src, dst, size / 2));
    auto s = src;
    s.found = false;  // no stencil plane linked to a depth image there
    assert(!IsStencilPlaneCopy(s, dst, size));
    auto t = dst;
    t.found = false;
    assert(!IsStencilPlaneCopy(src, t, size));
    t = dst;
    t.depth_id = src.depth_id;  // the same depth image
    assert(!IsStencilPlaneCopy(src, t, size));
    s = src;
    s.has_stencil = false;
    assert(!IsStencilPlaneCopy(s, dst, size));
    t = dst;
    t.has_stencil = false;
    assert(!IsStencilPlaneCopy(src, t, size));
    t = dst;
    t.format = 126;
    assert(!IsStencilPlaneCopy(src, t, size));
    t = dst;
    t.width = 1280;
    assert(!IsStencilPlaneCopy(src, t, size));
    t = dst;
    t.height = 720;
    assert(!IsStencilPlaneCopy(src, t, size));
    s = src;
    s.samples = 4;
    assert(!IsStencilPlaneCopy(s, dst, size));
    t = dst;
    t.samples = 0;  // no backing
    assert(!IsStencilPlaneCopy(src, t, size));
    assert(!IsStencilPlaneCopy(src, dst, size + 256));  // larger than the planes
    t = dst;
    t.plane_size = size / 2;
    assert(!IsStencilPlaneCopy(src, t, size));
}

void TestDmaWindowBases() {
    // dword pairs: low 32 bits, then the high bits in the low 16 bits of the next dword
    const std::vector<uint32_t> vertex = {0x1234'5678, 0x0010, 0xdead'beef, 0x0000, 0x0000'0100, 0x0020};
    const std::vector<uint32_t> pixel = {0x1234'5abc, 0x0010, 0x0000'0000, 0x0030, 0x7777'7000, 0xffff'002f};
    std::vector<uint64_t> bases;
    Vulkan::AddDmaWindowBases(vertex, bases);
    Vulkan::AddDmaWindowBases(pixel, bases);
    // 0x10'1234'5678 and 0x10'1234'5abc share a page (once); 0x20'0000'0100; 0x30'0000'0000 is outside the range;
    // the top 16 bits of a high dword are not part of the address (0x2f'7777'7000)
    const std::vector<uint64_t> expected = {0x10'1234'5000, 0x20'0000'0000, 0x2f'7777'7000};
    assert(bases == expected);
    // the same stages again add nothing, in the same order
    Vulkan::AddDmaWindowBases(pixel, bases);
    Vulkan::AddDmaWindowBases(vertex, bases);
    assert(bases == expected);
    // nothing in range below 0x10'0000'0000
    std::vector<uint64_t> none;
    const std::vector<uint32_t> low = {0xffff'f000, 0x000f, 0x1000, 0x0000};
    Vulkan::AddDmaWindowBases(low, none);
    assert(none.empty());
}

void TestLowVideoMemory() {
    using Vulkan::LowVideoMemoryWanted;
    assert(LowVideoMemoryWanted("1", 24 * 1024 * MiB));
    assert(!LowVideoMemoryWanted("0", 512 * MiB));
    assert(!LowVideoMemoryWanted(nullptr, 512 * MiB));
    assert(!LowVideoMemoryWanted("yes", 512 * MiB));
    assert(LowVideoMemoryWanted("auto", 4608 * MiB));
    assert(!LowVideoMemoryWanted("auto", 4608 * MiB + 1));
    assert(LowVideoMemoryWanted("auto", 512 * MiB));
}

void TestStagingFit() {
    using Vulkan::StagingLargeFits;
    // host types with the keep rule: up to 2 x the request
    assert(StagingLargeFits(32 * MiB, 17 * MiB, true));
    assert(!StagingLargeFits(64 * MiB, 17 * MiB, true));
    assert(StagingLargeFits(64 * MiB, 33 * MiB, true));
    assert(StagingLargeFits(32 * MiB, 16 * MiB + 1, true));
    assert(StagingLargeFits(64 * MiB, 64 * MiB, true));
    assert(!StagingLargeFits(32 * MiB, 64 * KiB, true));
    assert(!StagingLargeFits(32 * MiB, 33 * MiB, true));  // too small
    // video memory (and the rule off): 1.25 x, or the request's allocation size
    assert(!StagingLargeFits(32 * MiB, 17 * MiB, false));
    assert(StagingLargeFits(21 * MiB, 17 * MiB, false));
    assert(!StagingLargeFits(22 * MiB, 17 * MiB, false));
    assert(StagingLargeFits(64 * KiB, 1000, false));  // the 64 KiB allocation of a small request
    assert(Vulkan::StagingAllocationSize(17 * MiB) == 20 * MiB);
    assert(Vulkan::StagingAllocationSize(1000) == 64 * KiB);
}

void TestStagingTrim() {
    using Vulkan::ChooseStagingToFree;
    using Vulkan::StagingTrimEntry;
    const uint64_t frame = 10000, idle = 3000;
    const auto entries = [&] {
        return std::vector<StagingTrimEntry>{
            {.size = 64 * MiB, .last_used_frame = 100, .gpu_done = true},    // old idle
            {.size = 32 * MiB, .last_used_frame = 50, .gpu_done = true},     // oldest idle
            {.size = 48 * MiB, .last_used_frame = 9000, .gpu_done = true},   // young
            {.size = 40 * MiB, .last_used_frame = 10, .held = true},         // held
            {.size = 24 * MiB, .last_used_frame = 20, .gpu_done = false},    // GPU still using it
        };
    };
    // limit 0: the old rule, every old idle buffer goes
    auto list = entries();
    ChooseStagingToFree(list, frame, idle, 0);
    assert(list[0].free && list[1].free && !list[2].free && !list[3].free && !list[4].free);
    // a limit over the total: nothing goes
    list = entries();
    ChooseStagingToFree(list, frame, idle, 512 * MiB);
    for (const auto& entry : list) assert(!entry.free);
    // total 208 MiB, limit 176: the oldest idle one (32) is enough
    list = entries();
    ChooseStagingToFree(list, frame, idle, 176 * MiB);
    assert(!list[0].free && list[1].free && !list[2].free && !list[3].free && !list[4].free);
    // limit 96: both old idle ones go (208 - 32 - 64 = 112, still over: nothing else may go)
    list = entries();
    ChooseStagingToFree(list, frame, idle, 96 * MiB);
    assert(list[0].free && list[1].free && !list[2].free && !list[3].free && !list[4].free);
    // the start pair alone (96 MiB, long idle) stays
    std::vector<StagingTrimEntry> pair = {
        {.size = 32 * MiB, .last_used_frame = 0, .gpu_done = true, .permanent = true},
        {.size = 64 * MiB, .last_used_frame = 0, .gpu_done = true, .permanent = true}};
    ChooseStagingToFree(pair, frame, idle, 96 * MiB);
    assert(!pair[0].free && !pair[1].free);
    // one more old idle buffer (128 MiB in all): it goes, the pair stays although it is older
    pair.push_back({.size = 32 * MiB, .last_used_frame = 500, .gpu_done = true});
    ChooseStagingToFree(pair, frame, idle, 96 * MiB);
    assert(!pair[0].free && !pair[1].free && pair[2].free);
    // a big one-off buffer in use (196 MiB in all): the idle pair is not pushed out
    pair[2] = {.size = 100 * MiB, .last_used_frame = frame, .gpu_done = false};
    ChooseStagingToFree(pair, frame, idle, 96 * MiB);
    assert(!pair[0].free && !pair[1].free && !pair[2].free);
    // and once that one is idle too, it is the one that goes
    pair[2] = {.size = 100 * MiB, .last_used_frame = 6000, .gpu_done = true};
    ChooseStagingToFree(pair, frame, idle, 96 * MiB);
    assert(!pair[0].free && !pair[1].free && pair[2].free);
}

}  // namespace

int main() {
    TestGrownDepthClearMask();
    TestStencilPlaneCopy();
    TestDmaWindowBases();
    TestLowVideoMemory();
    TestStagingFit();
    TestStagingTrim();
    std::puts("gpu-rules-test: all passed");
    return 0;
}
