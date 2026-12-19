// gow3: depth test before the shader for pixel shaders whose only side effect is the runtime's own
// note of a missing memory page (the fault buffer).
//
// Because of that store the GPU runs the shader for covered pixels too and tests their depth
// afterwards. A covered pixel needs no page, so such a shader may test depth first, as long as it
// changes neither depth, stencil nor coverage itself. The mode is added to the finished SPIR-V when
// its module is created (vk_shader_util.cpp), so that shaders from the cache get it as well.

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace Shader::Backend::SPIRV {

/// Adds the EarlyFragmentTests execution mode to a pixel shader. False, with `spirv` unchanged, for
/// other stages, shaders that have the mode, and shaders that discard pixels or write depth, the
/// stencil reference or the sample mask. Whether the shader has other side effects is up to the caller.
inline bool AddEarlyFragmentTests(std::vector<std::uint32_t>& spirv) {
    constexpr std::uint32_t Magic = 0x07230203;
    constexpr std::size_t HeaderWords = 5;
    constexpr std::uint32_t OpEntryPoint = 15, OpExecutionMode = 16, OpCapability = 17,
                            OpFunction = 54, OpDecorate = 71;
    constexpr std::uint32_t ModelFragment = 4, DecorationBuiltIn = 11;
    constexpr std::uint32_t ModeEarlyFragmentTests = 9, ModeDepthReplacing = 12,
                            ModeStencilRefReplacing = 5027;
    constexpr std::uint32_t CapabilityDemoteToHelperInvocation = 5379;
    constexpr std::uint32_t BuiltInSampleMask = 20, BuiltInFragDepth = 22, BuiltInFragStencilRef = 5014;

    if (spirv.size() < HeaderWords || spirv[0] != Magic) {
        return false;
    }
    std::size_t insert_at = 0;
    std::uint32_t entry_point = 0;
    for (std::size_t at = HeaderWords; at < spirv.size();) {
        const std::uint32_t op = spirv[at] & 0xFFFF;
        const std::size_t words = spirv[at] >> 16;
        if (words == 0 || words > spirv.size() - at || op == OpFunction) {
            break; // what matters here stands before the first function
        }
        const auto word = [&](std::size_t index) {
            return index < words ? spirv[at + index] : ~0u;
        };
        switch (op) {
        case OpCapability:
            if (word(1) == CapabilityDemoteToHelperInvocation) {
                return false;
            }
            break;
        case OpEntryPoint:
            if (word(1) != ModelFragment || insert_at != 0) {
                return false;
            }
            entry_point = word(2);
            insert_at = at + words;
            break;
        case OpExecutionMode:
            if (word(2) == ModeEarlyFragmentTests || word(2) == ModeDepthReplacing ||
                word(2) == ModeStencilRefReplacing) {
                return false;
            }
            break;
        case OpDecorate:
            if (word(2) == DecorationBuiltIn &&
                (word(3) == BuiltInSampleMask || word(3) == BuiltInFragDepth ||
                 word(3) == BuiltInFragStencilRef)) {
                return false;
            }
            break;
        default:
            break;
        }
        at += words;
    }
    if (insert_at == 0) {
        return false;
    }
    const std::uint32_t mode[] = {(3u << 16) | OpExecutionMode, entry_point, ModeEarlyFragmentTests};
    spirv.insert(spirv.begin() + static_cast<std::ptrdiff_t>(insert_at), std::begin(mode), std::end(mode));
    return true;
}

/// True when the only memory a shader writes is the runtime's fault buffer. `Info` is Shader::Info.
template <typename Info>
bool OnlyWritesFaultBuffer(const Info& info) {
    using Type = decltype(info.buffers.front().buffer_type);
    return info.uses_dma &&
           std::ranges::none_of(info.buffers,
                                [](const auto& buffer) {
                                    return buffer.is_written && buffer.buffer_type != Type::BdaPagetable &&
                                           buffer.buffer_type != Type::FaultBuffer;
                                }) &&
           std::ranges::none_of(info.images, [](const auto& image) { return image.is_written; });
}

} // namespace Shader::Backend::SPIRV
