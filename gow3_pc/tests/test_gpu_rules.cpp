// Small renderer rules over plain numbers (no GPU): ninja -C out/gpu gpu-rules-test.
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <vector>
#include "video_core/renderer_vulkan/vk_dma_windows.h"
#include "video_core/renderer_vulkan/vk_low_vram.h"
#include "video_core/renderer_vulkan/vk_memory_rules.h"
#include "video_core/renderer_vulkan/vk_staging_rules.h"
#include "video_core/renderer_vulkan/vk_unfinished_frames.h"
#include "video_core/texture_cache/depth_plane_rules.h"
#include "video_core/texture_cache/gc_age_rules.h"

namespace {

constexpr uint64_t MiB = uint64_t{1} << 20;
constexpr uint64_t KiB = uint64_t{1} << 10;

void TestUnfinishedFrames() {
    using Vulkan::UnfinishedFrames;
    { // a new scene: held until nothing is missing
        UnfinishedFrames f;
        assert(!f.Hold(0, 900, 0, 0));
        assert(f.Hold(700, 900, 1, 16));
        assert(f.Hold(200, 900, 2, 500));
        assert(f.Hold(3, 900, 3, 900)); // the last few objects count too
        assert(!f.Hold(0, 900, 4, 916));
        assert(f.HeldFrames() == 3 && f.StartMs() == 16);
    }
    { // one new object in a running scene, a menu, a film: never held
        UnfinishedFrames f;
        assert(!f.Hold(40, 900, 0, 0));
        assert(!f.Hold(15, 15, 0, 16));
        assert(!f.Hold(0, 0, 0, 32));
    }
    { // a shader that cannot be built: shown after NoProgressMs, and not held again
        UnfinishedFrames f;
        assert(f.Hold(300, 900, 7, 0));
        assert(f.Hold(300, 900, 7, UnfinishedFrames::NoProgressMs - 1));
        assert(!f.Hold(300, 900, 7, UnfinishedFrames::NoProgressMs));
        assert(!f.Hold(300, 900, 7, UnfinishedFrames::NoProgressMs + 16));
        assert(!f.Hold(10, 900, 7, 5000)); // mostly complete: the next new scene is held again
        assert(f.Hold(300, 900, 7, 5016));
    }
    { // shaders are finished, but no object is complete yet: held on, never longer than MaxHoldMs
        UnfinishedFrames f;
        uint64_t now = 0, built = 0;
        while (f.Hold(800, 900, ++built, now)) {
            now += 100;
        }
        assert(now == UnfinishedFrames::MaxHoldMs);
    }
    { // the colour of missing objects: a grey of the same brightness, greys and the last value unchanged
        const auto red = Vulkan::WithoutHue({1.0f, 0.0f, 0.0f, 0.0f});
        assert(red[0] == 0.2126f && red[1] == red[0] && red[2] == red[0] && red[3] == 0.0f);
        const std::array<float, 4> fog{0.629883f, 0.629883f, 0.629883f, 0.5f};
        assert(Vulkan::WithoutHue(fog) == fog);
    }
}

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
    const std::vector<uint32_t> pixel = {0x1234'5abc, 0x0010, 0x0000'0000, 0x00fc, 0x7777'7000, 0xffff'002f,
                                         0x3c76'1234, 0x0070};
    std::vector<uint64_t> bases;
    Vulkan::AddDmaWindowBases(vertex, bases);
    Vulkan::AddDmaWindowBases(pixel, bases);
    // 0x10'1234'5678 and 0x10'1234'5abc share a page (once); 0x20'0000'0100; 0xfc'0000'0000 is outside the range;
    // the top 16 bits of a high dword are not part of the address (0x2f'7777'7000); guest memory on macOS on
    // Apple silicon starts at 0x70'0000'0000 (0x70'3c76'1234)
    const std::vector<uint64_t> expected = {0x10'1234'5000, 0x20'0000'0000, 0x2f'7777'7000, 0x70'3c76'1000};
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
    // "1": on for any GPU; "0" or another word: off
    assert(LowVideoMemoryWanted("1", 24 * 1024 * MiB, false));
    assert(LowVideoMemoryWanted("1", 512 * MiB, true));
    assert(!LowVideoMemoryWanted("0", 512 * MiB, false));
    assert(!LowVideoMemoryWanted("yes", 512 * MiB, false));
    // "auto", an empty setting and none at all: discrete GPUs up to 4.5 GiB
    for (const char* setting : {"auto", "", static_cast<const char*>(nullptr)}) {
        assert(LowVideoMemoryWanted(setting, 4608 * MiB, false));
        assert(LowVideoMemoryWanted(setting, 512 * MiB, false));
        assert(!LowVideoMemoryWanted(setting, 4608 * MiB + 1, false));
        // integrated: a limit of its own (macOS: 8 GiB), or never (0)
        assert(!LowVideoMemoryWanted(setting, 512 * MiB, true, 0));
        assert(LowVideoMemoryWanted(setting, 8192 * MiB, true, 8192 * MiB));
        assert(!LowVideoMemoryWanted(setting, 16384 * MiB, true, 8192 * MiB));
    }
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

void TestSpareBlockBudget() {
    using Vulkan::MemoryPressureMark;
    using Vulkan::SpareBlockAllowed;
    const uint64_t budget = 3962 * MiB; // the 4 GB card of the report
    assert(MemoryPressureMark(budget) == budget / 100 * 85);
    assert(SpareBlockAllowed(2606 * MiB, budget));                     // the match's start
    assert(SpareBlockAllowed(MemoryPressureMark(budget) - 1, budget)); // just under the mark
    assert(!SpareBlockAllowed(MemoryPressureMark(budget), budget));    // at the mark
    assert(!SpareBlockAllowed(4095 * MiB, budget));                    // past the card's size
    assert(SpareBlockAllowed(4095 * MiB, 0));                          // no budget reading
    // the texture cache's old arithmetic, unchanged
    for (const uint64_t b : {uint64_t{0}, uint64_t{99}, 3962 * MiB, 8191 * MiB + 77}) {
        assert(MemoryPressureMark(b) == b / 100 * 85);
    }
    assert(Vulkan::UnderMemoryPressure(MemoryPressureMark(budget), budget));
    assert(!Vulkan::UnderMemoryPressure(MemoryPressureMark(budget) - 1, budget));
    assert(!Vulkan::UnderMemoryPressure(4095 * MiB, 0));
}

void TestArenaKeepSetting() {
    using Vulkan::ArenaKeepFreeBytes;
    assert(ArenaKeepFreeBytes(nullptr) == 64 * MiB); // unset
    assert(ArenaKeepFreeBytes("") == 64 * MiB);      // empty
    assert(ArenaKeepFreeBytes("junk") == 64 * MiB);  // not a number
    assert(ArenaKeepFreeBytes("256") == 256 * MiB);
    assert(ArenaKeepFreeBytes("0") == 0);
    assert(ArenaKeepFreeBytes("off") == UINT64_MAX);
    assert(ArenaKeepFreeBytes("OFF") == UINT64_MAX);
    assert(ArenaKeepFreeBytes("Off") == UINT64_MAX);
    assert(ArenaKeepFreeBytes("o") == 64 * MiB);
    assert(ArenaKeepFreeBytes("offset") == 64 * MiB);
    assert(ArenaKeepFreeBytes("99999999999999999999999") == (uint64_t{1} << 30) * MiB); // huge
}

void TestArenaKeep() {
    using Vulkan::ArenaKeepBytes;
    const uint64_t limit = 990 * MiB; // a quarter of the 4 GB card
    // under pressure: only the setting
    assert(ArenaKeepBytes(64 * MiB, true, limit, 700 * MiB) == 64 * MiB);
    assert(ArenaKeepBytes(0, true, limit, 700 * MiB) == 0);
    // no pressure: room up to the arena limit stays
    assert(ArenaKeepBytes(64 * MiB, false, limit, 700 * MiB) == 290 * MiB);
    // ... at least the setting
    assert(ArenaKeepBytes(64 * MiB, false, limit, 950 * MiB) == 64 * MiB);
    assert(ArenaKeepBytes(64 * MiB, false, limit, 1360 * MiB) == 64 * MiB); // over the limit
    // "off" keeps everything either way
    assert(ArenaKeepBytes(UINT64_MAX, true, limit, 700 * MiB) == UINT64_MAX);
    assert(ArenaKeepBytes(UINT64_MAX, false, limit, 700 * MiB) == UINT64_MAX);
}

void TestGcAges() {
    using VideoCore::GcAgeTicks;
    using VideoCore::GcIsReload;
    using VideoCore::ParseGcAges;
    // defaults: 10 s above the collection level, 3 s under pressure, 1 s at the critical level
    const auto none = ParseGcAges(nullptr);
    assert(none.normal == 10.0 && none.pressured == 3.0 && none.critical == 1.0);
    const auto all = ParseGcAges("20,4.5,0.5");
    assert(all.normal == 20.0 && all.pressured == 4.5 && all.critical == 0.5);
    // missing, unreadable and negative fields keep their default
    const auto some = ParseGcAges("5");
    assert(some.normal == 5.0 && some.pressured == 3.0 && some.critical == 1.0);
    const auto bad = ParseGcAges("x,-2,2");
    assert(bad.normal == 10.0 && bad.pressured == 3.0 && bad.critical == 2.0);
    const auto empty = ParseGcAges(",,0.25");
    assert(empty.normal == 10.0 && empty.pressured == 3.0 && empty.critical == 0.25);
    // seconds -> ticks at the measured rate, at least 2 ticks
    assert(GcAgeTicks(3.0, 60.0) == 180);
    assert(GcAgeTicks(3.0, 200.0) == 600);
    assert(GcAgeTicks(1.0, 0.0) == 2);
    assert(GcAgeTicks(0.0, 60.0) == 2);
    // a reload: registered again within 5 s of the eviction
    assert(GcIsReload(1000, 1000, 60.0));
    assert(GcIsReload(1000, 1300, 60.0));
    assert(!GcIsReload(1000, 1301, 60.0));
    assert(!GcIsReload(1000, 999, 60.0));
}

void TestArenaGiveBack() {
    using Vulkan::ArenaMemoryEntry;
    using Vulkan::ChooseArenaMemoryToFree;
    // 64 KiB blocks: 1024 per 64 MiB chunk
    const uint64_t chunk = 1024;
    const auto entries = [&] {
        return std::vector<ArenaMemoryEntry>{
            {.free_blocks = chunk},                                // all free
            {.bound_blocks = 10, .free_blocks = chunk - 10},       // partly in use
            {.free_blocks = 4 * chunk},                            // all free, bigger
            {.bound_blocks = 5, .free_blocks = chunk - 5},         // a little still in use
            {.free_blocks = 200, .handing_out = true},             // the reserve's current chunk
        };
    };
    const uint64_t total = chunk + (chunk - 10) + 4 * chunk + (chunk - 5) + 200;
    // keep 64 MiB: the biggest free one goes first, then the other, until under the mark
    auto list = entries();
    ChooseArenaMemoryToFree(list, total, chunk);
    assert(list[0].free && !list[1].free && list[2].free && !list[3].free && !list[4].free);
    // keep enough for all but the big one: only the big one goes
    list = entries();
    ChooseArenaMemoryToFree(list, total, total - 4 * chunk);
    assert(!list[0].free && !list[1].free && list[2].free && !list[3].free && !list[4].free);
    // keep 0: every allocation with nothing bound goes
    list = entries();
    ChooseArenaMemoryToFree(list, total, 0);
    assert(list[0].free && !list[1].free && list[2].free && !list[3].free && !list[4].free);
    // free runs within the mark ("off" is a mark over everything): nothing goes
    list = entries();
    ChooseArenaMemoryToFree(list, total, total);
    for (const auto& entry : list) assert(!entry.free);
    list = entries();
    ChooseArenaMemoryToFree(list, total, ~uint64_t{0} >> 16);
    for (const auto& entry : list) assert(!entry.free);
    // only allocations still partly in use: nothing goes however much is free
    std::vector<ArenaMemoryEntry> busy = {{.bound_blocks = 1, .free_blocks = 8 * chunk}};
    ChooseArenaMemoryToFree(busy, 8 * chunk, 0);
    assert(!busy[0].free);
    // an earlier answer is cleared
    busy[0].free = true;
    ChooseArenaMemoryToFree(busy, 8 * chunk, 0);
    assert(!busy[0].free);
}

}  // namespace

int main() {
    TestUnfinishedFrames();
    TestGrownDepthClearMask();
    TestStencilPlaneCopy();
    TestDmaWindowBases();
    TestLowVideoMemory();
    TestStagingFit();
    TestStagingTrim();
    TestSpareBlockBudget();
    TestArenaKeepSetting();
    TestArenaKeep();
    TestArenaGiveBack();
    TestGcAges();
    std::puts("gpu-rules-test: all passed");
    return 0;
}
