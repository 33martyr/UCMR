// Unit test of StageSpecialization::MatchesTables (gpu/shadps4/shader_recompiler/specialization.h): the
// test on the resource tables themselves must say what the comparison with a specialization built from
// them says, for random compute shaders, tables (garbage V#s among them) and stored variants. With
// images, samplers or another stage it may only say "cannot tell", never a wrong yes.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <vector>

#include "common/logging/log.h"
#include "shader_recompiler/specialization.h"

extern "C" { uint64_t runtime_disabled_optimizations = 0; }
void assert_fail_impl() { std::abort(); }
[[noreturn]] void unreachable_impl() { std::abort(); }
namespace Common::Log {
bool ShouldLog(Level) { return false; }
void Write(std::string_view, Level, const char*, int, const char*, std::string&&) {}
}

namespace {

int failures = 0;

void Check(bool ok, const char* what, int line) {
    if (!ok) {
        std::printf("FAIL line %d: %s\n", line, what);
        if (++failures > 20) {
            std::exit(1);
        }
    }
}
#define CHECK(expr) Check((expr), #expr, __LINE__)

using namespace Shader;

constexpr u32 TableWords = 96;
const Profile profile{};
u64 mapping_lookups = 0;

/// Guest memory of the test: 64 KiB pieces, every third one missing.
u64 MappedExtent(u64 address, u64 size) {
    ++mapping_lookups;
    u64 mapped = 0;
    while (mapped < size && ((address + mapped) >> 16) % 3 != 2) {
        mapped = std::min(size, ((((address + mapped) >> 16) + 1) << 16) - address);
    }
    return mapped;
}

using Random = std::mt19937_64;

u32 Below(Random& random, u32 limit) {
    return static_cast<u32>(random() % limit);
}

/// A V# that looks like the games' (few strides and formats, so that variants repeat), or garbage.
AmdGpu::Buffer RandomBuffer(Random& random) {
    AmdGpu::Buffer buffer{};
    if (Below(random, 6) == 0) {
        for (u32 i = 0; i < 4; ++i) {
            const u32 word = static_cast<u32>(random());
            std::memcpy(reinterpret_cast<char*>(&buffer) + i * 4, &word, 4);
        }
        return buffer;
    }
    static constexpr u32 strides[] = {0, 4, 16, 8192};
    buffer.base_address = Below(random, 8) ? (random() & 0xffffff0) : Below(random, 3);
    buffer.stride = strides[Below(random, 4)];
    buffer.swizzle_enable = Below(random, 5) == 0;
    buffer.num_records = Below(random, 6) ? Below(random, 5000) : 0;
    buffer.dst_sel_x = 4 + Below(random, 2);
    buffer.num_format = Below(random, 2) ? 7 : Below(random, 8);
    buffer.data_format = Below(random, 2) ? 14 : Below(random, 16);
    buffer.element_size = Below(random, 2);
    buffer.index_stride = Below(random, 2);
    buffer.type = Below(random, 12) == 0;
    return buffer;
}

BufferResource RandomResource(Random& random) {
    BufferResource desc{};
    const u32 at = Below(random, TableWords / 4) * 4;
    const auto immediate = RandomBuffer(random);
    std::memcpy(desc.sharp_fetch.immediates.data(), &immediate, sizeof(immediate));
    for (u32 i = 0; i < 4; ++i) {
        desc.sharp_fetch.offsets[i] = static_cast<SharpLocation>(at + i);
    }
    desc.sharp_fetch.load_mask = Below(random, 8) ? 15 : static_cast<u8>(Below(random, 16));
    if (Below(random, 30) == 0) {
        desc.sharp_fetch.offsets[Below(random, 4)] = UNKNOWN_LOCATION;
    }
    desc.is_formatted = Below(random, 2);
    if (const u32 op = Below(random, 10); op == 0) {
        desc.post_op = SharpFetchPostOp::BitwiseOrDw1WithImm;
        desc.post_op_dw1_mask = Below(random, 2) ? 16u << 16 : static_cast<u32>(random());
    } else if (op == 1) {
        desc.post_op = SharpFetchPostOp::OffsetByProgramBase;
    }
    return desc;
}

RuntimeInfo RandomRuntime(Random& random) {
    RuntimeInfo runtime{};
    runtime.Initialize(HwStage::Compute, SwStage::Compute);
    runtime.props.num_user_data = 12 + Below(random, 2);
    runtime.hw.cs.workgroup_size = {64, 1, 1};
    runtime.hw.cs.tgid_enable[1] = Below(random, 8) == 0;
    return runtime;
}

void FillTables(Info& info, Random& random) {
    info.flattened_ud_buf.resize(TableWords);
    for (u32 at = 0; at < TableWords; at += 4) {
        const auto buffer = RandomBuffer(random);
        std::memcpy(&info.flattened_ud_buf[at], &buffer, sizeof(buffer));
    }
}

/// What the next dispatch changes: nearly always base addresses and sizes only.
void NextTables(Info& info, Random& random) {
    for (u32 at = 0; at < TableWords; at += 4) {
        AmdGpu::Buffer buffer;
        std::memcpy(&buffer, &info.flattened_ud_buf[at], sizeof(buffer));
        const auto other = RandomBuffer(random);
        switch (Below(random, 40)) {
        case 0:
            buffer = other;
            break;
        case 1:
            buffer.stride = other.stride;
            break;
        case 2:
            buffer.data_format = other.data_format;
            break;
        case 3:
            buffer.element_size = other.element_size;
            break;
        case 4:
            buffer.type = 1;
            break;
        case 5:
            buffer.cache_swizzle = !buffer.cache_swizzle; // not in the specialization
            break;
        default:
            buffer.base_address = other.base_address;
            buffer.num_records = other.num_records;
            break;
        }
        std::memcpy(&info.flattened_ud_buf[at], &buffer, sizeof(buffer));
    }
}

/// Whether a V# reads as null while its words say another variant: the comparison has to skip it.
bool NullDiffers(const StageSpecialization& stored, const Info& info) {
    for (size_t i = 0; i < info.buffers.size(); ++i) {
        const auto& desc = info.buffers[i];
        AmdGpu::Buffer sharp;
        if (!desc.GetSharp(info) && desc.sharp_fetch.Fetch(info.FlatUserData().data(), &sharp)) {
            BufferSpecialization spec{};
            StageSpecialization::SetBuffer(spec, desc, sharp);
            if (stored.buffers[i] != spec) {
                return true;
            }
        }
    }
    return false;
}

void TestComputeShaders() {
    Random random{1};
    static constexpr u64 hashes[] = {0x8f067540, 0x0c936dd6, 0x2d215c3b, 0x308607aa};
    u64 same = 0, different = 0, same_with_nulls = 0;
    for (u32 shader = 0; shader < 4000; ++shader) {
        Info info{};
        info.hw_stage = HwStage::Compute;
        info.sw_stage = SwStage::Compute;
        info.pgm_hash = hashes[Below(random, 4)];
        info.pgm_base = random() & 0xfffff00;
        const u32 count = Below(random, 14);
        for (u32 i = 0; i < count; ++i) {
            info.buffers.push_back(RandomResource(random));
        }
        FillTables(info, random);
        const Backend::Bindings start{};
        const auto first = RandomRuntime(random);
        const StageSpecialization stored{info, first, profile, start};
        CHECK(stored.MatchesTables(info, first, start));
        for (u32 dispatch = 0; dispatch < 60; ++dispatch) {
            NextTables(info, random);
            info.pgm_base = random() & 0xfffff00;
            const auto runtime = Below(random, 10) ? first : RandomRuntime(random);
            const bool expected = stored == StageSpecialization{info, runtime, profile, start};
            CHECK(stored.MatchesTables(info, runtime, start) == expected);
            ++(expected ? same : different);
            same_with_nulls += expected && NullDiffers(stored, info);
        }
        // Another place in the bindings: a yes only when the full comparison says so.
        const Backend::Bindings moved{.unified = 1};
        CHECK(!stored.MatchesTables(info, first, moved) ||
              stored == StageSpecialization(info, first, profile, moved));
        CHECK(!StageSpecialization{}.MatchesTables(info, first, start)); // a reserved slot
    }
    std::printf("compute shaders: %llu dispatches at the stored variant (%llu with other nulls), "
                "%llu at another\n",
                static_cast<unsigned long long>(same),
                static_cast<unsigned long long>(same_with_nulls),
                static_cast<unsigned long long>(different));
    CHECK(same > 20000 && different > 20000 && same_with_nulls > 1000);
}

/// Equal strides and formats need no look-up of guest memory, whatever the addresses are.
void TestNoLookups() {
    Info info{};
    info.hw_stage = HwStage::Compute;
    info.sw_stage = SwStage::Compute;
    info.pgm_hash = 0x8f067540;
    Random random{2};
    for (u32 i = 0; i < 10; ++i) {
        auto desc = RandomResource(random);
        desc.sharp_fetch.load_mask = 15;
        desc.post_op = SharpFetchPostOp::None;
        for (u32 word = 0; word < 4; ++word) {
            desc.sharp_fetch.offsets[word] = static_cast<SharpLocation>(16 + i * 4 + word);
        }
        info.buffers.push_back(desc);
    }
    info.flattened_ud_buf.resize(TableWords);
    const auto fill = [&](u64 base) {
        for (u32 at = 0; at < TableWords; at += 4) {
            AmdGpu::Buffer buffer{};
            buffer.base_address = base + at * 0x100;
            buffer.stride = 16;
            buffer.num_records = 64;
            buffer.data_format = 14;
            buffer.num_format = 7;
            std::memcpy(&info.flattened_ud_buf[at], &buffer, sizeof(buffer));
        }
    };
    const auto runtime = RandomRuntime(random);
    fill(0x30000); // mapped pieces
    const StageSpecialization stored{info, runtime, profile, {}};
    fill(0x60000);
    mapping_lookups = 0;
    CHECK(stored.MatchesTables(info, runtime, {}));
    CHECK(mapping_lookups == 0);
    CHECK(stored == StageSpecialization(info, runtime, profile, {}));
    CHECK(mapping_lookups == 10);
}

/// Everything but a compute shader with buffers only is left to the full comparison.
void TestOtherShaders() {
    Random random{3};
    for (u32 kind = 0; kind < 4; ++kind) {
        Info info{};
        info.hw_stage = kind == 3 ? HwStage::Fragment : HwStage::Compute;
        info.sw_stage = kind == 3 ? SwStage::Fragment : SwStage::Compute;
        info.pgm_hash = 0x2d215c3b;
        info.buffers.push_back(RandomResource(random));
        if (kind == 0) {
            ImageResource image{};
            image.sharp_fetch.load_mask = 255;
            info.images.push_back(image);
        } else if (kind == 1) {
            info.samplers.push_back(SamplerResource{});
        } else if (kind == 2) {
            info.fmasks.push_back(FMaskResource{});
        }
        FillTables(info, random);
        RuntimeInfo runtime{};
        runtime.Initialize(info.hw_stage, info.sw_stage);
        const StageSpecialization stored{info, runtime, profile, {}};
        CHECK(stored == StageSpecialization(info, runtime, profile, {}));
        CHECK(!stored.MatchesTables(info, runtime, {}));
    }
}

} // namespace

int main() {
    gpu_mapped_extent = &MappedExtent;
    TestComputeShaders();
    TestNoLookups();
    TestOtherShaders();
    if (failures) {
        std::printf("%d checks failed\n", failures);
        return 1;
    }
    std::printf("specialization in place: all checks passed\n");
    return 0;
}
